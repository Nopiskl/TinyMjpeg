// SPDX-License-Identifier: GPL-2.0-only
// Test-only provider for a disposable x86 QEMU guest with direct DMA.
// BAR2 contains a 64-byte register window and a mailbox to the RTL runner.
#include <linux/delay.h>
#include <linux/dma-direct.h>
#include <linux/dmaengine.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>

#include "tinymjpeg.h"
#include "modes.h"

#define MAGIC        0x40
#define REQUEST      0x44
#define RESPONSE     0x48
#define LENGTH       0x4c
#define SRC          0x1000
#define DST          SZ_2M

struct sim_chan {
	struct dma_chan chan;
	struct dma_async_tx_descriptor desc;
	dma_addr_t addr;
	u32 len;
	bool issued;
};

static struct sim_chan tx, rx;
static struct dma_device engine;
static struct platform_device *encoder;
static void __iomem *bar;
static unsigned int mode, hold, first, requests, late, faults, stops, syncs;
static bool stopping, pending_rx;
static bool hd;
module_param(hd, bool, 0400);
module_param(mode, uint, 0600);
module_param(hold, uint, 0600);
module_param(first, uint, 0400);
module_param(requests, uint, 0400);
module_param(late, uint, 0400);
module_param(faults, uint, 0400);
module_param(stops, uint, 0400);
module_param(syncs, uint, 0400);

static void finish(struct sim_chan *c, enum dmaengine_tx_result code, u32 residue)
{
	struct dmaengine_result result = { .result = code, .residue = residue };

	WRITE_ONCE(c->chan.completed_cookie, c->desc.cookie);
	c->issued = false;
	c->desc.callback_result(c->desc.callback_param, &result);
}

static void *cpu_addr(struct sim_chan *c)
{
	return phys_to_virt(dma_to_phys(engine.dev, c->addr));
}

static void transfer(struct work_struct *work)
{
	unsigned int scenario = READ_ONCE(mode);
	u32 dim = readl(bar + TMJ_FRAME_DIM);
	u32 width = dim & 0xffff, height = dim >> 16;
	u32 bytes = 0, flags = TMJ_DONE, residue;
	unsigned long deadline;

	if (!rx.issued || !tx.issued || readl(bar + TMJ_CTRL) != TMJ_ENABLE ||
	    !width || width % 16 || !height || height % 8 ||
	    width > (hd ? 1280 : 64) || height > (hd ? 720 : 8) ||
	    readl(bar + TMJ_CAPACITY) != rx.len || tx.len != width * height * 2 ||
	    rx.len < tx.len + 4096 || rx.len > SZ_2M || readl(bar + TMJ_RESTART))
		goto invalid;

	/* Inject faults before or after the stream, depending on the case. */
	switch (scenario) {
	case BAD_PACKET:
		writel(TMJ_PACKET_ERROR, bar + TMJ_STATUS);
		return;
	case OVERFLOW:
	case BAD_KEEP:
		writel(scenario == OVERFLOW ? TMJ_OVERFLOW : TMJ_KEEP_ERROR,
		       bar + TMJ_FLAGS);
		return;
	case TIMEOUT:
	case LATE_RX:
		pending_rx = scenario == LATE_RX;
		finish(&tx, DMA_TRANS_NOERROR, 0);
		WRITE_ONCE(first, TMJ_TX_DONE);
		return;
	case FAIL_TX:
		finish(&tx, DMA_TRANS_READ_FAILED, 0);
		return;
	case FAIL_RX:
		finish(&rx, DMA_TRANS_WRITE_FAILED, 0);
		return;
	case ZERO_BYTES:
		break;
	default:
		memcpy_toio(bar + SRC, cpu_addr(&tx), tx.len);
		writel(requests, bar + REQUEST);
		deadline = jiffies + msecs_to_jiffies(1800);
		while (readl(bar + RESPONSE) != requests) {
			if (READ_ONCE(stopping))
				return;
			if (time_after_eq(jiffies, deadline))
				goto invalid;
			usleep_range(1000, 2000);
		}
		bytes = readl(bar + LENGTH);
		if (bytes < 4 || bytes > rx.len)
			goto invalid;
		memcpy_fromio(cpu_addr(&rx), bar + DST, bytes);
		break;
	}

	writel(bytes + (scenario == BAD_LENGTH), bar + TMJ_FRAME_SIZE);
	writel(bytes, bar + TMJ_BYTES);
	writel(flags, bar + TMJ_FLAGS);
	residue = rx.len - bytes + (scenario == BAD_RESIDUE);
	if (scenario == RX_FIRST)
		finish(&rx, DMA_TRANS_NOERROR, residue);
	else
		finish(&tx, DMA_TRANS_NOERROR, 0);
	WRITE_ONCE(first, scenario == RX_FIRST ? TMJ_RX_DONE : TMJ_TX_DONE);

	/* User space checks both queues for premature completion here. */
	while (READ_ONCE(hold) && !READ_ONCE(stopping))
		usleep_range(1000, 2000);
	if (READ_ONCE(stopping))
		return;
	if (scenario == RX_FIRST)
		finish(&tx, DMA_TRANS_NOERROR, 0);
	else
		finish(&rx, DMA_TRANS_NOERROR, residue);
	return;

invalid:
	faults++;
	pr_err("tmj_sim: bad descriptor, configuration or RTL reply\n");
	finish(&tx, DMA_TRANS_ABORTED, 0);
}

