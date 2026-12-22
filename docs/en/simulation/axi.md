# AXI interface and frame control simulation

**English** | [简体中文](../../zh-CN/simulation/axi.md)

The [top-level testbench](../../../tb/tb_iverilog.sv) configures the encoder
over AXI4-Lite, feeds pixels through the video port and saves a separate file
for each JPEG packet. Both input and output can stall. The testbench records
only bytes transferred on a successful handshake.

## AXI wrapper

Run the [wrapper test script](../../../scripts/verify_axi_ip.py) from the
project root. By default it checks 16-, 32- and 64-bit buses in turn. Add
`--width 64` to debug just the 64-bit bus. The VHDL core requires mixed-language
simulation support.

```sh
python scripts/verify_axi_ip.py
python scripts/verify_axi_ip.py --language vhdl
python scripts/verify_axi_ip.py --sim icarus --width 64
```

The [testbench](../../../fpga/tb/tb_tinymjpeg_axi.sv) sends the write address
and data on different cycles, delays acceptance of read and write responses,
inserts input gaps and applies output backpressure. Results go to
`build/axi-ip/<simulator>-<language>-<width>/`.

| Stimulus | Checks |
| --- | --- |
| 64×8 at quality 95 with capacities of 1024 and 861 bytes | Both `normal.jpg` and `exact.jpg` are 861 bytes and match `full_q95_64x8_normal` in the [core baseline](../../../verification/reports/modelsim-verilog-all.json) |
| Stall the last beat | `FRAME_SIZE` already holds the full length. `BYTES` stays at 0 and updates to 861 when the handshake completes. |
| Set capacity to 856 or 857 bytes | `full-beat.bin` and `short.bin` contain the corresponding prefixes of the JPEG. Both cases report overflow. |
| Send only the first 8 lines of a 64×16 image with a capacity of 3 bytes | The packet ends and the hardware reports overflow before all input arrives. Encoding works again after reset. |
| Set capacity to 0, omit input `TKEEP` bits or end the packet early | Check for blocked input, `FLAGS[2]` and `STATUS[2]` respectively |

## Register reads and writes

