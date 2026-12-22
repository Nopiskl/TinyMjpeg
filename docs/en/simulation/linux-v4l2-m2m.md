# Linux V4L2 M2M driver verification

**English** | [简体中文](../../zh-CN/simulation/linux-v4l2-m2m.md)

Submit one YUYV frame to the `OUTPUT` queue and retrieve a JPEG from the
`CAPTURE` queue. Compare it byte for byte with the RTL output for the same
input and settings. You can run the host tests and build the module before
you have a board.

## Host checks

On Linux, change to the project root. The first command needs only a C compiler
and Linux userspace headers. The second uses the target kernel's build directory.
See the [driver build instructions](../../../linux/README.md) for configuration
requirements.

```sh
make -C linux test tools
make -C linux module KDIR=/path/to/kernel/build
modinfo build/linux/module/tinymjpeg.ko
```

The [host tests](../../../linux/tests/test-job.c) call the
[driver's completion logic](../../../linux/drivers/media/platform/tinymjpeg/tinymjpeg.h)
directly. The 38 checks cover notification order, cancellation, error flags,
capacity and length. A successful run prints `PASS: 38 driver completion checks`.
These tests run without starting kernel queues or triggering real DMA callbacks.

## Prepare reference data

If you have [720p simulation results](core.md#full-frame-simulation), open
`full_q95_1280x720_normal/` next to the local `report.json`. Use the same
settings on the device, with Full mode, quality 95, EXIF disabled and restart
markers disabled.

| File | Purpose |
| --- | --- |
| `test_vectors/yuyv_720p.hex` | The 16-bit pixel words sent to the RTL during this run |
| `input.yuyv` | Raw image converted for the application, with 2,560 bytes per line |
| `sim_output.jpg` | RTL output from this run, used as the reference for device encoding |

Run the following Python code in the case directory. It writes the low byte
of each word first, so two neighboring pixels occupy four bytes in
`Y0 Cb Y1 Cr` order.

```python
from pathlib import Path

raw = bytearray()
with Path("test_vectors/yuyv_720p.hex").open(encoding="ascii") as words:
    for word in words:
        raw.extend(int(word, 16).to_bytes(2, "little"))

assert len(raw) == 1280 * 720 * 2
Path("input.yuyv").write_bytes(raw)
```

If you only have the [archived report](../../../verification/reports/modelsim-verilog-720p.json),
run `python scripts/generate_test_vectors.py` from the project root and read
the input from `build/vectors/yuyv_720p.hex`. After encoding on the device,
compare `sha256sum capture.jpg` with `frames[0].sha256` from the report for
the same RTL revision and settings.

The raw image is exactly 1,843,200 bytes. The archived JPEG is 776,979 bytes.
Compressed size varies with image content and settings, so the sample length
cannot determine the required destination buffer capacity.

## QEMU co-simulation

The guest runs Linux, the production driver and the userspace application.
A separate [test module](../../../linux/tests/qemu/tmj_sim.c) provides a
register window and two DMAengine channels. The host reads the YUYV data,
dimensions, quality and capacity through 4 MiB of shared memory, runs the
Verilog encoder and returns the JPEG to the guest's CAPTURE buffer.

```text
QEMU   /dev/video0 → V4L2 M2M → tinymjpeg.ko → tmj_sim.ko
                                                  ↕ Shared memory
Host   AXI testbench ←→ tinymjpeg_axi ←→ Verilog encoder core
```

### Run the test

Use an x86-64 Linux host with a matching kernel image, build directory and
uncompressed media modules. The host needs Python, a static BusyBox binary,
cpio, QEMU, a C toolchain that supports static linking and Icarus Verilog.
`--compliance` requires v4l-utils. `--hd` requires Verilator and a C++ compiler.
Before the first run, install the Python dependencies as described in
[Environment setup](README.md#environment-setup). Skip vector generation if
the input vectors are already available.

```sh
python3 scripts/generate_test_vectors.py
version=5.15.0-139-generic
python3 linux/tests/qemu/run.py \
    --kernel "/boot/vmlinuz-$version" \
    --kdir "/lib/modules/$version/build" \
    --modules "/lib/modules/$version" \
    --compliance --hd
```

Replace the version with the kernel version you prepared. The script loads
and unloads the modules in the guest. The host does not need to load the
driver. To specify a static BusyBox binary and a SeaBIOS directory, pass
`--busybox` and `--bios-dir` respectively. The default sample is 64×8.
With `--hd`, the test reloads the simulated device with maximum dimensions
of 1280×720.

### Test coverage

| Scenario | Pass criteria |
| --- | --- |
| `v4l2-compliance -s 2` | Check formats, controls, buffers and MMAP streaming, including blocking waits, select and epoll |
| Only CAPTURE starts streaming | The read DMA start count stays unchanged. Once both queues are ready, JPEG reception starts first. |
| TX finishes first or RX finishes first | Allow the first callback and delay the second. Nonblocking dequeue returns `EAGAIN` on both queues. After the second callback, each queue yields exactly one buffer. |
| Two file handles each queue three buffer pairs | Quality settings 95 and 50 remain independent. Check each JPEG, length, buffer index, timestamp and sequence number. |
| DMA descriptor preparation failure, transfer failure, packet boundary or mask error, overflow, zero length, count or residue mismatch, timeout | All 11 cases return the affected frame with an error and a JPEG length of 0. The next frame on the same stream is correct. |
| Stop streaming, close the file or unbind the platform driver mid-transfer | Trigger delayed callbacks before DMA synchronization completes. The first frame is correct after restarting the stream, reopening the file or rebinding the driver. |
| 720p at quality 95 | The guest computes SHA-256 for the file saved by the application. The result matches the [archived baseline](../../../verification/reports/modelsim-verilog-720p.json). |

The [queue test](../../../linux/tests/qemu/test-v4l2.c) operates the device
through standard ioctls. The [host script](../../../linux/tests/qemu/run.py)
starts a separate RTL simulation for each encode job. It uses the
[Icarus testbench](../../../fpga/tb/tb_tinymjpeg_axi.sv) for 64×8 and the
[Verilator testbench](../../../linux/tests/qemu/encoder.cpp) for 720p. The
test keeps the driver's 2-second timeout. On a busy host, check simulation
runtime when investigating a timeout.

### Output files

| File under `build/linux/qemu/` | Contents |
| --- | --- |
| `guest.log` | Kernel boot, V4L2 compliance checks, queue tests and module unload results |
| `report.json` | Written on success. Includes the driver digest, check results and the dimensions, quality, capacity, length and SHA-256 of each RTL transfer. |
| `720p.jpg` | JPEG returned by the host with `--hd` enabled. The guest checks the userspace file separately. |
| `verilator.log` | Build log and width warnings for the 720p model |

This test verifies frame-level data exchange. The simulated module uses memory
copies and software completion notifications, with a separate reset for each
frame. Real DMA bus timing, cache coherency, external FIFO flushing, sustained
frame rate and on-board latency require separate verification.

## Single-frame device test

Connect the clock, registers and DMA channels as shown in the
[device tree example](../../../linux/devicetree/tinymjpeg.dtsi) and boot the
matching kernel. Load the driver and replace `/dev/videoX` with the actual
device node. Use the input and RTL output from the same test case.

```sh
build/linux/tinymjpeg-encode /dev/videoX 1280 720 95 input.yuyv capture.jpg
```

The [example application](../../../linux/tools/tinymjpeg-encode.c) uses
single-planar MMAP and follows the [V4L2 M2M interface](https://docs.kernel.org/userspace-api/media/v4l/dev-mem2mem.html)
and [encoder format negotiation procedure](https://docs.kernel.org/userspace-api/media/v4l/dev-encoder.html).

| Step | Application action | What to check |
| --- | --- | --- |
| Query the device | Call `VIDIOC_QUERYCAP` | Single-planar M2M and streaming I/O support |
| Negotiate formats | Use `VIDIOC_S_FMT` to set CAPTURE to JPEG first and OUTPUT to YUYV second. Set quality to 95 and read back both formats. | Verify 1280×720 dimensions and a raw stride of 2,560 bytes. Record `sizeimage` for the compressed format. |
| Prepare buffers | Call `VIDIOC_REQBUFS`, `VIDIOC_QUERYBUF` and `mmap` on each queue | Confirm that destination capacity meets the negotiated size. Copy `input.yuyv` into the source buffer. |
| Submit a frame | Use `VIDIOC_QBUF` to queue the empty destination and the source with `bytesused` set to 1,843,200. Call `VIDIOC_STREAMON` on both queues. | Record the source timestamp and confirm that both queues have started. |
| Retrieve the result | Wait for readiness and call `VIDIOC_DQBUF` on each queue. Check error flags, timestamps and lengths, save `capture.jpg` and call `VIDIOC_STREAMOFF` on both queues. | A successful frame satisfies `0 < bytesused <= destination capacity` and `bytesused` matches `FRAME_SIZE` for that frame. |

Save only the valid data indicated by CAPTURE [`bytesused`](https://docs.kernel.org/userspace-api/media/v4l/buffer.html).
Place `capture.jpg` and `sim_output.jpg` in the same directory and compare
them on Linux.

```sh
cmp sim_output.jpg capture.jpg
python -c "from PIL import Image; im = Image.open('capture.jpg'); im.load(); print(im.size)"
```

The single-frame test passes when `cmp` returns 0 and a full decode yields
`(1280, 720)`. Next, submit two images with different content and timestamps
in succession and match each output by timestamp. The example application
processes each pair of files in order during one streaming session and checks
sequence numbers.

```sh
build/linux/tinymjpeg-encode /dev/videoX 1280 720 95 a.yuyv a.jpg b.yuyv b.jpg
```

Separately, stop streaming mid-transfer and restart it. Verify that the first
frame decodes independently and contains no data left over from the previous job.

[Linux driver architecture](../architecture/linux-v4l2-m2m.md) · [AXI simulation](axi.md) · [Simulation guide](README.md)
