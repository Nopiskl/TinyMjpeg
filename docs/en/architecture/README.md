# TinyMjpeg system architecture

**English** | [简体中文](../../zh-CN/architecture/README.md)

TinyMjpeg accepts a video stream and produces one self-contained JPEG per frame.
The RTL includes the encoder core, video input, JPEG byte output and an AXI4-Lite
control port. The diagram shows how these components fit into a Linux
memory-to-memory encoder. The [AXI wrapper](../../../fpga/README.md) has passed
RTL simulation, and the [Linux driver](../../../linux/README.md) has run with
the Verilog encoder in QEMU. The external DMA channels still need testing on
the target platform.

## Data and control flow

```mermaid
flowchart TB
    app["Linux application"] <-->|Raw and JPEG buffers| driver["V4L2 M2M driver"]
    driver -.->|DMAengine| rd["Read DMA"]
    driver -.->|AXI4-Lite| regs["Registers and frame control"]
    driver -.->|DMAengine| wr["Write DMA"]
    src["YUYV in memory"] --> rd
    rd --> adapter["Unpack YUYV pixels and generate line and frame markers"]
    adapter --> core["JPEG encoder core"]
    regs -.->|Dimensions, quality and restart interval| core
    core --> out["Pack JPEG bytes and enforce capacity"]
    regs -.->|Destination capacity| out
    out --> wr
    wr --> dst["JPEG in memory"]
```

The read and write DMA channels can run concurrently. The driver prepares the
JPEG receiver before starting the read from the source buffer. Each job uses
one pair of buffers. The driver schedules the next frame once both transfers
have completed and it has recorded the file length.

| Component | Responsibilities | Main interfaces |
| --- | --- | --- |
| [Encoder core](core.md) | Organize pixels into blocks and produce a JPEG with a header and end marker | Video pixels, compressed bytes |
| [AXI data path](axi-stream.md) | Reconstruct video lines from a whole-frame input packet and deliver complete JPEG packets downstream | AXI4-Stream |
| [Control logic](control.md) | Latch settings, schedule blocks and track encoding progress and output length | AXI4-Lite |
| [Linux driver](linux-v4l2-m2m.md) | Pair buffers, coordinate DMA and return results to the application | V4L2 M2M, Videobuf2, DMAengine |

## External DMA and integrated memory access

| Design | Memory access | When to use it |
| --- | --- | --- |
| TinyMjpeg AXI | The platform supplies read and write DMA channels. The encoder handles streams only. | A Linux DMA driver is available and the write channel supports variable-length packets. |
| TinyMjpeg Subsystem | The subsystem manages source and destination addresses, capacity and AXI read and write responses. | The platform lacks a suitable DMA engine, or the design must provide memory access and encoding as a standalone unit. |

TinyMjpeg AXI uses a single clock and runs in Full mode. The core emits one JPEG
byte at a time. The wrapper packs these bytes into a 16-, 32- or 64-bit stream.
The driver sets the capacity to match the destination buffer. The hardware
ends the output packet when it reaches this limit.

A future direct connection to TinyISP could feed pixels into the video input,
eliminating the need to write the raw image to memory and read it back. If the
camera cannot pause, the design must also handle frame buffering and dropped frames.

## Integration testing

Run the core simulation and memory-to-memory encoder with the same YUYV image
and settings. Compare the valid JPEG bytes and check the decoded dimensions.
Then submit two different images back to back. Check the length and source of
each result to catch any mix-up between frames.

[Simulation and verification](../simulation/README.md) · [Milestones](../Milestone.md) · [Documentation](../README.md)
