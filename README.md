# TinyMjpeg

TinyMjpeg is an FPGA JPEG encoder that accepts YUYV or RGB888 pixel streams
and produces Baseline JPEG/JFIF images with YCbCr 4:2:2 sampling. Each frame
is encoded independently, allowing continuous image compression.

The encoder provides Verilog-2001 and VHDL-1993 implementations, an AXI4-Stream
video input, an AXI4-Lite control interface, and an 8-bit JPEG output.
Choose the quality mode to suit your application.

- **Full** allows software to change the quality factor through AXI4-Lite.
- **Lite** uses a fixed quality factor selected at synthesis time.

Both modes accept back-to-back frames of different sizes within the configured
limits. The encoder also supports restart markers and EXIF resolution metadata.

## Quick start

Install Python 3.9 or later and add the ModelSim/Questa commands `vlib`, `vlog`,
and `vsim` to your PATH. VHDL simulation also requires `vcom` and mixed-language
simulation support.

Run the smoke tests from the project root.

```sh
python -m pip install -r requirements.txt
python scripts/run_sim.py --sim modelsim --suite smoke
```

The runner generates test images and reference data, compiles the encoder,
and runs the simulation offline. Open `build/modelsim/verilog/<timestamp>/report.json`
to check the results. Each smoke test directory contains the output JPEG
(`frame_0.jpg`) and the simulator log (`simulation.log`).

Use `all` for the functional regression, including precision and consecutive-frame
tests. The longer 720p suite runs separately.

```sh
# Verilog functional regression
python scripts/run_sim.py --sim modelsim --suite all

# VHDL functional regression
python scripts/run_sim.py --sim modelsim --language vhdl --suite all

# Icarus Verilog
python scripts/run_sim.py --sim icarus --suite all

# Full and Lite at 1280x720
python scripts/run_sim.py --sim modelsim --suite 720p
```

The Icarus backend requires `iverilog` and `vvp`. See the
[simulation guide](docs/SIMULATION.md) for GHDL/cocotb setup, test suites,
and result interpretation.

## FPGA integration

Choose one RTL implementation and add its sources to your project in the order
listed in the corresponding manifest. Paths are relative to the project root.

| Implementation | Source manifest |
| --- | --- |
| Verilog | [rtl/files_verilog.f](rtl/files_verilog.f) |
| VHDL | [rtl/files_vhdl.f](rtl/files_vhdl.f) |

The top-level module is `mjpegzero_enc_top`.

| Interface | Purpose |
| --- | --- |
| `clk`, `rst_n` | Encoder clock and active-low reset |
| `s_axis_vid_*` | Video input with `tuser` on the first pixel of a frame and `tlast` on the last pixel of each line |
| `m_axis_jpg_*` | JPEG output with `tlast` on the last byte of each image |
| `s_axi_*` | AXI4-Lite control and status access |

The input supports backpressure through `tready`. **The JPEG output has no
`tready` signal.** The receiver must accept a byte on every cycle with
`tvalid=1`. A DMA that can stall requires a flow-control adapter with a
guaranteed buffering budget or a stallable encoder output. See the
[SoC integration proposal](docs/SOC_INTEGRATION.md) for design options.

### Synthesis parameters

| Parameter | Default | Description |
| --- | --- | --- |
| `LITE_MODE` | 1 | 0 for Full, 1 for Lite |
| `LITE_QUALITY` | 95 | Lite-mode quality factor, from 1 to 100 |
| `IMG_WIDTH` | 1280 | Default width in multiples of 16 pixels |
| `IMG_HEIGHT` | 720 | Default height in multiples of 8 lines |
| `MAX_WIDTH` | 0 | Maximum width, or `IMG_WIDTH` when zero |
| `MAX_HEIGHT` | 0 | Maximum height, or `IMG_HEIGHT` when zero |
| `RGB_INPUT` | 0 | 0 for 16-bit YUYV, 1 for 24-bit RGB888 |
| `HUFF_BANKS` | 4 | Huffman input buffer depth of 2, 4, or 8 blocks |
| `EXIF_ENABLE` | 0 | Enable EXIF resolution metadata |

Both implementations derive the video input width from `RGB_INPUT`. When
updating an existing VHDL instance, remove the `VID_DATA_W` generic.

### Starting a frame

Read `CAPS` at `0x1C` for the maximum dimensions. Write
`(height << 16) | width` to `FRAME_DIM` at `0x18` and read back the accepted
size. Set quality and restart interval before streaming, then set bit 0 of
`CTRL` at `0x00`. Keep input data and markers stable until the encoder
accepts each pixel. Use the last valid JPEG byte to delimit the output.
The `frame_done` status bit can precede the last byte.

See [architecture and interfaces](docs/ARCHITECTURE.md) for pixel ordering,
registers, and the data path. The [simulation guide](docs/SIMULATION.md)
explains coefficient comparisons and timing measurements.

## Directory layout

| Path | Contents |
| --- | --- |
| `rtl/verilog/`, `rtl/vhdl/` | Encoder RTL |
| `tb/` | Top-level, unit, and cocotb testbenches |
| `model/` | Python reference encoder and color conversion models |
| `scripts/` | Simulation runners, test data generators, and checkers |
| `docs/` | Interface and simulation documentation |
| `verification/` | Archived verification reports |
| `build/` | Generated test data, JPEGs, logs, and simulation work libraries |

## Acknowledgments

TinyMjpeg builds on [mjpegZero](https://github.com/lcapossio/mjpegZero) by
Leonardo Capossio (bard0 design). Thank you to Leonardo and the project
contributors for the Verilog and VHDL encoder, Python reference model,
and verification tools. The encoder RTL corresponds to
[upstream revision ca146c0](https://github.com/lcapossio/mjpegZero/commit/ca146c052b81e5e3dc80eb7c34b5f76736cfb1c3).

## License

See [LICENSE](LICENSE) and [NOTICE](NOTICE) for the Apache License 2.0
and the Commons Clause License Condition v1.0.
