// SPDX-License-Identifier: GPL-2.0-only
// TinyMjpeg ABI 1, single-planar YUYV to JPEG via two packet DMA channels.

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dmaengine.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/version.h>

#include <media/v4l2-common.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-dma-contig.h>

#include "tinymjpeg.h"

#define TMJ_NAME "tinymjpeg"
#define TMJ_TIMEOUT_MS 2000
#define TMJ_MAX_DIM 8192
#define TMJ_MAX_CAPTURE (256U * 1024 * 1024)

struct tmj_dev {
	struct v4l2_device v4l2;
	struct video_device video;
	struct v4l2_m2m_dev *m2m;
	struct mutex lock;
	struct list_head contexts;
	bool removing;
	void __iomem *base;
	struct clk *clk;
	struct dma_chan *tx, *rx;
	u32 max_width, max_height;
};

struct tmj_ctx {
	struct v4l2_fh fh;
	struct list_head list;
	struct tmj_dev *dev;
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *quality;
	struct work_struct work;
	wait_queue_head_t wait;
	spinlock_t event_lock;
	u32 events;
	u32 rx_residue;
	u32 width, height, capacity, sequence;
	u32 colorspace;
	u8 ycbcr_enc, quantization, xfer_func;
};

static struct tmj_ctx *to_ctx(void *fh)
{
	return container_of(fh, struct tmj_ctx, fh);
}

static void tmj_signal(struct tmj_ctx *ctx, u32 event, u32 residue)
{
	unsigned long flags;

	/* The worker takes this lock before retiring the pair. Neither callback
	 * can still reference the context when it is handed back to M2M.
	 */
	spin_lock_irqsave(&ctx->event_lock, flags);
	if (event == TMJ_RX_DONE)
		ctx->rx_residue = residue;
	WRITE_ONCE(ctx->events, ctx->events | event);
	wake_up(&ctx->wait);
	spin_unlock_irqrestore(&ctx->event_lock, flags);
}

static void tmj_tx_done(void *arg, const struct dmaengine_result *res)
{
	struct tmj_ctx *ctx = arg;

	u32 event = TMJ_TX_DONE;

	if (res && (res->result != DMA_TRANS_NOERROR || res->residue))
		event |= TMJ_DMA_ERROR;
	tmj_signal(ctx, event, 0);
}

static void tmj_rx_done(void *arg, const struct dmaengine_result *res)
{
	struct tmj_ctx *ctx = arg;

	u32 event = TMJ_RX_DONE;

	if (res && res->result != DMA_TRANS_NOERROR)
		event |= TMJ_DMA_ERROR;
	tmj_signal(ctx, event, res ? res->residue : 0);
}

static int tmj_submit(struct tmj_ctx *ctx, struct vb2_v4l2_buffer *buf,
		      bool tx, dma_cookie_t *cookie)
{
	struct dma_chan *chan = tx ? ctx->dev->tx : ctx->dev->rx;
	struct dma_async_tx_descriptor *desc;
	dma_addr_t addr = vb2_dma_contig_plane_dma_addr(&buf->vb2_buf, 0);
	u32 len = tx ? ctx->width * ctx->height * 2 : ctx->capacity;

	desc = dmaengine_prep_slave_single(chan, addr, len,
				tx ? DMA_MEM_TO_DEV : DMA_DEV_TO_MEM,
				DMA_PREP_INTERRUPT | DMA_CTRL_ACK);
	if (!desc)
		return -EIO;

	desc->callback_result = tx ? tmj_tx_done : tmj_rx_done;
	desc->callback = NULL;
	desc->callback_param = ctx;
	*cookie = dmaengine_submit(desc);
	return dma_submit_error(*cookie);
}

static void tmj_reset(struct tmj_dev *dev)
{
	writel(TMJ_RESET, dev->base + TMJ_CTRL);
	writel(0, dev->base + TMJ_CTRL);
	writel(TMJ_FRAME_DONE, dev->base + TMJ_STATUS);
	readl(dev->base + TMJ_CTRL);
}