static DECLARE_WORK(job, transfer);

static dma_cookie_t submit(struct dma_async_tx_descriptor *desc)
{
	struct dma_chan *chan = desc->chan;

	chan->cookie = chan->cookie == INT_MAX ? DMA_MIN_COOKIE : chan->cookie + 1;
	desc->cookie = chan->cookie;
	return desc->cookie;
}

static struct dma_async_tx_descriptor *
prepare(struct dma_chan *chan, struct scatterlist *sg, unsigned int count,
	enum dma_transfer_direction dir, unsigned long flags, void *context)
{
	struct sim_chan *c = container_of(chan, struct sim_chan, chan);
	bool sending = c == &tx;

	if (count != 1 || dir != (sending ? DMA_MEM_TO_DEV : DMA_DEV_TO_MEM) ||
	    c->issued || (sending && !rx.issued)) {
		faults++;
		return NULL;
	}
	if (mode == (sending ? FAIL_PREP_TX : FAIL_PREP_RX))
		return NULL;
	c->len = sg_dma_len(sg);
	c->addr = sg_dma_address(sg);
	dma_async_tx_descriptor_init(&c->desc, chan);
	c->desc.tx_submit = submit;
	c->desc.flags = flags;
	return &c->desc;
}

static void issue(struct dma_chan *chan)
{
	struct sim_chan *c = container_of(chan, struct sim_chan, chan);

	c->issued = true;
	if (c == &rx) {
		WRITE_ONCE(stopping, false);
		WRITE_ONCE(first, 0);
		writel(0, bar + TMJ_FLAGS);
		writel(0, bar + TMJ_BYTES);
		writel(0, bar + TMJ_FRAME_SIZE);
		return;
	}
	requests++;
	schedule_work(&job);
}

static enum dma_status status(struct dma_chan *chan, dma_cookie_t cookie,
			      struct dma_tx_state *state)
{
	dma_cookie_t done = READ_ONCE(chan->completed_cookie);

	dma_set_tx_state(state, done, chan->cookie, 0);
	return dma_async_is_complete(cookie, done, chan->cookie);
}

static int terminate(struct dma_chan *chan)
{
	stops++;
	WRITE_ONCE(stopping, true);
	return 0;
}

static void synchronize(struct dma_chan *chan)
{
	struct sim_chan *c = container_of(chan, struct sim_chan, chan);

	cancel_work_sync(&job);
	/* A previously dispatched callback may run before synchronize returns. */
	if (c == &rx && pending_rx) {
		pending_rx = false;
		late++;
		finish(&rx, DMA_TRANS_ABORTED, 0);
	}
	c->issued = false;
	syncs++;
}

