# TinyMjpeg 仿真与验证

[English](../../en/simulation/README.md) | **简体中文**

| 想验证什么 | 操作指南 | 当前可用范围 |
| --- | --- | --- |
| 一帧 JPEG 是否编码正确 | [编码核心](core.md) | Verilog 和 VHDL 功能仿真、系数比较、Verilog 吞吐量估算 |
| 帧间改尺寸、写寄存器或暂停传输是否影响结果 | [AXI 接口与帧控制](axi.md) | 寄存器、连续帧、整帧输入、JPEG 输出反压和包尾错误恢复 |
| 宽总线能否正确处理包尾和容量限制 | [通用 AXI 顶层](axi.md#通用-axi-顶层) | 16、32、64 位总线，完整包、截断包和复位恢复 |
| 应用能否取回正确的 JPEG，异常后能否继续编码 | [Linux V4L2 M2M 驱动](linux-v4l2-m2m.md) | 主机测试、QEMU 与 RTL 联合仿真、V4L2 接口检查和设备端编码工具 |

已有运行结果见[验证记录](../../../verification/README.md)。下面的命令均在项目根目录执行。

## 环境配置

使用 Python 3.9 或更高版本，安装参考模型和图像检查所需的依赖。

```sh
python -m pip install -r requirements.txt
```

选择一套仿真工具，将对应命令加入 `PATH`。

| 工具 | RTL | 所需命令 |
| --- | --- | --- |
| ModelSim / Questa | Verilog、VHDL | `vlib`、`vlog`、`vsim`，VHDL 另需 `vcom` 和混合语言仿真支持 |
| Icarus Verilog | Verilog | `iverilog`、`vvp` |
| GHDL + cocotb | VHDL | `ghdl` 和 [cocotb 依赖](core.md#使用-cocotb) |

## 编码第一张图

下面两条命令任选一条。`smoke` 使用同一张 64×8 测试图，分别检查 Full 和 Lite
在质量 50、75、95 下的输出。测试图和参考数据由脚本离线生成。

```sh
# ModelSim / Questa
python scripts/run_sim.py --sim modelsim --suite smoke

# Icarus Verilog
python scripts/run_sim.py --sim icarus --suite smoke
```

通过时终端显示 `6/6 passed` 和 `report.json` 的路径。在报告所在目录打开
`full_q95_64x8_normal/frame_0.jpg`，与 `full_q50_64x8_normal/frame_0.jpg` 对照。
[归档样例](../../../verification/reports/modelsim-verilog-all.json)中两张图分别为 861 和 705 字节。

## 选择测试套件

[run_sim.py](../../../scripts/run_sim.py) 默认使用 ModelSim、Verilog 和 `smoke`。
用 `--suite` 选择测试范围，仿真 VHDL 时加 `--language vhdl`。

| 套件 | 覆盖内容 | 用例数 |
| --- | --- | ---: |
| `smoke` | Full 和 Lite 各三档质量，Q75 同时检查 AXI4-Lite | 6 |
| `regression` | 包含 `smoke`，增加 RGB、输入间隙、最小尺寸、双帧、跨 MCU 行、EXIF 和重启标记 | 20 |
| `precision` | Q100 小图和 Q95 跨 MCU 行的系数精度 | 4 |
| `unit` | 打包器内部反压、重启边界 | 2 |
| `stream` | 连续变尺寸、帧中控制、Lite 双缓冲、4096 像素宽图 | 4 |
| `axi` | [720p 输入适配、Full 和 Lite 的 AXI 联合仿真](axi.md#整帧输入与输出反压) | 3 |
| `all` | `regression`、`precision`、`unit`、`stream` 和 `axi` | 33 |
| `720p` | 单独测试 Full 和 Lite 的 1280×720 Q95 图像 | 2 |

需要完整功能回归时，按工具和语言选择一条命令。`720p` 单独运行，见[整帧仿真](core.md#整帧仿真)。

```sh
python scripts/run_sim.py --sim modelsim --language verilog --suite all
python scripts/run_sim.py --sim modelsim --language vhdl --suite all
python scripts/run_sim.py --sim icarus --suite all
```

## 查找输出与日志

每次运行在 `build/<仿真器>/<语言>/<时间戳>/` 下生成独立的结果目录。
`report.json` 记录工具版本、RTL 哈希和各用例的结果。任一用例失败时脚本返回非零值。

| 现象 | 优先查看 |
| --- | --- |
| 找不到工具或 VHDL 无法编译 | 在当前终端检查 `vsim -version`、`vcom` 或 `iverilog -V`，查看用例目录的 `vcom.log`、`compile.log` |
| 超时或没有 JPEG | 从 `report.json` 找到失败用例的 `error`，在 `simulation.log` 中检查复位、使能和输入握手 |
| 图像能打开但比较失败 | 查看 `result.json` 中的逐帧结果和[系数比较方法](core.md#系数比较) |
| 连续帧顺序或长度异常 | 对照 `stream.log` 和 `run/sim_output_f<序号>.jpg`，检查[逐帧配置](axi.md#连续帧与配置切换) |

[系统架构](../architecture/README.md) · [实现进度](../Milestone.md) · [文档目录](../README.md)