/* Never return an active mapping to userspace if termination failed. */
static void tmj_stop_dma(struct tmj_ctx *ctx, dma_cookie_t tx, dma_cookie_t rx)
{
	struct tmj_dev *dev = ctx->dev;
	bool stop_tx = tx > 0, stop_rx = rx > 0;

	while (stop_tx || stop_rx) {
		if (stop_tx && !dmaengine_terminate_async(dev->tx))
			stop_tx = false;
		if (stop_rx && !dmaengine_terminate_async(dev->rx))
			stop_rx = false;
		/* If termination fails, a callback is also proof that the
		 * descriptor has retired. Cookie status alone can precede it.
		 */
		if (stop_tx && (READ_ONCE(ctx->events) & TMJ_TX_DONE))
			stop_tx = false;
		if (stop_rx && (READ_ONCE(ctx->events) & TMJ_RX_DONE))
			stop_rx = false;
		if (!stop_tx && !stop_rx)
			break;
		dev_err_ratelimited(dev->video.dev_parent, "waiting for DMA shutdown\n");
		msleep(20);
	}
	if (tx > 0)
		dmaengine_synchronize(dev->tx);
	if (rx > 0)
		dmaengine_synchronize(dev->rx);
}

static int tmj_wait(struct tmj_ctx *ctx)
{
	void __iomem *base = ctx->dev->base;
	unsigned long deadline = jiffies + msecs_to_jiffies(TMJ_TIMEOUT_MS);
	enum tmj_result result;
	u32 events, flags, bytes, status, size, residue;

	for (;;) {
		spin_lock_irq(&ctx->event_lock);
		events = ctx->events;
		residue = ctx->rx_residue;
		spin_unlock_irq(&ctx->event_lock);
		status = readl(base + TMJ_STATUS);
		flags = readl(base + TMJ_FLAGS);
		size = readl(base + TMJ_FRAME_SIZE);
		bytes = readl(base + TMJ_BYTES);
		result = tmj_result(events, status, flags, ctx->capacity, size,
				    bytes, residue);
		if (result == TMJ_SUCCESS)
			return bytes;
		if (result == TMJ_ERROR)
			return -EIO;
		if (time_after_eq(jiffies, deadline))
			return -ETIMEDOUT;

		/* A malformed packet can stall TX before either DMA completes. */
		wait_event_timeout(ctx->wait, READ_ONCE(ctx->events) != events,
				   msecs_to_jiffies(10));
	}
}

static int tmj_encode(struct tmj_ctx *ctx, struct vb2_v4l2_buffer *src,
		      struct vb2_v4l2_buffer *dst)
{
	struct tmj_dev *dev = ctx->dev;
	void __iomem *base = dev->base;
	u32 dim = (ctx->height << 16) | ctx->width;
	dma_cookie_t tx = 0, rx = 0;
	int ret;

	if (READ_ONCE(dev->removing) || (READ_ONCE(ctx->events) & TMJ_STOP))
		return -ECANCELED;

	tmj_reset(dev);
	writel(dim, base + TMJ_FRAME_DIM);
	writel(v4l2_ctrl_g_ctrl(ctx->quality), base + TMJ_QUALITY);
	writel(0, base + TMJ_RESTART);
	writel(ctx->capacity, base + TMJ_CAPACITY);
	if (readl(base + TMJ_FRAME_DIM) != dim ||
	    readl(base + TMJ_CAPACITY) != ctx->capacity)
		return -EINVAL;

	ret = tmj_submit(ctx, dst, false, &rx);
	if (ret)
		goto abort;
	dma_async_issue_pending(dev->rx);

	ret = tmj_submit(ctx, src, true, &tx);
	if (ret)
		goto abort;
	writel(TMJ_ENABLE, base + TMJ_CTRL);
	readl(base + TMJ_CTRL);
	dma_async_issue_pending(dev->tx);
	ret = tmj_wait(ctx);
	if (ret < 0)
		goto abort;

