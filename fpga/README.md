# TinyMjpeg AXI

Use [`tinymjpeg_axi`](rtl/tinymjpeg_axi.sv) to connect the encoder to two external
packet DMA channels. One job consumes a tightly packed YUYV frame and produces
one JPEG packet. The IP has no DDR master, interrupt controller or board dependencies.

## Source files

Compile [the Verilog core](../rtl/files_verilog.f) or [the VHDL core](../rtl/files_vhdl.f)
first, followed by [the SystemVerilog wrapper](files.f). File paths are relative to
the repository root. A VHDL core requires mixed-language support.

| Parameter | Default | Allowed values |
| --- | ---: | --- |
| `DATA_WIDTH` | 64 | 16, 32 or 64 bits on both streams |
| `MAX_WIDTH` | 1920 | Positive multiple of 16, up to 65520 pixels |
| `MAX_HEIGHT` | 1080 | Positive multiple of 8, up to 65528 lines |
| `HUFF_BANKS` | 4 | 2, 4 or 8 |

The core runs in Full mode with runtime quality, whole-frame input and no EXIF.
The Linux driver caps each dimension at 8192. The wrapper changes bus packing.
Internal throughput remains at most one pixel in and one JPEG byte out per cycle.

## Connections

| Port | Connect to | Contract |
| --- | --- | --- |
| `clk`, `rst_n` | Common clock and synchronous active-low reset | All three interfaces share the clock |
| `s_axi_*` | CPU AXI4-Lite master | 32-bit data, 6-bit byte address, 64-byte aperture |
| `s_axis_*` | DMA memory-to-stream channel `tx` | Low lane first, `Y0 Cb Y1 Cr`, every `TKEEP` bit high, `TLAST` once per frame |
| `m_axis_*` | DMA stream-to-memory channel `rx` | JPEG bytes from lane 0 upwards, use `TKEEP` on the final beat, respect backpressure |

The receive DMA must finish on `TLAST` even for a short packet. The stream path
must preserve packet boundaries. Flush any external FIFOs when cancelling a job.

## One job

1. With both channels idle, write `2` then `0` to `CTRL`. Clear `STATUS.frame_done`
   by writing `2` to `STATUS`. Confirm `ID` and read `CAPS` on first use.
2. Program `FRAME_DIM`, `QUALITY`, `RESTART` and `CAPACITY`. Read back the accepted
   dimensions. Use the same byte limit for the receive descriptor and `CAPACITY`.
3. Start `rx`. Write `1` to `CTRL`, then start `tx` for exactly `width × height × 2` bytes.
4. Check for errors while waiting. On success both DMA channels have completed,
   `FLAGS[0]` is set, and `BYTES` equals `FRAME_SIZE`. Write `0` to `CTRL`.
5. On overflow, invalid input, DMA failure or timeout, stop and synchronize both
   channels, discard the partial packet and reset the job before starting again.
   Input may already have stopped when the first error is reported.

See [register offsets](../docs/en/architecture/control.md#axi-wrapper-registers),
[Linux integration](../linux/README.md) and [wrapper simulation](../docs/en/simulation/axi.md#axi-wrapper).