static bool match(struct dma_chan *chan, void *param)
{
	return chan == param;
}

static const struct dma_slave_map routes[] = {
	{ "tinymjpeg", "tx", &tx.chan },
	{ "tinymjpeg", "rx", &rx.chan },
};

static void init_channel(struct sim_chan *c)
{
	c->chan.device = &engine;
	c->chan.cookie = c->chan.completed_cookie = DMA_MIN_COOKIE;
	list_add_tail(&c->chan.device_node, &engine.channels);
}

static int sim_probe(struct pci_dev *pci, const struct pci_device_id *id)
{
	struct resource window = DEFINE_RES_MEM(pci_resource_start(pci, 2), 64);
	int ret;

	if (bar || pci_resource_len(pci, 2) != SZ_4M || device_iommu_mapped(&pci->dev))
		return -ENODEV;
	ret = pcim_enable_device(pci);
	if (ret)
		return ret;
	ret = dma_set_mask_and_coherent(&pci->dev, DMA_BIT_MASK(64));
	if (ret)
		return ret;
	bar = pci_iomap(pci, 2, 0);
	if (!bar)
		return -ENOMEM;
	if (readl(bar + MAGIC) != 0x54455354) {
		ret = -ENODEV;
		goto unmap;
	}
	writel(TMJ_ABI_V1, bar + TMJ_ID);
	writel(hd ? (720 << 16) | 1280 : (8 << 16) | 64, bar + TMJ_CAPS);
	/* The mailbox persists across provider reloads. */
	requests = readl(bar + RESPONSE);
	writel(64, bar + TMJ_BUS_WIDTH);
	INIT_LIST_HEAD(&engine.channels);
	init_channel(&tx);
	init_channel(&rx);
	engine.dev = &pci->dev;
	engine.directions = BIT(DMA_MEM_TO_DEV) | BIT(DMA_DEV_TO_MEM);
	engine.src_addr_widths = engine.dst_addr_widths = BIT(DMA_SLAVE_BUSWIDTH_8_BYTES);
	engine.filter.fn = match;
	engine.filter.map = routes;
	engine.filter.mapcnt = ARRAY_SIZE(routes);
	engine.device_prep_slave_sg = prepare;
	engine.device_issue_pending = issue;
	engine.device_tx_status = status;
	engine.device_terminate_all = terminate;
	engine.device_synchronize = synchronize;
	dma_cap_set(DMA_SLAVE, engine.cap_mask);
	dma_cap_set(DMA_PRIVATE, engine.cap_mask);
	ret = dma_async_device_register(&engine);
	if (ret)
		goto unmap;
	window.parent = &pci->resource[2];
	encoder = platform_device_register_resndata(&pci->dev, "tinymjpeg",
				PLATFORM_DEVID_NONE, &window, 1, NULL, 0);
	if (!IS_ERR(encoder))
		return 0;
	ret = PTR_ERR(encoder);
	dma_async_device_unregister(&engine);
unmap:
	pci_iounmap(pci, bar);
	bar = NULL;
	return ret;
}

static void sim_remove(struct pci_dev *pci)
{
	platform_device_unregister(encoder);
	cancel_work_sync(&job);
	dma_async_device_unregister(&engine);
	pci_iounmap(pci, bar);
	bar = NULL;
}

static const struct pci_device_id sim_ids[] = {
	{ PCI_DEVICE(0x1af4, 0x1110) },
	{}
};

static struct pci_driver sim_driver = {
	.name = "tmj_sim",
	.id_table = sim_ids,
	.probe = sim_probe,
	.remove = sim_remove,
	.driver.suppress_bind_attrs = true,
};
module_pci_driver(sim_driver);
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("TinyMjpeg QEMU test fixture, direct DMA only");
