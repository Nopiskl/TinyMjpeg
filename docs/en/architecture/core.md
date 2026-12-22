# JPEG encoder core

**English** | [简体中文](../../zh-CN/architecture/core.md)

The [Verilog top level](../../../rtl/verilog/mjpegzero_enc_top.v) and the
[VHDL top level](../../../rtl/vhdl/mjpegzero_enc_top.vhd) share the module name
`mjpegzero_enc_top` and the same data path. Choose one implementation for
synthesis or simulation. For source file order, see the
[Verilog manifest](../../../rtl/files_verilog.f) or the [VHDL manifest](../../../rtl/files_vhdl.f).

## Data path

```mermaid
flowchart LR
    rgb["RGB888"] --> cvt["Color conversion"]
    cvt --> buf["Line buffer"]
    yuv["YUYV"] --> buf
    buf --> dct["2D DCT"]
    dct --> q["Quantization"]
    q --> h["Huffman coding"]
    h --> p["Bitstream packing"]
    p --> j["JFIF writer"]
    q -.->|Full mode quantization tables| j
    j --> jpg["JPEG"]
```

| Module | Inputs and outputs |
| --- | --- |
| `rgb_to_ycbcr` | Converts optional RGB888 input to the internal YUYV format |
| `input_buffer`, `bram_sdp` | Buffer eight lines at a time and read out 8×8 blocks in MCU order |
| `dct_2d`, `dct_1d` | Apply fixed-point transforms to the rows and then the columns of each block, emitting frequency coefficients column by column |
| `quantizer` | Quantizes coefficients with the luma or chroma table. In Full mode it also supplies the tables for the file header. |
| `huffman_encoder` | Reorders coefficients in zigzag order as it writes the block buffer, then applies DC differential coding, AC run-length coding and Huffman coding |
| `bitstream_packer` | Packs variable-length codes into bytes and handles byte stuffing, restart markers and end-of-frame padding |
| `jfif_writer` | Writes the header and optional EXIF data before the compressed scan and appends the JPEG end marker |

## Block scheduling and buffering

With 4:2:2 sampling, one minimum coded unit (MCU) covers 16×8 pixels. The
encoder processes the left Y, right Y, Cb and Cr blocks of each MCU in that
order. A frame contains
`(width / 16) × (height / 8) × 4` blocks.

The input buffer can start accepting the next frame while the previous frame
is still leaving the encoder. Each block entering the DCT reserves one Huffman
buffer slot until the packer accepts its end-of-block code. When all slots are
in use, the scheduler stops launching blocks. Blocks in flight run to completion.
`HUFF_BANKS` accepts 2, 4 or 8 and defaults to 4. See the
[frame state machine](control.md#frame-state-machine) for the launch conditions.

## Throughput estimates

At 64 cycles per block and four blocks per MCU, the core needs an average of
two cycles per pixel. These estimates exclude header generation, pipeline
drain time, encoding stalls on complex images and downstream stalls.

| Target | YUYV payload bandwidth | Ideal minimum core clock |
| --- | ---: | ---: |
| 720p60 | 110.592 MB/s | 110.592 MHz |
| 1080p30 | 124.416 MB/s | 124.416 MHz |
| 1080p60 | 248.832 MB/s | 248.832 MHz |

## Verification

- Run the same samples through the Python model and the RTL. Check sampling, quantization tables, coefficients and full image decoding.
- Feed consecutive frames of different sizes. Check block counts, restart marker positions and the reset of DC predictors between frames.
- Compare the Verilog and VHDL JPEGs byte for byte for each frame with identical settings. For cycle counts, see [Measure throughput](../simulation/core.md#measure-throughput).

[Core simulation](../simulation/core.md) · [System architecture](README.md) · [AXI data path](axi-stream.md) · [Control logic](control.md)
