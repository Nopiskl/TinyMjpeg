# TinyMjpeg Linux driver

[The platform driver](drivers/media/platform/tinymjpeg/tinymjpeg.c) exposes a V4L2
memory-to-memory encoder. It uses the [TinyMjpeg AXI](../fpga/README.md) register
map and two DMAengine channels. One file handle owns a pair of single-planar
MMAP queues. Different file handles share the encoder one frame at a time.

| Queue | Pixel format | Buffer contents |
| --- | --- | --- |
| OUTPUT | `V4L2_PIX_FMT_YUYV` | Packed YUYV, `width × 2` bytes per line |
| CAPTURE | `V4L2_PIX_FMT_JPEG` | A single JPEG, with actual length in `bytesused` |

Set `V4L2_CID_JPEG_COMPRESSION_QUALITY` in the range 1–100 before starting a job.
Quality defaults to 95. The driver reads it when the job runs. A width must be
a multiple of 16 and a height a multiple of 8. Query the accepted format before
allocating buffers. Both queues use the same image dimensions.
OUTPUT color metadata is reflected on CAPTURE. The encoder preserves sample
values without color conversion. Supply full-range BT.601 YUYV for conventional
JFIF display. Adjusting the metadata alone cannot convert limited-range video.

## Build and test

Run from the project root. The module needs a configured kernel build tree with
V4L2, V4L2 mem2mem, Videobuf2 DMA-contiguous, OF and DMAengine support. The host
test and userspace program can be built without a kernel tree.

```sh
make -C linux test tools
make -C linux module KDIR=/path/to/kernel/build
modinfo build/linux/module/tinymjpeg.ko
```

For cross-compilation, pass `ARCH` and `CROSS_COMPILE` to make. Run `test` with a
native `HOSTCC`. For an in-tree build, copy [the driver directory](drivers/media/platform/tinymjpeg)
into `drivers/media/platform/` and include its `Kconfig` and `Makefile` from the
parent with `source "drivers/media/platform/tinymjpeg/Kconfig"` and
`obj-$(CONFIG_VIDEO_TINYMJPEG) += tinymjpeg/`.

## Run the driver in QEMU

The [test runner](tests/qemu/run.py) builds the regular driver and a separate
DMAengine test module, then boots an isolated x86-64 Linux guest. Only the
guest loads the modules. It uses an in-memory root filesystem and a 4 MiB
shared buffer with the host. The simulation modules are intended only for
this guest with direct DMA and no IOMMU.

Use a matching kernel image, build tree and uncompressed media modules.
Install QEMU, static BusyBox, cpio, a native C toolchain with static libc,
Icarus Verilog and Python. The optional `--compliance` and `--hd` checks also
require v4l-utils and Verilator with a C++ compiler, respectively.

```sh
# From the repository root, generate the vectors once.
python3 scripts/generate_test_vectors.py

version=5.15.0-139-generic
python3 linux/tests/qemu/run.py \
    --kernel "/boot/vmlinuz-$version" \
    --kdir "/lib/modules/$version/build" \
    --modules "/lib/modules/$version" \
    --compliance --hd
```

The guest uses `/dev/video0` for format negotiation, MMAP streaming, two
simultaneous opens, injected DMA faults, stream cancellation and driver
unbind/rebind. The host runs the submitted pixels through `tinymjpeg_axi`.
See `build/linux/qemu/guest.log` and `report.json` for results. The 720p
case also writes `build/linux/qemu/720p.jpg`. The test preserves the driver's
two-second timeout, so a slow host may time out during RTL simulation.

## Hardware contract

Adapt [the device tree fragment](devicetree/tinymjpeg.dtsi) to the bus address
cells, clock and DMA specifiers. The clock may be omitted if it is always on.
The platform must deassert reset before probing. The driver checks the ABI ID
`0x544d4a01`, maximum dimensions and bus width. There is no encoder IRQ.

- `tx` reads the YUYV buffer. `rx` receives the JPEG and must honor `TKEEP` and
  terminate on an early `TLAST`. Both channels must accept a single contiguous
  slave descriptor at the negotiated length and have their stream routing set
  up by the DMA provider. No peripheral FIFO address is programmed by this driver.
- The provider must report descriptor completion, support DMAengine result
  callbacks and allow synchronous cancellation. If termination fails and a
  callback never arrives, stream shutdown can block to keep DMA buffers mapped.
  The platform must flush any intermediate stream buffers on cancellation.
- The default CAPTURE allocation is `width × height × 2 + 4096` bytes, aligned
  to 64 bytes. An application may request more through CAPTURE `sizeimage`,
  up to 256 MiB. A JPEG that exceeds capacity is returned as an error with zero
  payload. No raw image size is assumed to bound every possible JPEG.

## Encode a frame

After booting a matching kernel with the DMA provider and loading the module,
replace `/dev/videoX` with the encoder node. The [example program](tools/tinymjpeg-encode.c)
accepts additional input/output filename pairs for sequential jobs on one stream.

```sh
build/linux/tinymjpeg-encode /dev/videoX 1280 720 95 input.yuyv capture.jpg
cmp sim_output.jpg capture.jpg
```

See [test data and device checks](../docs/en/simulation/linux-v4l2-m2m.md).
The driver was tested in QEMU with Linux 5.15.0-139-generic. Physical DMA and
board validation are pending. Files under `linux/` use GPL-2.0-only.
