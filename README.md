# TinyMjpeg

TinyMjpeg is an FPGA JPEG encoder that accepts YUYV or RGB888 pixel streams
and produces Baseline JPEG/JFIF images with YCbCr 4:2:2 sampling. Each frame
is encoded independently, allowing continuous image compression.

The encoder provides Verilog-2001 and VHDL-1993 implementations, an AXI4-Stream
video input, an AXI4-Lite control interface, and an 8-bit JPEG output.
Two quality modes are available:

- **Full**: configure the quality factor at runtime through AXI4-Lite registers.
- **Lite**: set a fixed quality factor through a synthesis parameter.

Image dimensions are configurable. The encoder supports restart markers,
optional RGB color conversion, and EXIF resolution metadata.

## Quick start

Install Python 3.9 or later and add the ModelSim/Questa commands `vlib`, `vlog`,
and `vsim` to your PATH. VHDL simulation also requires `vcom` and mixed-language
simulation support.

From the project root, run:

```sh
python -m pip install -r requirements.txt
python scripts/run_sim.py --sim modelsim --suite smoke
```

The runner generates test images and reference data, compiles the encoder,
and runs the simulation. Results are written to
`build/modelsim/verilog/<timestamp>/`:

- `report.json`: results for each test case.
- `<case>/frame_0.jpg`: the JPEG produced by the encoder.
- `<case>/simulation.log`: the simulation log.

Run the full functional regression or select another implementation:

```sh
# Verilog functional regression
python scripts/run_sim.py --sim modelsim --suite all

# VHDL functional regression
python scripts/run_sim.py --sim modelsim --language vhdl --suite all

# Icarus Verilog
python scripts/run_sim.py --sim icarus --suite all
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
| `s_axis_vid_*` | Video input; `tuser` marks the first pixel of a frame, `tlast` marks the end of a line |
| `m_axis_jpg_*` | JPEG byte output; `tlast` marks the end of a frame |
| `s_axi_*` | AXI4-Lite control and status access |

The input supports backpressure through `tready`. **The JPEG output has no
`tready` signal.** The receiver must accept a byte on every cycle with
`tvalid=1`. Add sufficient buffering if the receiver can stall.

The main parameters are:

| Parameter | Default | Description |
| --- | --- | --- |
| `LITE_MODE` | 1 | 0: Full; 1: Lite |
| `LITE_QUALITY` | 95 | Lite-mode quality factor, from 1 to 100 |
| `IMG_WIDTH` | 1280 | Image width; must be a multiple of 16 |
| `IMG_HEIGHT` | 720 | Image height; must be a multiple of 8 |
| `RGB_INPUT` | 0 | 0: 16-bit YUYV; 1: 24-bit RGB888 |
| `HUFF_BANKS` | 8 | Huffman block-buffer depth: 2, 4, or 8 |
| `EXIF_ENABLE` | 0 | Enable EXIF resolution metadata |

For VHDL, set `VID_DATA_W` to match the input format: 16 for YUYV or 24 for
RGB888. The Verilog implementation derives this width from `RGB_INPUT`.

See [architecture and interfaces](docs/ARCHITECTURE.md) for pixel ordering,
registers, and the data path. The [simulation guide](docs/SIMULATION.md)
describes known numerical differences from the reference model at high quality
settings and how to run the precision tests.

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

## License

See [LICENSE](LICENSE) for the terms of use and distribution.