	if (dma_async_is_tx_complete(dev->tx, tx, NULL, NULL) != DMA_COMPLETE ||
	    dma_async_is_tx_complete(dev->rx, rx, NULL, NULL) != DMA_COMPLETE) {
		ret = -EIO;
		goto abort;
	}
	writel(0, base + TMJ_CTRL);
	return ret;

abort:
	if (!(READ_ONCE(ctx->events) & TMJ_STOP))
		dev_warn_ratelimited(dev->video.dev_parent,
				    "encode failed %d, status %#x, flags %#x\n",
				    ret, readl(base + TMJ_STATUS), readl(base + TMJ_FLAGS));
	tmj_stop_dma(ctx, tx, rx);
	tmj_reset(dev);
	return ret;
}

/* Only this worker owns the active pair. Neither DMA callback completes a
 * buffer. STREAMOFF may be waiting for job_finish while holding dev->lock.
 */
static void tmj_work(struct work_struct *work)
{
	struct tmj_ctx *ctx = container_of(work, struct tmj_ctx, work);
	struct v4l2_m2m_ctx *m2m = ctx->fh.m2m_ctx;
	struct vb2_v4l2_buffer *src = v4l2_m2m_src_buf_remove(m2m);
	struct vb2_v4l2_buffer *dst = v4l2_m2m_dst_buf_remove(m2m);
	enum vb2_buffer_state state = VB2_BUF_STATE_ERROR;
	int size;

	size = tmj_encode(ctx, src, dst);
	v4l2_m2m_buf_copy_metadata(src, dst, false);
	dst->flags &= ~(V4L2_BUF_FLAG_KEYFRAME | V4L2_BUF_FLAG_PFRAME |
			V4L2_BUF_FLAG_BFRAME);
	src->sequence = ctx->sequence;
	dst->sequence = ctx->sequence++;
	spin_lock_irq(&ctx->event_lock);
	if (size > 0 && !(ctx->events & TMJ_STOP)) {
		state = VB2_BUF_STATE_DONE;
		dst->flags |= V4L2_BUF_FLAG_KEYFRAME;
	} else {
		size = 0;
	}
	ctx->events &= TMJ_STOP;
	spin_unlock_irq(&ctx->event_lock);
	vb2_set_plane_payload(&dst->vb2_buf, 0, size);
	v4l2_m2m_buf_done(src, state);
	v4l2_m2m_buf_done(dst, state);
	v4l2_m2m_job_finish(ctx->dev->m2m, m2m);
}

static void tmj_run(void *priv)
{
	struct tmj_ctx *ctx = priv;

	schedule_work(&ctx->work);
}

static void tmj_abort(void *priv)
{
	tmj_signal(priv, TMJ_STOP, 0);
}

static const struct v4l2_m2m_ops tmj_m2m_ops = {
	.device_run = tmj_run,
	.job_abort = tmj_abort,
};

static unsigned int tmj_buffer_size(struct tmj_ctx *ctx, enum v4l2_buf_type type)
{
	return V4L2_TYPE_IS_OUTPUT(type) ? ctx->width * ctx->height * 2 : ctx->capacity;
}

static int tmj_queue_setup(struct vb2_queue *q, unsigned int *count,
			   unsigned int *planes, unsigned int sizes[],
			   struct device *alloc_devs[])
{
	unsigned int needed = tmj_buffer_size(vb2_get_drv_priv(q), q->type);

	if (*planes)
		return *planes != 1 || sizes[0] < needed ? -EINVAL : 0;
	*planes = 1;
	sizes[0] = needed;
	return 0;
}

static int tmj_prepare(struct vb2_buffer *vb)
{
	struct tmj_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	u32 size = tmj_buffer_size(ctx, vb->type);

	if (vb2_plane_size(vb, 0) < size)
		return -EINVAL;
	if (V4L2_TYPE_IS_OUTPUT(vb->type)) {
		if (vb2_get_plane_payload(vb, 0) != size)
			return -EINVAL;
		to_vb2_v4l2_buffer(vb)->field = V4L2_FIELD_NONE;
	} else {
		vb2_set_plane_payload(vb, 0, 0);
	}
	return 0;
}

