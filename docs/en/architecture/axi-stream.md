# AXI data path

**English** | [简体中文](../../zh-CN/architecture/axi-stream.md)

Both input modes share the `s_axis_vid_*` ports. The synthesis parameter
`DMA_INPUT` selects what the end of a packet means. On both input and output,
a transfer occurs when `TVALID && TREADY`. See [Control logic](control.md)
for register access and per-frame settings.

## AXI wrapper

[`tinymjpeg_axi`](../../../fpga/rtl/tinymjpeg_axi.sv) connects to two DMA
channels on the target platform. `DATA_WIDTH` sets the width of both streams
to 16, 32 or 64 bits and defaults to 64. Both streams carry the first byte in
the least significant byte lane.

| Port | Per handshake | End of packet |
| --- | --- | --- |
| `s_axis_*` | Unpack 1, 2 or 4 YUYV pixels from low to high bits. All `TKEEP` bits must be 1. | Assert `TLAST` on the final beat. After unpacking, only the last pixel carries the end marker. |
| `m_axis_*` | Pack JPEG bytes starting at the least significant byte. `TKEEP` identifies the valid lanes. | Assert `TLAST` on receipt of the final `D9` byte or when the output reaches the capacity limit. |

An 861-byte JPEG takes 108 beats on a 64-bit output. The last beat carries
5 valid bytes with `TKEEP=0x1F`. Data, `TKEEP` and `TLAST` remain stable
while the receiver stalls. If the frame exceeds the limit, the hardware
truncates it. Software must check the [wrapper status](control.md#axi-wrapper-registers),
discard the truncated result and reset the hardware.

## Core ports and data boundaries

| Interface | Data format | Boundary markers |
| --- | --- | --- |
| Video input, `DMA_INPUT=0` | 16-bit YUYV or 24-bit RGB888 | `TUSER` marks the start of the frame and `TLAST` marks the end of each line |
| Whole-frame input, `DMA_INPUT=1` | 16-bit YUYV, requires `RGB_INPUT=0` | Tie `TUSER` low and assert `TLAST` only on the last pixel of the frame |
| `m_axis_jpg_*` | 8-bit JPEG, one byte per beat | `TLAST` coincides with the `D9` byte of the `FF D9` end marker |

## Input adapter

The read DMA channel transfers `width × height × 2` bytes per frame. The
[input adapter](../../../rtl/verilog/axis_frame_adapter.v) latches the dimensions
on the first pixel handshake and generates internal frame-start and line-end
markers by counting accepted pixels. The row and column counters hold their
values during stalls. Writing the next frame's dimensions early leaves the
current line length unchanged.

The [input buffer](../../../rtl/verilog/input_buffer.v) accepts `{Cb,Y}` at even
pixel positions and `{Cr,Y}` at odd positions. This matches the
[Y0, Cb, Y1, Cr](https://docs.kernel.org/userspace-api/media/v4l/pixfmt-packed-yuv.html)
byte order in memory. The RGB888 input accepts `{R,G,B}` with 8 bits per
component. The initial M2M integration uses only YUYV.

If `TLAST` arrives early or is missing on the final pixel, the adapter accepts
and discards that beat, blocks further input and sets `STATUS[2]`. The encoder
may already have emitted part of a JPEG. Stop and synchronize both DMA channels,
discard the incomplete output and write `2` followed by `0` to `CTRL` to flush
the pipeline. Resume at the first pixel of a new frame. Software must handle
the timeout if the source stops sending data mid-frame.

## Output backpressure

Connect `m_axis_jpg_tready` to the downstream ready signal. Tie it high if
the receiver is always ready. An empty output register can load one byte.
While a byte is waiting for acceptance, the register holds the data, valid
signal and end-of-packet flag stable.

```mermaid
flowchart RL
    dma["Write DMA"] -->|Receiver ready| writer["JFIF writer"]
    writer -->|scan_ready| packer["Bitstream packer"]
    packer -->|bp_ready| huff["Huffman encoder"]
    huff -->|Free block slots| ctrl["Block scheduler"]
    ctrl -->|Allow new blocks| buf["Line buffer"]
```

- The [JFIF writer](../../../rtl/verilog/jfif_writer.v) freezes the header index and
  pauses scan reads during output stalls. In Full mode it also deasserts
  `qt_rd_en` and retains the prefetched quantization table entry.
- The [packer](../../../rtl/verilog/bitstream_packer.v) supports internal
  backpressure. The writer consumes the packer's end-of-scan indication and
  signals the end of the external packet when it writes the JPEG end marker.
- The [block scheduler](core.md#block-scheduling-and-buffering) lets active
  blocks finish. It stops launching new blocks when no buffer slots remain.
  Input stalls once the line buffer fills.

Count output bytes only when both `TVALID` and `TREADY` are asserted.
With an external width converter, place the first byte in the lowest lane,
use `TKEEP` to mark the valid bytes of the last beat and start the next
frame on a new beat.

## Verification

Insert stalls at the end of video lines and on the final JPEG byte. Encode
the same image using whole-frame and line-based input, then compare the valid
bytes and frame lengths. See [Whole-frame input and output backpressure](../simulation/axi.md#whole-frame-input-and-output-backpressure).

[AXI simulation](../simulation/axi.md) · [System architecture](README.md) · [Encoder completion and writeback](control.md#completion-events)
