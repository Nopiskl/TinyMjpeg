# TinyMjpeg simulation and verification

**English** | [简体中文](../../zh-CN/simulation/README.md)

| What do you want to verify? | Guide | Current coverage |
| --- | --- | --- |
| Does a single frame encode correctly? | [Encoder core](core.md) | Verilog and VHDL functional simulation, coefficient comparison and Verilog throughput estimates |
| Do dimension changes between frames, register writes or stalls affect the result? | [AXI interfaces and frame control](axi.md) | Registers, consecutive frames, whole-frame input, JPEG output backpressure and recovery from packet boundary errors |
| Does a wide bus handle the final beat and the capacity limit correctly? | [AXI wrapper](axi.md#axi-wrapper) | 16-, 32- and 64-bit buses, complete and truncated packets, and recovery after reset |
| Can the application retrieve the correct JPEG and continue encoding after errors? | [Linux V4L2 M2M driver](linux-v4l2-m2m.md) | Host tests, QEMU and RTL co-simulation, V4L2 compliance checks and a device-side encoding tool |

See the [verification records](../../../verification/README.md) for previous
results. Run the commands below from the project root.

## Environment setup

Use Python 3.9 or later and install the dependencies for the reference model
and image checks.

```sh
python -m pip install -r requirements.txt
```

Choose a simulator and add its commands to `PATH`.

| Tool | RTL | Required commands |
| --- | --- | --- |
| ModelSim / Questa | Verilog, VHDL | `vlib`, `vlog`, `vsim`. VHDL also requires `vcom` and mixed-language simulation support. |
| Icarus Verilog | Verilog | `iverilog`, `vvp` |
| GHDL + cocotb | VHDL | `ghdl` and the [cocotb dependencies](core.md#use-cocotb) |

## Encode your first image

Run either command below. The `smoke` suite encodes the same 64×8 image in
Full and Lite modes at quality settings 50, 75 and 95. The scripts generate
the test image and reference data offline.

```sh
# ModelSim / Questa
python scripts/run_sim.py --sim modelsim --suite smoke

# Icarus Verilog
python scripts/run_sim.py --sim icarus --suite smoke
```

On success, the terminal shows `6/6 passed` and the path to `report.json`.
In the report directory, open `full_q95_64x8_normal/frame_0.jpg` and compare
it with `full_q50_64x8_normal/frame_0.jpg`. In the
[archived run](../../../verification/reports/modelsim-verilog-all.json),
the files are 861 and 705 bytes respectively.

## Choose a test suite

[run_sim.py](../../../scripts/run_sim.py) defaults to ModelSim, Verilog and
`smoke`. Select the suite with `--suite` and add `--language vhdl` for VHDL.

| Suite | Coverage | Cases |
| --- | --- | ---: |
| `smoke` | Three quality settings each for Full and Lite, with AXI4-Lite checks at Q75 | 6 |
| `regression` | All `smoke` cases plus RGB, input gaps, minimum dimensions, two frames, multiple MCU rows, EXIF and restart markers | 20 |
| `precision` | Coefficient accuracy for small Q100 images and Q95 images spanning multiple MCU rows | 4 |
| `unit` | Internal packer backpressure and restart boundaries | 2 |
| `stream` | Dimension changes between frames, mid-frame control, Lite double buffering and a 4096-pixel-wide image | 4 |
| `axi` | [720p input adaptation and AXI co-simulation in Full and Lite modes](axi.md#whole-frame-input-and-output-backpressure) | 3 |
| `all` | `regression`, `precision`, `unit`, `stream` and `axi` | 33 |
| `720p` | Separate Full and Lite tests on a 1280×720 Q95 image | 2 |

For the complete functional regression, choose the command for your simulator
and language. Run `720p` separately as described in [Full-frame simulation](core.md#full-frame-simulation).

```sh
python scripts/run_sim.py --sim modelsim --language verilog --suite all
python scripts/run_sim.py --sim modelsim --language vhdl --suite all
python scripts/run_sim.py --sim icarus --suite all
```

## Find outputs and logs

Each run creates a separate directory under `build/<simulator>/<language>/<timestamp>/`.
The `report.json` file records tool versions, RTL hashes and the result of
each case. The script exits with a nonzero status if any case fails.

| Symptom | Where to look first |
| --- | --- |
| A tool is missing or VHDL compilation fails | Check `vsim -version`, `vcom` or `iverilog -V` in the current shell. Read `vcom.log` and `compile.log` in the case directory. |
| The simulation times out or produces no JPEG | Find the failed case's `error` in `report.json`. Check reset, enable and input handshakes in `simulation.log`. |
| The image opens but the comparison fails | Review the per-frame results in `result.json` and the [coefficient comparison method](core.md#coefficient-comparison). |
| Consecutive frames have unexpected order or lengths | Compare `stream.log` with `run/sim_output_f<index>.jpg` and check the [per-frame settings](axi.md#consecutive-frames-and-configuration-changes). |

[System architecture](../architecture/README.md) · [Milestones](../Milestone.md) · [Documentation](../README.md)
