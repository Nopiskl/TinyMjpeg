# AXI4-Lite and frame control

**English** | [简体中文](../../zh-CN/architecture/control.md)

The [register bank](../../../rtl/verilog/axi4_lite_regs.v) holds software settings
and status. The [encoder top level](../../../rtl/verilog/mjpegzero_enc_top.v)
latches the current frame's parameters, controls block admission to the pipeline
and counts output bytes. Both use the same clock.

## Frame state machine

```mermaid
stateDiagram-v2
    [*] --> F_IDLE
    F_IDLE --> F_QWAIT: Enabled and first group of lines ready
    F_QWAIT --> F_RUN: Block count known and quantization tables ready
    F_RUN --> F_DRAIN: Last block enters the DCT
    F_DRAIN --> F_IDLE: Final end-of-block code received and writer idle
```

| State | Control actions |
| --- | --- |
| Wait for input `F_IDLE` | Read the dimensions carried by the first group of lines and latch the quality and restart interval |
| Prepare to encode `F_QWAIT` | Calculate the frame's block count, wait for the quantization tables to update and start writing the header |
| Feed blocks `F_RUN` | Allow the next block to start once the header is complete, encoding is enabled and a Huffman buffer slot is free |
| Drain the pipeline `F_DRAIN` | Wait for the final block to finish, the packer to pad the scan and the writer to emit the end marker |

## Per-frame configuration

The external input latches width and height on the first pixel handshake.
These dimensions travel with the image lines into the buffer. The encoder
latches quality and restart interval when the frame leaves `F_IDLE`. The
previous frame may still be draining between these two events.

When only the resolution changes, software can write the next dimensions
as soon as the encoder accepts the first pixel of the current frame. When
several parameters change together, the initial M2M implementation configures
one frame at a time. Wait for the previous frame to finish, write the new
settings and then release the next frame.

Clearing the enable bit pauses input and new block launches. Blocks already
in the pipeline can still produce output. A soft reset clears the data path
and leaves the register bank accessible. Once software clears the reset bit,
resume input with a new frame.

## Registers

The core control port uses 32-bit data and 5-bit byte addresses aligned to
4 bytes. Write addresses and data can arrive independently. Once both arrive,
the register bank merges the selected bytes according to `WSTRB`. The port
allows one outstanding read and one outstanding write.

| Offset | Register | Access and meaning |
| --- | --- | --- |
| `0x00` | CTRL | Bit 0 enables encoding. Bit 1 holds the data path in reset. Write 0 to release reset. |
| `0x04` | STATUS | Bit 0 is busy. Bit 1 is frame_done. Write 1 to clear it. A new event in the same cycle takes priority. Bit 2 indicates a whole-frame input packet boundary error and clears on reset. |
| `0x08` | FRAME_CNT | Read-only. Increments when the last Huffman block completes. |
| `0x0C` | QUALITY | Full mode uses the low 7 bits, clamps the value to 1–100 during encoding and defaults to 95 on reset. Lite mode reads back `LITE_QUALITY` and ignores writes. |
| `0x10` | RESTART | The low 16 bits set the restart interval in MCUs. A value of 0 disables restart markers. |
| `0x14` | FRAME_SIZE | Read-only. Byte count of the last complete JPEG output, including the header and end marker. |
| `0x18` | FRAME_DIM | Width in the low 16 bits and height in the high 16 bits. Reset loads `IMG_WIDTH` and `IMG_HEIGHT`. |
| `0x1C` | CAPS | Read-only. Maximum width in the low 16 bits and maximum height in the high 16 bits. |

Setting `MAX_WIDTH` or `MAX_HEIGHT` to 0 selects the corresponding default
dimension. On a write to `FRAME_DIM`, the hardware rounds width down to a
multiple of 16 pixels and height down to a multiple of 8 lines. It then clamps
the dimensions to the range from 16×8 to the limits in `CAPS`. Use the values
read back from the register to size the input for the actual encoding dimensions.

## AXI wrapper registers

The [wrapper](../../../fpga/rtl/tinymjpeg_axi.sv) extends the address to 6 bits.
Offsets `0x00–0x1C` still access the core. The Linux driver also uses the
registers below. Before each frame, write 2 and then 0 to `CTRL` and wait for
the write responses before configuring the frame.

| Offset | Register | Access and meaning |
| --- | --- | --- |
| `0x20` | ID | Read-only. The current version reads `0x544D4A01`. |
| `0x24` | CAPACITY | Maximum destination size in bytes. Writable while disabled, with `WSTRB` support. A value of 0 blocks input. The wrapper latches the value on the first beat. |
| `0x28` | FLAGS | Read-only. Bit 0 indicates an output packet-end handshake, bit 1 overflow, bit 2 an input `TKEEP` error and bit 3 acceptance of the first beat. |
| `0x2C` | BYTES | Read-only. Latches the valid byte count at the final external output handshake, including for truncated packets. |
| `0x30` | BUS_WIDTH | Read-only. Stream width in bits. |

A soft reset clears `FLAGS` and `BYTES` and preserves `CAPACITY`. Writing the
capacity while the encoder is running returns `SLVERR`. The read channel may
still be waiting after an overflow or input marker error. Software must check
for errors and stop both DMA channels.

## Completion events

| Event | State update | Interpretation |
| --- | --- | --- |
| The packer accepts the last block's end code | Set `frame_done` and increment `FRAME_CNT` | Software can track encoding progress. The JPEG trailer may still be pending. |
| The core transfers the final JPEG byte | Latch `FRAME_SIZE` | On a wide bus, the final byte may still be in the packing register. |
| The wrapper transfers the last beat of the output packet | Latch `BYTES` and set `FLAGS[0]` | The downstream receiver has accepted the valid bytes. Discard any frame that overflowed. |
| The external DMA completes writeback successfully | The destination buffer write is complete | The [M2M driver](linux-v4l2-m2m.md) checks both transfer results and lengths, then returns the buffers. |

## Verification

- Send the write address first in one test and the data first in another. Cover single-byte writes, all byte enables low and delayed response acceptance.
- Write the next dimensions after the current frame's first pixel. Change quality once encoding starts. Check each JPEG's dimensions and quantization tables.
- Compare the timing of the last block's completion, the final JPEG byte and the length register update. Check that each frame increments the counter exactly once.

[Register and consecutive-frame simulation](../simulation/axi.md) · [System architecture](README.md) · [Encoder core](core.md) · [AXI data path](axi-stream.md)
