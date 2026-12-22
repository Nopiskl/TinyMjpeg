# JPEG encoder core simulation

**English** | [简体中文](../../zh-CN/simulation/core.md)

Generate two JPEGs from the same pixel data. Use the RTL output to check file
structure and decoding, and the Python reference output to compare quantization
tables and coefficients. For your first run, start with a
[64×8 image](README.md#encode-your-first-image).

## Testbench

```mermaid
flowchart LR
    src["Test image"] --> pixels["YUYV / RGB888"]
    pixels --> tb["Testbench"] --> rtl["Encoder core"] --> jpg["RTL output"]
    pixels --> model["Python reference model"] --> ref["Reference JPEG"]
    jpg --> check["Full decode, quantization table and coefficient checks"]
    ref --> check
```

| Entry point | Inputs and outputs |
| --- | --- |
| [Test vector generator](../../../scripts/generate_test_vectors.py) | Generates a 720p gradient, cropped samples, grayscale and checkerboard patterns, intermediate DCT and quantization data and a reference JPEG in `build/vectors/` |
| [Small-image testbench](../../../tb/tb_iverilog.sv) | Drives the video and register interfaces and saves each frame as `frame_0.jpg`, `frame_1.jpg` and so on |
| [Full-frame testbench](../../../tb/tb_mjpegzero_enc.sv) | Takes 1280×720 YUYV input and writes `sim_output.jpg` |
| [Result checker](../../../scripts/run_sim.py) | Compares the output with the [reference encoder](../../../model/jpeg_encoder.py) and writes per-frame results to `result.json` in the case directory |

Regular simulations regenerate the test vectors. To inspect just the input
pixels or intermediate data, run `python scripts/generate_test_vectors.py`.

## Functional regression

```sh
python scripts/run_sim.py --sim modelsim --suite regression
```

| Case | Pass criteria |
| --- | --- |
| Standard frames, RGB, input gaps, a minimum-size 16×8 image and a 64×16 image spanning two MCU rows | Both SOI and EOI are present, Pillow fully decodes the image, and dimensions, 4:2:2 sampling, quantization tables and coefficients match expectations |
| Two consecutive frames | Each file decodes independently and passes the per-frame comparison |
| EXIF | The TIFF structure, resolution and units in APP1 match the settings |
| Restart markers | DRI and RST markers are present. Decoded pixels match RTL output at the same mode and quality with restart markers disabled. |

In `result.json`, `pillow_full_decode` indicates a successful full decode, and
`quantization_tables_match` indicates that the tables match. To change dimensions
or quality between frames, use the [consecutive-frame tests](axi.md#consecutive-frames-and-configuration-changes).

## Coefficient comparison

```sh
python scripts/run_sim.py --sim modelsim --suite precision
python scripts/run_sim.py --sim modelsim --language vhdl --suite precision
```

The `precision` suite tests a 64×8 Q100 image and a 64×16 Q95 image in both
Full and Lite modes. `max_dc_difference` and `max_ac_difference` give the maximum
absolute differences between the quantized DC and AC coefficients and their
floating-point references. Both should be ≤ 1.

If a difference exceeds the limit, first check that the reference model uses
the same component values as the RTL input.

- For YUYV, extract 8-bit Y, Cb and Cr from the 16-bit words sent to the RTL.
  Computing floating-point components directly from the original image adds
  differences from input rounding.
- For RGB888, use the [color conversion model](../../../model/yuyv_convert.py)
  to reproduce hardware rounding. Take Cb from even pixels and Cr from odd pixels.

The [stream test script](../../../scripts/verify_stream.py) also compares each
coefficient using the fixed-point DCT and reciprocal quantization rules. It
requires `fixed_mismatches=0`. A few RGB Q100 samples with dimension changes
show a floating-point difference of up to 2. To inspect those cases separately,
use `--coeff-check fixed`. This still requires an exact fixed-point match and
prints `float_max_diff`. The default regression and `precision` retain the
floating-point limit of 1.

## Full-frame simulation

```sh
python scripts/run_sim.py --sim modelsim --suite 720p
```

In the report directory, open `full_q95_1280x720_normal/` or
`lite_q95_1280x720_normal/`. The input for that run is `test_vectors/yuyv_720p.hex`.
Python produces `reference.jpg` and the RTL produces `sim_output.jpg`.
The [Linux single-frame test](linux-v4l2-m2m.md#prepare-reference-data)
uses the input and RTL output from the same case.

## Measure throughput

```sh
python scripts/measure_throughput.py --sim modelsim --quality 75 95 100 --rows 0 360
python scripts/measure_throughput.py --sim icarus --quality 100 --rows 0 --min-fps 75
```

The [measurement script](../../../scripts/measure_throughput.py) runs the
Verilog encoder on 1280×8 strips starting at the specified rows. `cyc/blk`
reports the average cycles per block from the first block launch to the final
end-of-block (EOB) code. The `720p fps` estimate assumes a 150 MHz clock and
28,800 blocks per frame. It excludes pipeline fill at frame start, drain time
at frame end and downstream stalls.

A high `ring full` count points to the Huffman block buffer. A high `pk stall`
count points to the packer. The script saves strip JPEGs under `build/perf/`.
The second command fails if the estimated frame rate falls below 75 fps.

## Use cocotb

```sh
python -m pip install -r requirements-cocotb.txt
python tb/cocotb/test_runner.py vhdl full 95 2
python tb/cocotb/test_runner.py vhdl lite 75 2
python tb/cocotb/test_runner.py verilog full 95 2
```

The [test runner](../../../tb/cocotb/test_runner.py) takes the language, mode,
quality and frame count in that order. It uses GHDL for VHDL and Icarus for
Verilog. Supported quality settings are 50, 75, 95 and 100. The runner saves
per-frame coefficient comparisons under `build/cocotb/`. Use `run_sim.py`
to check full JPEG decoding.

## Additional checks

| Check | Command |
| --- | --- |
| Huffman ROM | `python scripts/verify_huffman_rom.py` |
| Lite fixed quality tables | `python scripts/verify_lite_quality.py` |
| Full quality scaling | `python scripts/verify_quality_scale.py` |
| Icarus encoder output | `python scripts/verify_rtl_sim.py`, with `--lite` for Lite mode |
| Icarus EXIF fields | `python scripts/verify_exif.py` |

To inspect color conversion waveforms, use the [SystemVerilog testbench](../../../tb/tb_rgb_to_ycbcr.sv)
or the [VHDL testbench](../../../tb/vhdl/tb_rgb_to_ycbcr.vhd). The automated
regression checks color conversion through end-to-end RGB cases.

[Encoder core architecture](../architecture/core.md) · [AXI simulation](axi.md) · [Simulation guide](README.md)