static void tmj_queue(struct vb2_buffer *vb)
{
	struct tmj_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);

	v4l2_m2m_buf_queue(ctx->fh.m2m_ctx, to_vb2_v4l2_buffer(vb));
}

static int tmj_start(struct vb2_queue *q, unsigned int count)
{
	struct tmj_ctx *ctx = vb2_get_drv_priv(q);

	ctx->events = 0;
	ctx->sequence = 0;
	return 0;
}

static void tmj_stop(struct vb2_queue *q)
{
	struct tmj_ctx *ctx = vb2_get_drv_priv(q);
	struct v4l2_m2m_ctx *m2m = ctx->fh.m2m_ctx;
	struct vb2_v4l2_buffer *buf;

	for (;;) {
		buf = V4L2_TYPE_IS_OUTPUT(q->type) ?
			v4l2_m2m_src_buf_remove(m2m) : v4l2_m2m_dst_buf_remove(m2m);
		if (!buf)
			break;
		v4l2_m2m_buf_done(buf, VB2_BUF_STATE_ERROR);
	}
}

static const struct vb2_ops tmj_queue_ops = {
	.queue_setup = tmj_queue_setup,
	.buf_prepare = tmj_prepare,
	.buf_queue = tmj_queue,
	.start_streaming = tmj_start,
	.stop_streaming = tmj_stop,
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 13, 0)
	.wait_prepare = vb2_ops_wait_prepare,
	.wait_finish = vb2_ops_wait_finish,
#endif
};

static int tmj_init_queue(struct tmj_ctx *ctx, struct vb2_queue *q, bool tx)
{
	q->type = tx ? V4L2_BUF_TYPE_VIDEO_OUTPUT : V4L2_BUF_TYPE_VIDEO_CAPTURE;
	q->io_modes = VB2_MMAP;
	q->drv_priv = ctx;
	q->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
	q->ops = &tmj_queue_ops;
	q->mem_ops = &vb2_dma_contig_memops;
	q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	q->lock = &ctx->dev->lock;
	q->dev = dmaengine_get_dma_device(tx ? ctx->dev->tx : ctx->dev->rx);
	return vb2_queue_init(q);
}

static int tmj_init_queues(void *priv, struct vb2_queue *src, struct vb2_queue *dst)
{
	int ret = tmj_init_queue(priv, src, true);

	if (ret)
		return ret;
	ret = tmj_init_queue(priv, dst, false);
	if (ret)
		vb2_queue_release(src);
	return ret;
}

static int tmj_querycap(struct file *file, void *fh, struct v4l2_capability *cap)
{
	struct tmj_ctx *ctx = to_ctx(fh);

	strscpy(cap->driver, TMJ_NAME, sizeof(cap->driver));
	strscpy(cap->card, "TinyMjpeg encoder", sizeof(cap->card));
	snprintf(cap->bus_info, sizeof(cap->bus_info), "platform:%s",
		 dev_name(ctx->dev->video.dev_parent));
	return 0;
}

static int tmj_enum_fmt(struct file *file, void *fh, struct v4l2_fmtdesc *f)
{
	if (f->index)
		return -EINVAL;
	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		f->pixelformat = V4L2_PIX_FMT_YUYV;
	} else {
		f->pixelformat = V4L2_PIX_FMT_JPEG;
		f->flags = V4L2_FMT_FLAG_COMPRESSED;
	}
	return 0;
}

