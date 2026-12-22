# TinyMjpeg

[English documentation](docs/en/README.md) | [简体中文文档](docs/zh-CN/README.md)

TinyMjpeg is an FPGA JPEG encoder that accepts YUYV or RGB888 pixel streams
and produces Baseline JPEG/JFIF images with YCbCr 4:2:2 sampling. Each frame
is encoded independently, allowing continuous image compression.

The encoder provides Verilog-2001 and VHDL-1993 implementations, AXI4-Stream
input and output with backpressure, and an AXI4-Lite control interface.
Choose the quality mode to suit your application.

- **Full** allows software to change the quality factor through AXI4-Lite.
- **Lite** uses a fixed quality factor selected at synthesis time.

Both modes accept back-to-back frames of different sizes within the configured
limits. The encoder also supports restart markers and EXIF resolution metadata.

![TinyMjpeg encoder pipeline from RGB888 or YUYV input to a JPEG byte stream](docs/assets/encoder-pipeline.svg)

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
# Check whole-frame DMA input, JPEG output stalls and frame lengths
python scripts/run_sim.py --sim modelsim --suite axi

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
[simulation guide](docs/en/simulation/README.md) for GHDL/cocotb setup, test suites,
and result interpretation.

## 720p encoding example

| Source photo · 1280×720 | TinyMjpeg output · Full mode, Q95 |
| :---: | :---: |
| [![Snowy peaks reflected in Lake McDonald](docs/assets/lake-mcdonald.jpg)](docs/assets/lake-mcdonald.jpg) | [![JPEG from the Verilog encoder](docs/assets/lake-mcdonald-q95.jpg)](docs/assets/lake-mcdonald-q95.jpg) |

The Verilog core in ModelSim encoded a 1,843,200-byte YUYV frame into a
380,202-byte JPEG (4.85:1). Open either image at full size to compare
the tree line and its reflection.

All quantized coefficients matched the fixed-point model. In the
[floating-point comparison](verification/reports/modelsim-verilog-lake-mcdonald.json),
7 AC coefficients differed by 2, exceeding the default tolerance of 1.

Photo by GlacierNPS, [Stanton Mountain reflected in Lake McDonald](https://commons.wikimedia.org/wiki/File:Stanton_Mountain_reflected_in_Lake_McDonald.jpg)
(public domain in the US), cropped to 16:9.

## FPGA integration

For memory-to-memory encoding, use the [TinyMjpeg AXI wrapper](fpga/README.md)
with two external DMA channels. It accepts one YUYV frame per packet, packs
JPEG bytes onto a 16-, 32- or 64-bit stream and enforces the destination
buffer limit. The [Linux V4L2 driver](linux/README.md) and example encoder
use single-planar MMAP queues. The [QEMU test](linux/README.md#run-the-driver-in-qemu)
connects these queues to the Verilog encoder through simulated DMA channels.
It covers streaming, error recovery and a 720p byte comparison. Validation
with physical DMA hardware is pending.

![Linux V4L2 M2M driver, external DMA channels and the TinyMjpeg AXI wrapper](docs/assets/axi-system.svg)

```sh
python scripts/verify_axi_ip.py
make -C linux test tools
make -C linux module KDIR=/path/to/kernel/build
```

### Standalone encoder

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
| `s_axis_vid_*` | Video input by default, or one packed YUYV packet per frame with `DMA_INPUT=1` |
| `m_axis_jpg_*` | One JPEG byte per handshake, with `tlast` on the final `D9` byte |
| `s_axi_*` | AXI4-Lite control and status access |

**Connect the new `m_axis_jpg_tready` input** to the receiver's ready signal.
Tie it high for an always-ready receiver. During a stall the encoder holds
`tvalid`, `tdata` and `tlast` until the byte is accepted.

In video mode, assert `tuser` on the first pixel and `tlast` at each line end.
In DMA mode, tie `tuser` low and assert `tlast` only on the final pixel of the
frame. Send one pixel per beat, alternating `{Cb,Y0}` and `{Cr,Y1}`. An early
or missing packet end sets `STATUS[2]` and blocks input. Stop both DMA channels,
discard the incomplete output and pulse `CTRL[1]` before restarting.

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
| `DMA_INPUT` | 0 | 0 for video line framing, 1 for whole-frame packets with `RGB_INPUT=0` |
| `HUFF_BANKS` | 4 | Huffman input buffer depth of 2, 4, or 8 blocks |
| `EXIF_ENABLE` | 0 | Enable EXIF resolution metadata |

Both implementations derive the video input width from `RGB_INPUT`. When
updating an existing VHDL instance, remove the `VID_DATA_W` generic.

### Starting a frame

Read `CAPS` at `0x1C` for the maximum dimensions. Write
`(height << 16) | width` to `FRAME_DIM` at `0x18` and read back the accepted
size. Set quality and restart interval before streaming, then set bit 0 of
`CTRL` at `0x00`. Keep input data and markers stable until the encoder
accepts each pixel. The final `tvalid && tready && tlast` handshake updates
`FRAME_SIZE` at `0x14`. The `frame_done` status bit can precede this handshake.
Wait for the DMA write to complete before reading the destination buffer.

See the [stream interfaces](docs/en/architecture/axi-stream.md) for pixel ordering,
[frame control](docs/en/architecture/control.md) for registers, and the
[encoder core](docs/en/architecture/core.md) for the data path. The [core simulation guide](docs/en/simulation/core.md)
explains coefficient comparisons and timing measurements.

## Directory layout

| Path | Contents |
| --- | --- |
| `rtl/verilog/`, `rtl/vhdl/` | Encoder RTL |
| [`fpga/`](fpga/README.md) | AXI DMA stream wrapper, source manifest and testbench |
| [`linux/`](linux/README.md) | V4L2 M2M driver, device tree example, host tests and encoding tool |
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
and verification tools. The AXI extensions build on
[upstream revision ca146c0](https://github.com/lcapossio/mjpegZero/commit/ca146c052b81e5e3dc80eb7c34b5f76736cfb1c3).

## License

See [LICENSE](LICENSE) and [NOTICE](NOTICE) for the Apache License 2.0
and the Commons Clause License Condition v1.0. The Linux driver, host tests
and userspace tool under `linux/` use GPL-2.0-only.
