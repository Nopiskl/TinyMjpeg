# 编码器验证记录

2026-12-21 在 Windows 上使用 ModelSim SE-64 2020.4 执行。仿真命令见
[功能仿真](../docs/SIMULATION.md)，各组结果和工具版本见 [summary.json](summary.json)。

| 套件 | Verilog | VHDL | 两套实现的 JPEG 比对 |
| --- | --- | --- | --- |
| 功能回归 | [30/30](reports/modelsim-verilog-all.json) | [30/30](reports/modelsim-vhdl-all.json) | 35 对逐字节一致 |
| 720p | [2/2](reports/modelsim-verilog-720p.json) | [2/2](reports/modelsim-vhdl-720p.json) | 2 对逐字节一致 |
| 单独复跑精度测试 | [4/4](reports/modelsim-verilog-precision.json) | [4/4](reports/modelsim-vhdl-precision.json) | 4 对逐字节一致，已计入功能回归 |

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