static int tmj_enum_sizes(struct file *file, void *fh, struct v4l2_frmsizeenum *f)
{
	struct tmj_dev *dev = to_ctx(fh)->dev;

	if (f->pixel_format != V4L2_PIX_FMT_YUYV && f->pixel_format != V4L2_PIX_FMT_JPEG)
		return -EINVAL;
	/* A one-MCU dimension has no interval for a stepwise range. */
	if (dev->max_width == 16 || dev->max_height == 8) {
		u32 columns = dev->max_width / 16;

		if (f->index >= columns * (dev->max_height / 8))
			return -EINVAL;
		f->type = V4L2_FRMSIZE_TYPE_DISCRETE;
		f->discrete.width = (f->index % columns + 1) * 16;
		f->discrete.height = (f->index / columns + 1) * 8;
		return 0;
	}
	if (f->index)
		return -EINVAL;
	f->type = V4L2_FRMSIZE_TYPE_STEPWISE;
	f->stepwise.min_width = f->stepwise.step_width = 16;
	f->stepwise.min_height = f->stepwise.step_height = 8;
	f->stepwise.max_width = dev->max_width;
	f->stepwise.max_height = dev->max_height;
	return 0;
}

static u32 tmj_capacity(u32 width, u32 height, u32 requested)
{
	/* A sizing default, not a JPEG upper bound. The IP enforces the limit. */
	return ALIGN(clamp_t(u32, requested, width * height * 2 + 4096,
			     TMJ_MAX_CAPTURE), 64);
}

static int tmj_try_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	struct tmj_ctx *ctx = to_ctx(fh);
	struct tmj_dev *dev = ctx->dev;
	struct v4l2_pix_format *p = &f->fmt.pix;
	bool tx = V4L2_TYPE_IS_OUTPUT(f->type);
	u32 width = clamp_t(u32, p->width, 16, dev->max_width) & ~15U;
	u32 height = clamp_t(u32, p->height, 8, dev->max_height) & ~7U;
	u32 requested = p->sizeimage;
	u32 colorspace = ctx->colorspace;
	u8 ycbcr = ctx->ycbcr_enc, quant = ctx->quantization, xfer = ctx->xfer_func;

	/* The encoder consumes YUYV samples directly. Both queues describe
	 * the same samples, with colorimetry selected by the OUTPUT queue.
	 */
	if (tx) {
		colorspace = v4l2_is_colorspace_valid(p->colorspace) ?
			p->colorspace : V4L2_COLORSPACE_JPEG;
		ycbcr = v4l2_is_ycbcr_enc_valid(p->ycbcr_enc) ?
			p->ycbcr_enc : V4L2_MAP_YCBCR_ENC_DEFAULT(colorspace);
		quant = v4l2_is_quant_valid(p->quantization) ?
			p->quantization : V4L2_MAP_QUANTIZATION_DEFAULT(false, colorspace, ycbcr);
		xfer = v4l2_is_xfer_func_valid(p->xfer_func) ?
			p->xfer_func : V4L2_MAP_XFER_FUNC_DEFAULT(colorspace);
	}

	*p = (struct v4l2_pix_format) {
		.width = width,
		.height = height,
		.pixelformat = tx ? V4L2_PIX_FMT_YUYV : V4L2_PIX_FMT_JPEG,
		.field = V4L2_FIELD_NONE,
		.bytesperline = tx ? width * 2 : 0,
		.sizeimage = tx ? width * height * 2 : tmj_capacity(width, height, requested),
		.colorspace = colorspace,
		.ycbcr_enc = ycbcr,
		.quantization = quant,
		.xfer_func = xfer,
	};
	return 0;
}

static int tmj_set_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	struct tmj_ctx *ctx = to_ctx(fh);
	struct v4l2_m2m_ctx *m2m = ctx->fh.m2m_ctx;
	struct v4l2_pix_format *p = &f->fmt.pix;

	if (vb2_is_busy(v4l2_m2m_get_src_vq(m2m)) ||
	    vb2_is_busy(v4l2_m2m_get_dst_vq(m2m)))
		return -EBUSY;
	tmj_try_fmt(file, fh, f);
	ctx->width = p->width;
	ctx->height = p->height;
	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		ctx->colorspace = p->colorspace;
		ctx->ycbcr_enc = p->ycbcr_enc;
		ctx->quantization = p->quantization;
		ctx->xfer_func = p->xfer_func;
	}
	ctx->capacity = V4L2_TYPE_IS_OUTPUT(f->type) ?
		tmj_capacity(ctx->width, ctx->height, ctx->capacity) : p->sizeimage;
	return 0;
}

