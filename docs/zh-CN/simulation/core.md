# JPEG 编码核心仿真

[English](../../en/simulation/core.md) | **简体中文**

从同一份像素数据生成两份 JPEG。RTL 输出用于检查文件结构和解码结果，Python 参考输出用于
比对量化表和系数。首次运行可从[一张 64×8 小图](README.md#编码第一张图)开始。

## 测试平台

```mermaid
flowchart LR
    src["测试图"] --> pixels["YUYV / RGB888"]
    pixels --> tb["测试平台"] --> rtl["编码核心"] --> jpg["RTL 输出"]
    pixels --> model["Python 参考模型"] --> ref["参考 JPEG"]
    jpg --> check["完整解码、量化表与系数比较"]
    ref --> check
```

| 入口 | 输入与输出 |
| --- | --- |
| [测试向量生成](../../../scripts/generate_test_vectors.py) | 在 `build/vectors/` 生成 720p 渐变图、裁剪样本、灰阶和棋盘格激励，以及 DCT、量化中间数据和参考 JPEG |
| [小图测试平台](../../../tb/tb_iverilog.sv) | 驱动视频和寄存器接口，按帧保存 `frame_0.jpg`、`frame_1.jpg` 等文件 |
| [整帧测试平台](../../../tb/tb_mjpegzero_enc.sv) | 输入 1280×720 YUYV，输出 `sim_output.jpg` |
| [结果检查](../../../scripts/run_sim.py) | 对照[参考编码器](../../../model/jpeg_encoder.py)，将逐帧结果写入用例目录的 `result.json` |

常规仿真会重新生成测试向量。只查看输入像素或中间数据时，执行 `python scripts/generate_test_vectors.py` 即可。

## 功能回归

```sh
python scripts/run_sim.py --sim modelsim --suite regression
```

| 用例 | 通过条件 |
| --- | --- |
| 常规帧、RGB、输入间隙、16×8 最小图、64×16 跨行图 | SOI 和 EOI 完整，Pillow 可完整解码，尺寸、4:2:2 采样、量化表和系数符合预期 |
| 连续两帧 | 两个文件均能独立解码，逐帧比较通过 |
| EXIF | APP1 中的 TIFF 结构、分辨率和单位符合配置 |
| 重启标记 | 包含 DRI 和 RST，解码后的像素与同模式、同质量且关闭重启的 RTL 输出一致 |

在 `result.json` 中，`pillow_full_decode` 表示完整解码成功，`quantization_tables_match` 表示量化表一致。
需要逐帧更改尺寸或质量时，使用[连续帧测试](axi.md#连续帧与配置切换)。

## 系数比较

```sh
python scripts/run_sim.py --sim modelsim --suite precision
python scripts/run_sim.py --sim modelsim --language vhdl --suite precision
```

`precision` 分别测试 Full 和 Lite 的 Q100 64×8 图与 Q95 64×16 图。
`max_dc_difference` 和 `max_ac_difference` 是量化后 DC、AC 系数相对浮点参考值的最大绝对差，两项都应 ≤ 1。

若误差超限，先确认参考模型使用的分量和 RTL 输入一致。

- YUYV 从实际送入 RTL 的 16 位字拆出 8 位 Y、Cb、Cr。直接从原图计算浮点分量会额外引入输入取整差异。
- RGB888 按[颜色转换模型](../../../model/yuyv_convert.py)复现硬件舍入，偶数像素取 Cb，奇数像素取 Cr。

[连续帧脚本](../../../scripts/verify_stream.py)还按定点 DCT 和倒数量化规则逐系数比较，要求 `fixed_mismatches=0`。
个别 RGB Q100 变尺寸样本的浮点差值可达 2。单独分析这类样本时，`--coeff-check fixed`
仍要求定点结果完全一致，并打印 `float_max_diff`。默认回归和 `precision` 的浮点误差上限保持为 1。

## 整帧仿真

```sh
python scripts/run_sim.py --sim modelsim --suite 720p
```

在报告目录中打开 `full_q95_1280x720_normal/` 或 `lite_q95_1280x720_normal/`。
`test_vectors/yuyv_720p.hex` 是该次运行的输入，`reference.jpg` 来自 Python，
`sim_output.jpg` 来自 RTL。后续 [Linux 单帧联调](linux-v4l2-m2m.md#准备对照数据)使用同一用例的输入和 RTL 输出。

## 吞吐量测量

```sh
python scripts/measure_throughput.py --sim modelsim --quality 75 95 100 --rows 0 360
python scripts/measure_throughput.py --sim icarus --quality 100 --rows 0 --min-fps 75
```

[测量脚本](../../../scripts/measure_throughput.py)用 Verilog 编码从指定行起的 1280×8 条带。
`cyc/blk` 统计从发出首块到最后一个块结束码（EOB）之间的平均每块周期数。
`720p fps` 按 150 MHz 和每帧 28,800 块推算，未计入帧首填充、帧尾排空和下游等待。

当 `ring full` 较高时检查 Huffman 块缓冲，当 `pk stall` 较高时检查打包器。
条带 JPEG 保存在 `build/perf/`，第二条命令在估算帧率低于 75 时返回失败。

## 使用 cocotb

```sh
python -m pip install -r requirements-cocotb.txt
python tb/cocotb/test_runner.py vhdl full 95 2
python tb/cocotb/test_runner.py vhdl lite 75 2
python tb/cocotb/test_runner.py verilog full 95 2
```

[测试入口](../../../tb/cocotb/test_runner.py)依次接收语言、模式、质量和帧数。VHDL 使用 GHDL，
Verilog 使用 Icarus。可选质量为 50、75、95、100。逐帧系数比较结果保存在 `build/cocotb/`。
完整 JPEG 解码检查可用 `run_sim.py`。

## 专项检查

| 检查内容 | 操作 |
| --- | --- |
| Huffman ROM | `python scripts/verify_huffman_rom.py` |
| Lite 固定质量表 | `python scripts/verify_lite_quality.py` |
| Full 质量缩放 | `python scripts/verify_quality_scale.py` |
| Icarus 编码输出 | `python scripts/verify_rtl_sim.py`，Lite 模式加 `--lite` |
| Icarus EXIF 字段 | `python scripts/verify_exif.py` |

观察颜色转换波形可用 [SystemVerilog 测试平台](../../../tb/tb_rgb_to_ycbcr.sv)或
[VHDL 测试平台](../../../tb/vhdl/tb_rgb_to_ycbcr.vhd)。自动回归通过 RGB 端到端用例验证颜色转换。

[编码核心架构](../architecture/core.md) · [AXI 仿真](axi.md) · [仿真目录](README.md)
