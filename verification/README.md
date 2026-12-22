# 编码器验证记录

2026-12-21 在 Windows 上使用 ModelSim SE-64 2020.4 执行。仿真命令见
[仿真与验证](../docs/zh-CN/simulation/README.md)，各组结果和工具版本见 [summary.json](summary.json)。

| 套件 | Verilog | VHDL | 两套实现的 JPEG 比对 |
| --- | --- | --- | --- |
| AXI 专项 | [3/3](reports/modelsim-verilog-axi.json) | [3/3](reports/modelsim-vhdl-axi.json) | 6 对逐字节一致 |
| 改造前的功能回归 | [30/30](reports/modelsim-verilog-all.json) | [30/30](reports/modelsim-vhdl-all.json) | 35 对逐字节一致 |
| 改造前的 720p 编码 | [2/2](reports/modelsim-verilog-720p.json) | [2/2](reports/modelsim-vhdl-720p.json) | 2 对逐字节一致 |
| 改造前的单独精度测试 | [4/4](reports/modelsim-verilog-precision.json) | [4/4](reports/modelsim-vhdl-precision.json) | 4 对逐字节一致，已计入功能回归 |

## 通用 AXI 顶层与 Linux 驱动

2026-12-21 使用 [ModelSim 顶层测试](../docs/zh-CN/simulation/axi.md#通用-axi-顶层)，
Verilog 和 VHDL 核心各通过 16、32、64 位三种配置。64×8、Q95 的正常输出与恰好装满时
均为 861 字节，和 `full_q95_64x8_normal` 的 SHA-256 一致。856、857 字节截断结果
分别等于完整输出的相应前缀。VHDL 在 0 ps 有两条 `NUMERIC_STD` 初值告警。
另用 Icarus Verilog 10.3 运行 64 位测试，正常输出和刚好装满的结果均与上述基准一致。

### Linux 驱动与 RTL 联合仿真

2026-12-22 运行 [QEMU 联合仿真](../docs/zh-CN/simulation/linux-v4l2-m2m.md#qemu-联合仿真)。
虚拟机使用 Linux 5.15.0-139-generic 和 QEMU 4.2.1，主机使用 Icarus Verilog 10.3
和 Verilator 4.028。[运行报告](reports/linux-qemu.json)保存接口检查、故障用例和 33 次
RTL 数据交换的记录。部分故障用例故意在送入 RTL 前终止传输。

| 检查 | 结果 |
| --- | --- |
| [完成判定](../linux/tests/test-job.c) | 主机测试 38/38 |
| v4l-utils 1.18.0，`v4l2-compliance -s 2` | 53/53，0 条警告。统计包含正确返回“不支持”的可选接口，实际流式传输采用 MMAP |
| 两个句柄同时排队 | 每个句柄 3 对缓冲区，Q95 与 Q50 的内容、长度、时间戳和序号正确 |
| 故障恢复 | 11 种异常均在同一条流上恢复。停流、关闭、解绑分别处理一次延迟回调 |
| 1280×720，质量 95 | 应用保存 776,979 字节，SHA-256 与[归档基准](reports/modelsim-verilog-720p.json)一致。主机文件与 ModelSim 输出逐字节一致，Pillow 完整解码为 4:2:2 |

虚拟机内运行正式驱动，DMA 通道与寄存器由测试模块模拟。Verilator 编译日志有位宽告警，
真实 DMA 时序、缓存一致性和板上性能待测。

## AXI 专项

[整帧输入与输出反压](../docs/zh-CN/simulation/axi.md#整帧输入与输出反压)覆盖 720p 标记、连续变尺寸、
错误包尾、复位恢复和末字节握手。适配器接收 921,600 个像素，产生 1 个帧首和 720 个行尾。
两套 RTL 的整帧输入结果均与逐行输入、输出全程就绪时一致。

| 模式 | 128×24 | 64×8 | 256×16 |
| --- | ---: | ---: | ---: |
| Full，首帧 Q95，后续 Q50，含 EXIF | 3,026 字节 | 829 字节 | 1,745 字节 |
| Lite，固定 Q95 | 2,950 字节 | 1,050 字节 | 4,143 字节 |

附加的 RGB888 输出反压测试使用原 `stream_dimensions` 的三帧输入，
两种语言的 JPEG 均与该用例归档的 SHA-256 一致。新版 `all` 增加了 3 个 AXI 用例，
本次仅执行专项测试。实际 DMA、DDR 和板上时序尚未验证。

## 编码核心基线

功能回归覆盖 20 个常规和边界用例、4 个精度用例、2 个打包器单元测试和
4 个流式用例。流式用例共输出 9 帧，包含帧中改质量、暂停输入、重启标记、
RGB、EXIF、提前设置下一帧尺寸、Lite 双缓冲和 4096×8 宽图。
Q75 常规用例额外检查 AXI4-Lite 的 AW/W 两种先后顺序、字节写使能、零写使能和响应保持。

## 精度和时序

高画质用例保持逐系数绝对误差上限 1。对同一份 RTL 输出，切换参考模型的输入得到下表。
两种语言和 Full、Lite 两个模式的结果相同。

| 配置 | 取整前浮点分量的最大 DC / AC 差 | 送入 RTL 的 8 位分量的最大 DC / AC 差 |
| --- | --- | --- |
| Q100，64×8 | 1 / 3 | 1 / 1 |
| Q95，64×16 | 1 / 2 | 1 / 1 |

参考编码器使用解包后的 YUYV 样本。该实验隔离了输入取整造成的差异。
单帧 1280×720 Q95 离线测试图在两种模式下均输出 776,979 字节。
从测试平台开始喂入像素到最后一个 JPEG 字节，Full 用时 1,854,324 个周期，
Lite 用时 1,854,322 个周期。仿真中下游始终接收，数据不包含 DMA 和 DDR 等待。

VHDL 仿真在 0 ps 和首个复位时钟沿出现 NUMERIC_STD 未初始化值警告。
检查过的仿真日志未发现进入正常工作后重复出现该警告。
本地功能测试未覆盖综合、布局布线、时序收敛或上板运行。

## 其他检查

- 将 rtl、tb、model 和 scripts 复制到带空格的路径，从外部工作目录启动仿真，
  [Verilog 冒烟测试 6/6 通过](reports/portability-smoke.json)。
- 人为损坏 DHT 表编号后，完整 JPEG 解码检查按预期拒绝该文件。
- [Huffman ROM](reports/verify_huffman_rom.txt)、[Lite 质量表](reports/verify_lite_quality.txt)
  和[质量缩放一致性](reports/verify_quality_scale.txt)检查通过。

报告中的 source_report 和 artifact_root 记录运行时的相对路径。详细日志、工作库和图像
生成在 build/ 下。远程 Icarus 和 GHDL 的执行结果见
[GitHub Actions](https://github.com/Nopiskl/TinyMjpeg/actions/workflows/ci.yml)。
