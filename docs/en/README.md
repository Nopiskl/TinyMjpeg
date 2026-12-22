# TinyMjpeg developer documentation

**English** | [简体中文](../zh-CN/README.md)

TinyMjpeg provides Verilog and VHDL implementations of a JPEG encoder. It accepts
line-based video or one YUYV packet per frame and supports backpressure on the
JPEG output. Memory-to-memory encoding uses the [AXI wrapper](../../fpga/README.md)
and the [Linux V4L2 M2M driver](../../linux/README.md). The target platform
provides the DMA channels and board hardware.

[Milestones](Milestone.md) · [System architecture](architecture/README.md) · [Simulation and verification](simulation/README.md) · [Verification records](../../verification/README.md)

## Browse by module

| Module | Architecture | Simulation and verification |
| --- | --- | --- |
| JPEG encoder core | [Line buffering, block scheduling and compression pipeline](architecture/core.md) | [Images, coefficients and throughput](simulation/core.md) |
| AXI wrapper | [Stream interfaces](architecture/axi-stream.md#axi-wrapper) and [registers](architecture/control.md#axi-wrapper-registers) | [Bus widths, final beats and capacity limits](simulation/axi.md#axi-wrapper) |
| AXI data path | [Video line boundaries, JPEG packet boundaries and backpressure](architecture/axi-stream.md) | [Whole-frame input and output backpressure](simulation/axi.md#whole-frame-input-and-output-backpressure) |
| AXI4-Lite control | [Registers and frame state machine](architecture/control.md) | [Register reads and writes](simulation/axi.md#register-reads-and-writes) |
| Linux V4L2 M2M | [Buffer ownership and DMA scheduling](architecture/linux-v4l2-m2m.md) | [Host checks, QEMU co-simulation and device testing](simulation/linux-v4l2-m2m.md) |

For your first run, start with [Encode your first image](simulation/README.md#encode-your-first-image).