If you have [smoke test](README.md#encode-your-first-image) results, search
the `simulation.log` files in `full_q75_64x8_normal` and `lite_q75_64x8_normal`
for `AXI REGISTER CHECKS`. You can also run the standalone two-frame
[register test](../../../scripts/verify_axi_regs.py) with Icarus.

```sh
python scripts/verify_axi_regs.py --quality 75
python scripts/verify_axi_regs.py --lite --quality 75
```

| Stimulus | Expected result |
| --- | --- |
| Send AW before W and then W before AW in separate tests. Delay assertion of `BREADY` and `RREADY`. | Each write occurs once after both the address and data arrive. Responses and read data stay stable during stalls. |
| Write `RESTART` one byte at a time and use `WSTRB=0` for the last write | Two enabled writes set the register to `0x1234`. A write with all strobes low leaves the value unchanged. |
| Write `QUALITY` in Full and Lite modes | Full reads back the written value. Lite continues to report the fixed quality after a write of a different value. |
| Read the frame count, length and status, then write 1 to bit 1 of `STATUS` | In the standalone two-frame test, `FRAME_CNT=2`, `FRAME_SIZE` equals the final frame's actual byte count and `frame_done` clears |

See [Frame control](../architecture/control.md#registers) for register offsets
and when settings take effect.

## Consecutive frames and configuration changes

```sh
python scripts/run_sim.py --sim modelsim --suite stream
```

| Case directory | Stimulus | Checks |
| --- | --- | --- |
| `stream_dimensions` | Stream consecutive RGB images and write the next dimensions after the current frame's first pixel handshake | The JPEGs measure 128×24, 64×8 and 256×16 in order, each with EXIF. Also check `CAPS` readback and `FRAME_DIM` alignment and clamping. |
| `stream_control` | Change quality from 75 to 50 during the first frame, briefly clear enable and insert input gaps | Quantization tables match Q75, Q50 and Q50 in order. The restart interval is 2 MCUs. |
| `stream_lite` | Send two consecutive frames in Lite mode at Q100 with two Huffman buffers | Both 64×8 images decode and every fixed-point coefficient matches |
| `stream_wide` | Send a 4096×8 image | Dimensions and block count are correct and no lines are truncated |

Open `stream.log` in the case directory for each frame's dimensions, quality,
length and coefficient differences. The first frame is `run/sim_output_f0.jpg`.
The input pattern changes between frames to help detect duplicates and mixed-up
results.

To reproduce a single scenario, use [verify_stream.py](../../../scripts/verify_stream.py).
The following commands test early dimension writes, a mid-frame quality change
and a byte-for-byte comparison of both RTL implementations, respectively.

```sh
python scripts/verify_stream.py --sim modelsim-verilog --dims 128x24,64x8,256x16 --dims-early --rgb --exif
python scripts/verify_stream.py --sim modelsim-vhdl --quality2 50 --toggle-enable --restart 2 --gaps
python scripts/verify_stream.py --sim cocotb-vhdl --xcheck --width 64 --height 16 --restart 3 --gaps
```

Standalone runs write results to `build/sim_stream/`. The third command runs
VHDL with GHDL and the [cocotb testbench](../../../tb/cocotb/test_stream.py),
then runs Verilog with Icarus and compares each pair of JPEGs. Install both
simulators and the [cocotb dependencies](core.md#use-cocotb).

## Inspect handshakes and frame boundaries

| Waveform | What to count |
| --- | --- |
| `s_axis_vid_*` | In video mode, check `TUSER` on the first pixel and `TLAST` at each line end. In whole-frame mode, only the last pixel carries `TLAST`. |
| `m_axis_jpg_*` | Accept one byte only when `TVALID && TREADY`. Check that `TLAST` coincides with the `D9` byte in `FF D9`. |
| `STATUS` and `FRAME_SIZE` | `frame_done` can precede the last JPEG byte. Finish counting at the output packet boundary and then check the length. |

Run this command to isolate packer stalls and restart boundaries.

```sh
python scripts/run_sim.py --sim modelsim --suite unit
```

The [backpressure test](../../../tb/unit/tb_packer_backpressure.sv) periodically
deasserts the packer's `out_ready`, reconstructs the output bits and compares
them bit for bit with the accepted codewords. The
[restart test](../../../tb/unit/tb_packer_restart.sv) checks the padding after
a 13-bit codeword and expects `AA AF FF D0`. Both tests cover only the internal
packer.

## Whole-frame input and output backpressure

```sh
python scripts/run_sim.py --sim modelsim --suite axi
python scripts/run_sim.py --sim modelsim --language vhdl --suite axi
```

The testbench emulates read and write DMA pacing at the AXI4-Stream ports.
The 720p case tests only the adapter. The Full and Lite cases each encode
three consecutive frames of 128×24, 64×8 and 256×16. Platform DMA and DDR
testing requires the target board.

| Stimulus | Pass criteria |
| --- | --- |
| In the [720p adapter test](../../../tb/unit/tb_axis_frame_adapter.sv), stall the last pixel of every line for 3 cycles | The input packet ends once. The video port accepts 921,600 pixels, 1 frame-start marker and 720 line-end markers. |
| End the packet early or omit the end marker on the last pixel | Both cases set `STATUS[2]` and stall input. A soft reset clears the error and the next valid frame decodes. |
| Deassert `TREADY` during the header, both quantization tables, the first compressed byte and the final `D9` byte. Add random stalls elsewhere. | The first compressed byte waits 4,096 cycles. Data and markers stay stable during stalls. The whole-frame JPEG matches the always-ready, line-based result byte for byte. |
| Read registers before and after each frame's final byte handshake | Before the handshake, `FRAME_SIZE` still holds the previous frame's length. Afterwards it equals the current frame's accepted byte count. `FRAME_CNT` increments once per frame. |

Open `stream.log` under `axi_full/` or `axi_lite/`. All three frames should
show `IDENTICAL`. Outputs are in `run/sim_output_f*.jpg` and the line-based
reference files are in `run/direct_video/`. To check just output stalls, run
the command below. The reference files are in that run's `always_ready/` directory.

```sh
python scripts/verify_stream.py --sim modelsim-verilog --output-stalls --rgb --exif --dims 128x24,64x8,256x16 --dims-early
```

[AXI data path](../architecture/axi-stream.md) · [Linux driver verification](linux-v4l2-m2m.md) · [Simulation guide](README.md)