static int tmj_get_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	struct tmj_ctx *ctx = to_ctx(fh);

	f->fmt.pix.width = ctx->width;
	f->fmt.pix.height = ctx->height;
	f->fmt.pix.sizeimage = ctx->capacity;
	f->fmt.pix.colorspace = ctx->colorspace;
	f->fmt.pix.ycbcr_enc = ctx->ycbcr_enc;
	f->fmt.pix.quantization = ctx->quantization;
	f->fmt.pix.xfer_func = ctx->xfer_func;
	return tmj_try_fmt(file, fh, f);
}

static const struct v4l2_ioctl_ops tmj_ioctl_ops = {
	.vidioc_querycap = tmj_querycap,
	.vidioc_enum_fmt_vid_cap = tmj_enum_fmt,
	.vidioc_enum_fmt_vid_out = tmj_enum_fmt,
	.vidioc_enum_framesizes = tmj_enum_sizes,
	.vidioc_try_fmt_vid_cap = tmj_try_fmt,
	.vidioc_try_fmt_vid_out = tmj_try_fmt,
	.vidioc_g_fmt_vid_cap = tmj_get_fmt,
	.vidioc_g_fmt_vid_out = tmj_get_fmt,
	.vidioc_s_fmt_vid_cap = tmj_set_fmt,
	.vidioc_s_fmt_vid_out = tmj_set_fmt,
	.vidioc_reqbufs = v4l2_m2m_ioctl_reqbufs,
	.vidioc_create_bufs = v4l2_m2m_ioctl_create_bufs,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_prepare_buf = v4l2_m2m_ioctl_prepare_buf,
	.vidioc_qbuf = v4l2_m2m_ioctl_qbuf,
	.vidioc_dqbuf = v4l2_m2m_ioctl_dqbuf,
	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,
	.vidioc_subscribe_event = v4l2_ctrl_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
};

static int tmj_open(struct file *file)
{
	struct tmj_dev *dev = video_drvdata(file);
	struct tmj_ctx *ctx;
	int ret;

	mutex_lock(&dev->lock);
	if (dev->removing) {
		ret = -ENODEV;
		goto unlock;
	}

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx) {
		ret = -ENOMEM;
		goto unlock;
	}

	ctx->dev = dev;
	ctx->width = min(dev->max_width, 1280U);
	ctx->height = min(dev->max_height, 720U);
	ctx->capacity = tmj_capacity(ctx->width, ctx->height, 0);
	ctx->colorspace = V4L2_COLORSPACE_JPEG;
	ctx->ycbcr_enc = V4L2_YCBCR_ENC_601;
	ctx->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	ctx->xfer_func = V4L2_XFER_FUNC_SRGB;
	init_waitqueue_head(&ctx->wait);
	spin_lock_init(&ctx->event_lock);
	INIT_WORK(&ctx->work, tmj_work);
	v4l2_fh_init(&ctx->fh, &dev->video);
	ret = v4l2_ctrl_handler_init(&ctx->ctrls, 1);
	if (ret)
		goto free_ctx;
	ctx->quality = v4l2_ctrl_new_std(&ctx->ctrls, NULL,
					 V4L2_CID_JPEG_COMPRESSION_QUALITY, 1, 100, 1, 95);
	if (ctx->ctrls.error) {
		ret = ctx->ctrls.error;
		goto free_ctx;
	}
	ctx->fh.ctrl_handler = &ctx->ctrls;
	ctx->fh.m2m_ctx = v4l2_m2m_ctx_init(dev->m2m, ctx, tmj_init_queues);
	if (IS_ERR(ctx->fh.m2m_ctx)) {
		ret = PTR_ERR(ctx->fh.m2m_ctx);
		goto free_ctx;
	}
	file->private_data = &ctx->fh;
	v4l2_fh_add(&ctx->fh);
	list_add(&ctx->list, &dev->contexts);
	mutex_unlock(&dev->lock);
	return 0;

