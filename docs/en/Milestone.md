# TinyMjpeg development milestones

**English** | [简体中文](../zh-CN/Milestone.md)

**Status as of 2026-12-22** The Linux driver runs with the Verilog encoder in
QEMU. All 53 V4L2 compliance checks passed, and the 720p output matches the
ModelSim baseline byte for byte. Tests with simulated DMA cover two instances
and error recovery. Physical DMA and on-board performance still need testing.

**First end-to-end goal** A Linux application submits one YUYV frame and
retrieves a self-contained JPEG through the same V4L2 M2M node. The JPEG must
decode independently and match the RTL simulation output byte for byte.

## Progress overview

| Milestone | Status | Completion criteria |
| --- | --- | --- |
| [JPEG encoder core](#jpeg-encoder-core) | Complete | Both RTL implementations pass functional and precision checks and produce identical output with the same settings |
| [JPEG output backpressure](#jpeg-output-backpressure) | Complete | Output resumes after downstream stalls without missing or duplicated JPEG bytes |
| [Whole-frame DMA input](#whole-frame-dma-input) | Complete | A single YUYV packet reconstructs the video frame and each line of pixels correctly |
| [Registers and frame control](#registers-and-frame-control) | Complete | Frame counts, lengths and completion timing remain correct during output stalls |
| [AXI co-simulation](#axi-co-simulation) | Complete | Consecutive frames match the core output when the read and write channels stall independently |
| [AXI wrapper](#axi-wrapper) | RTL simulation passed | Wide buses preserve JPEG data and handle final-beat masks, capacity limits and error recovery correctly |
| [Single-frame encoding on Linux](#single-frame-encoding-on-linux) | QEMU and RTL co-simulation passed | An application retrieves a complete JPEG through V4L2 M2M |
| [Continuous encoding and error recovery](#continuous-encoding-and-error-recovery) | Kernel tests passed, board tests pending | Frames remain correctly paired and encoding can resume after streaming stops or a transfer fails |
| [FPGA platform integration](#fpga-platform-integration) | Platform selection deferred | Meet the target clock constraints and transfer a single frame through both DMA channels on the board |

## JPEG encoder core

[Core architecture](architecture/core.md) · [Functional simulation](simulation/core.md) · [Verification records](../../verification/README.md)

- [x] Both Verilog and VHDL accept YUYV and RGB888 input and produce 4:2:2 JPEGs.
- [x] Support adjustable quality in Full mode, fixed quality in Lite mode, dimension changes between consecutive frames, restart markers and optional EXIF.
- [x] **Acceptance** Both RTL implementations pass full decoding, quantization table and coefficient checks. The maximum absolute coefficient difference in the precision cases is 1 or less.
- [x] **Acceptance** For identical inputs and settings, the JPEGs from both RTL implementations match byte for byte on every frame.

The table records the ModelSim baseline before the AXI changes. See
[AXI co-simulation](#axi-co-simulation) for results with the updated interfaces.

| Scope | Verilog | VHDL | Byte-for-byte JPEG comparison |
| --- | --- | --- | --- |
| Functional regression | [30/30](../../verification/reports/modelsim-verilog-all.json) | [30/30](../../verification/reports/modelsim-vhdl-all.json) | 35 matching pairs |
| 1280×720 at quality 95 | [2/2](../../verification/reports/modelsim-verilog-720p.json) | [2/2](../../verification/reports/modelsim-vhdl-720p.json) | 2 matching pairs |

## AXI interfaces

[Data path](architecture/axi-stream.md) · [Control logic](architecture/control.md) · [AXI simulation](simulation/axi.md)

### JPEG output backpressure

- [x] The internal packer can pause input and has passed the backpressure and restart boundary unit tests.
- [x] Add `TREADY` to the JPEG output of both RTL implementations. Hold `TVALID`, data and `TLAST` stable during stalls.
- [x] Allow the JFIF writer to pause in Full and Lite modes and propagate backpressure to the packer, block scheduler and input buffer.
- [x] **Acceptance** Stall the header, compressed data and final `D9` byte separately, then add random stalls. The output matches the unstalled result byte for byte.

### Whole-frame DMA input

- [x] Support input backpressure at the video port and use `TUSER` and `TLAST` for frame-start and line-end markers.
- [x] Split a YUYV packet from the read DMA channel into lines using the configured dimensions. Generate frame-start and line-end markers from the accepted pixel count.
- [x] **Acceptance** With a 1280×720 source image and stalls at line ends, the video port accepts 921,600 pixels, 1 frame-start marker and 720 line-end markers.
- [x] **Acceptance** An early packet end or a missing end marker on the last pixel stops input. A soft reset allows encoding to resume.

### Registers and frame control

- [x] Implement 8 AXI4-Lite registers for per-frame dimensions, quality, restart interval, frame count and length readback.
- [x] **Acceptance** Simulation covers write addresses and data on separate cycles, byte strobes, response stalls, status clearing and parameter changes between frames.
- [x] Count only JPEG bytes accepted on a handshake and update `FRAME_SIZE` when the receiver accepts the last byte.
- [x] **Acceptance** While the last byte stalls, `FRAME_SIZE` retains the previous length. After the handshake it reports the current frame's actual length. `FRAME_CNT` increments exactly once per frame.

### AXI co-simulation

- [x] Emulate read and write DMA at the AXI4-Stream ports, with independent input gaps and output stalls.
- [x] **Acceptance** Given the same YUYV input and settings, the DMA path and direct video input produce byte-identical JPEGs in both RTL implementations.
- [x] **Acceptance** Send two images with different compressed lengths back to back. Each frame has one final output handshake and its accepted byte count matches `FRAME_SIZE`.

On 2026-12-21, both [Verilog 3/3](../../verification/reports/modelsim-verilog-axi.json)
and [VHDL 3/3](../../verification/reports/modelsim-vhdl-axi.json) passed the
AXI simulation suite. All 6 pairs of JPEGs matched byte for byte across the
two implementations. The 720p case checks markers and handshakes separately.
The consecutive-frame cases cover the full path from input to JPEG.

## AXI wrapper

[Wiring and source files](../../fpga/README.md) · [Registers](architecture/control.md#axi-wrapper-registers) · [Wrapper simulation](simulation/axi.md#axi-wrapper)

- [x] Unpack YUYV into individual pixels and pack JPEG bytes onto a 16-, 32- or 64-bit bus. Generate `TKEEP` from the valid byte count on the last beat.
- [x] Set a capacity limit per frame and record the JPEG length produced by the core separately from the length accepted by the external receiver.
- [x] **Acceptance** Both the Verilog and VHDL cores pass at all three widths. Normal and exact-capacity cases each produce 861 bytes that match the baseline byte for byte.
- [x] **Acceptance** Cover truncation at and within beat boundaries, overflow before input completes, invalid `TKEEP`, early packet termination and recovery after reset.

## Linux V4L2 M2M

[Driver architecture](architecture/linux-v4l2-m2m.md) · [Build and host tests](simulation/linux-v4l2-m2m.md#host-checks)
· [QEMU co-simulation](simulation/linux-v4l2-m2m.md#qemu-co-simulation) · [Verification record](../../verification/reports/linux-qemu.json)

### Single-frame encoding on Linux

- [x] Implement M2M node registration, single-planar MMAP, YUYV input, JPEG output and quality control.
- [x] Submit the JPEG receive descriptor before starting the source read. Set the hardware capacity limit to the receive descriptor length.
- [x] Check the read and write DMA results, error bits, `BYTES` and `FRAME_SIZE`. Set `bytesused` on success.
- [x] Build the module and device tools with Linux 5.15.0-139-generic and check the syntax of the example device tree.
- [x] **Compliance** `v4l2-compliance` passed 53/53 checks including streaming, with 0 warnings. The driver supports MMAP, adding buffers and color parameter negotiation.
- [x] **Simulation acceptance** The guest application submitted a 1280×720 Q95 sample. The 776,979-byte JPEG matched the archived digest. The host output decoded fully and matched the ModelSim output byte for byte.

### Continuous encoding and error recovery

- [x] Queue frames continuously and copy each source timestamp to its corresponding JPEG.
- [x] Terminate and synchronize DMA channels and return affected buffers with an error on stream stop, timeout or DMA failure.
- [x] **Host checks** All 38 completion tests passed, covering notification order, cancellation, hardware errors, capacity and length mismatches.
- [x] **Kernel checks** Neither completion order allowed early dequeue or duplicate buffer returns. Two file handles each queued three frames with correct quality, content, lengths and timestamps.
- [x] **Fault recovery** All 11 fault cases allowed encoding to continue on the same stream. Delayed callbacks during stream stop, close and unbind finished before synchronization completed.
- [ ] **Acceptance** Submit different images consecutively. Check content, length and timestamp for each frame and record the test configuration, sustained frame rate and per-frame latency.
- [ ] **Board acceptance** After a stream stop or transfer failure, verify that the physical DMA channels and external FIFOs have drained and that the first frame after restart decodes independently.

## FPGA platform integration

[External DMA design](architecture/README.md#external-dma-and-integrated-memory-access) · [Full-frame reference data](simulation/linux-v4l2-m2m.md#prepare-reference-data)

- [ ] Select the board, target clock, Linux kernel version and DMA engine. Confirm how the receiver handles variable-length packets and protects the destination buffer capacity.
- [ ] Connect the AXI4-Lite control port and both DMA channels. Complete synthesis, placement and routing, then record resource utilization and timing results.
- [ ] **Acceptance** Meet timing at the target frequency and complete one memory-to-memory encode on the board. The writeback length and JPEG contents must match the RTL reference.

## Future work

Once memory-to-memory encoding works, evaluate a TinyMjpeg Subsystem with
integrated memory access and a direct video connection to TinyISP.

## Revision history

| Date | Changes | Reference |
| --- | --- | --- |
| 2026-09-30 | Introduced the encoder in both RTL languages, the offline reference model and the functional simulation entry point | [Initial version](https://github.com/Nopiskl/TinyMjpeg/commit/13e7466f2754d1523f829c19598d0887ff140090) |
| 2026-12-21 | Added dimension changes between consecutive frames, updated block buffering and control logic, and expanded AXI4-Lite and consecutive-frame regressions | [Encoder update](https://github.com/Nopiskl/TinyMjpeg/commit/d740610e2c497ba26f08e90cc7cd4306cd73f286) |
| 2026-12-21 | Added a fixed-point coefficient reference for consecutive frames to distinguish hardware rounding from floating-point differences | [Checker update](https://github.com/Nopiskl/TinyMjpeg/commit/5c46f9de701ae2e0aca6646c3df32b5223065e8f) |

[Documentation](README.md) · [System architecture](architecture/README.md) · [Simulation and verification](simulation/README.md)