free_ctx:
	v4l2_ctrl_handler_free(&ctx->ctrls);
	v4l2_fh_exit(&ctx->fh);
	kfree(ctx);
unlock:
	mutex_unlock(&dev->lock);
	return ret;
}

static int tmj_release(struct file *file)
{
	struct tmj_ctx *ctx = to_ctx(file->private_data);
	struct tmj_dev *dev = ctx->dev;

	mutex_lock(&dev->lock);
	list_del(&ctx->list);
	if (vb2_is_streaming(v4l2_m2m_get_src_vq(ctx->fh.m2m_ctx)))
		v4l2_m2m_streamoff(file, ctx->fh.m2m_ctx, V4L2_BUF_TYPE_VIDEO_OUTPUT);
	flush_work(&ctx->work);
	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);
	v4l2_fh_del(&ctx->fh);
	v4l2_fh_exit(&ctx->fh);
	v4l2_ctrl_handler_free(&ctx->ctrls);
	kfree(ctx);
	mutex_unlock(&dev->lock);
	return 0;
}

static const struct v4l2_file_operations tmj_fops = {
	.owner = THIS_MODULE,
	.open = tmj_open,
	.release = tmj_release,
	.unlocked_ioctl = video_ioctl2,
	.poll = v4l2_m2m_fop_poll,
	.mmap = v4l2_m2m_fop_mmap,
};

/* A video file may remain open after the platform device is unbound. */
static void tmj_free(struct v4l2_device *v4l2)
{
	struct tmj_dev *dev = container_of(v4l2, struct tmj_dev, v4l2);

	v4l2_device_unregister(v4l2);
	v4l2_m2m_release(dev->m2m);
	dma_release_channel(dev->rx);
	dma_release_channel(dev->tx);
	kfree(dev);
}

static int tmj_probe(struct platform_device *pdev)
{
	struct device *parent = &pdev->dev;
	struct tmj_dev *dev;
	struct resource *regs;
	u32 caps, width;
	int ret;

	dev = kzalloc(sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;
	mutex_init(&dev->lock);
	INIT_LIST_HEAD(&dev->contexts);
	dev->base = devm_platform_get_and_ioremap_resource(pdev, 0, &regs);
	if (IS_ERR(dev->base)) {
		ret = PTR_ERR(dev->base);
		goto free_dev;
	}
	if (resource_size(regs) < TMJ_BUS_WIDTH + 4) {
		ret = -EINVAL;
		goto free_dev;
	}
	dev->clk = devm_clk_get_optional(parent, NULL);
	if (IS_ERR(dev->clk)) {
		ret = PTR_ERR(dev->clk);
		goto free_dev;
	}
	ret = clk_prepare_enable(dev->clk);
	if (ret)
		goto free_dev;

	caps = readl(dev->base + TMJ_CAPS);
	width = readl(dev->base + TMJ_BUS_WIDTH);
	dev->max_width = min(caps & 0xffffU, (u32)TMJ_MAX_DIM);
	dev->max_height = min(caps >> 16, (u32)TMJ_MAX_DIM);
	if (readl(dev->base + TMJ_ID) != TMJ_ABI_V1 ||
	    (width != 16 && width != 32 && width != 64) ||
	    !dev->max_width || !dev->max_height ||
	    (dev->max_width & 15) || (dev->max_height & 7)) {
		dev_err(parent, "unsupported TinyMjpeg ABI or geometry\n");
		ret = -ENODEV;
		goto disable;
	}
	tmj_reset(dev);
	dev->tx = dma_request_chan(parent, "tx");
	if (IS_ERR(dev->tx)) {
		ret = dev_err_probe(parent, PTR_ERR(dev->tx), "YUYV DMA\n");
		goto disable;
	}
	dev->rx = dma_request_chan(parent, "rx");
	if (IS_ERR(dev->rx)) {
		ret = dev_err_probe(parent, PTR_ERR(dev->rx), "JPEG DMA\n");
		goto release_tx;
	}
	if (!dev->tx->device->device_terminate_all ||
	    !dev->rx->device->device_terminate_all ||
	    !dev->tx->device->device_prep_slave_sg ||
	    !dev->rx->device->device_prep_slave_sg) {
		ret = -EOPNOTSUPP;
		goto release_rx;
	}
	dev->m2m = v4l2_m2m_init(&tmj_m2m_ops);
	if (IS_ERR(dev->m2m)) {
		ret = PTR_ERR(dev->m2m);
		goto release_rx;
	}
	dev->v4l2.release = tmj_free;
	ret = v4l2_device_register(parent, &dev->v4l2);
	if (ret)
		goto release_m2m;

	strscpy(dev->video.name, TMJ_NAME, sizeof(dev->video.name));
	dev->video.v4l2_dev = &dev->v4l2;
	dev->video.dev_parent = parent;
	dev->video.fops = &tmj_fops;
	dev->video.ioctl_ops = &tmj_ioctl_ops;
	dev->video.vfl_dir = VFL_DIR_M2M;
	dev->video.release = video_device_release_empty;
	dev->video.lock = &dev->lock;
	dev->video.device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
	video_set_drvdata(&dev->video, dev);
	platform_set_drvdata(pdev, dev);
	ret = video_register_device(&dev->video, VFL_TYPE_VIDEO, -1);
	if (ret) {
		v4l2_device_unregister(&dev->v4l2);
		goto release_m2m;
	}
	dev_info(parent, "%s: %ux%u max, %u-bit stream\n",
		 video_device_node_name(&dev->video), dev->max_width,
		 dev->max_height, width);
	return 0;

release_m2m:
	v4l2_m2m_release(dev->m2m);
release_rx:
	dma_release_channel(dev->rx);
release_tx:
	dma_release_channel(dev->tx);
disable:
	clk_disable_unprepare(dev->clk);
free_dev:
	kfree(dev);
	return ret;
}

#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
static int tmj_remove(struct platform_device *pdev)
#else
static void tmj_remove(struct platform_device *pdev)
#endif
{
	struct tmj_dev *dev = platform_get_drvdata(pdev);
	struct tmj_ctx *ctx;

	mutex_lock(&dev->lock);
	WRITE_ONCE(dev->removing, true);
	list_for_each_entry(ctx, &dev->contexts, list) {
		vb2_queue_error(v4l2_m2m_get_src_vq(ctx->fh.m2m_ctx));
		vb2_queue_error(v4l2_m2m_get_dst_vq(ctx->fh.m2m_ctx));
		tmj_abort(ctx);
	}
	v4l2_m2m_suspend(dev->m2m);
	list_for_each_entry(ctx, &dev->contexts, list)
		flush_work(&ctx->work);
	tmj_reset(dev);
	clk_disable_unprepare(dev->clk);
	v4l2_device_disconnect(&dev->v4l2);
	mutex_unlock(&dev->lock);
	video_unregister_device(&dev->video);
	v4l2_device_put(&dev->v4l2);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
	return 0;
#endif
}

static const struct of_device_id tmj_of_match[] = {
	{ .compatible = "tinymjpeg,axi-1.0" },
	{}
};
MODULE_DEVICE_TABLE(of, tmj_of_match);

static struct platform_driver tmj_driver = {
	.probe = tmj_probe,
	.remove = tmj_remove,
	.driver = {
		.name = TMJ_NAME,
		.of_match_table = tmj_of_match,
	},
};
module_platform_driver(tmj_driver);

MODULE_DESCRIPTION("TinyMjpeg AXI V4L2 memory-to-memory JPEG encoder");
MODULE_LICENSE("GPL v2");
