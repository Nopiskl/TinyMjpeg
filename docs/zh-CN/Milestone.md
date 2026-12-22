# TinyMjpeg 开发里程碑

[English](../en/Milestone.md) | **简体中文**

**当前进度（2026-12-22）**　Linux 驱动已在 QEMU 中接入 Verilog 编码器。
V4L2 接口检查 53/53 通过，720p 输出与 ModelSim 基准逐字节一致。
双实例与异常恢复已用模拟 DMA 验证，真实 DMA 和板上性能待测。

**首个端到端目标**　Linux 应用通过同一个 V4L2 M2M 节点提交一帧 YUYV，
取回一张可独立解码、与 RTL 仿真结果逐字节一致的 JPEG。

## 进度总览

| 里程碑 | 状态 | 完成条件 |
| --- | --- | --- |
| [JPEG 编码核心](#jpeg-编码核心) | 已完成 | 两套 RTL 通过功能与精度检查，同配置输出一致 |
| [JPEG 输出反压](#jpeg-输出反压) | 已完成 | 下游暂停后恢复，JPEG 无丢失、无重复 |
| [DMA 整帧输入](#dma-整帧输入) | 已完成 | 一包 YUYV 正确还原为视频帧和各行像素 |
| [寄存器与帧控制](#寄存器与帧控制) | 已完成 | 输出停顿时帧计数、帧长和完成时序正确 |
| [AXI 联合仿真](#axi-联合仿真) | 已完成 | 读写两端独立停顿时，连续帧仍与核心输出一致 |
| [通用 AXI 顶层](#通用-axi-顶层) | 已通过 RTL 仿真 | 宽总线下 JPEG 内容、末拍掩码、容量保护和错误恢复正确 |
| [Linux 单帧编码](#linux-单帧编码) | QEMU 与 RTL 联合仿真通过 | 应用通过 V4L2 M2M 取回完整 JPEG |
| [连续编码与异常恢复](#连续编码与异常恢复) | 内核验证通过，待板测 | 多帧正确配对，停流或传输失败后可重新编码 |
| [FPGA 平台集成](#fpga-平台集成) | 暂缓选型 | 满足目标时钟约束，板上 DMA 完成单帧读写 |

## JPEG 编码核心

[核心架构](architecture/core.md) · [功能仿真](simulation/core.md) · [验证记录](../../verification/README.md)

- [x] Verilog 和 VHDL 均支持 YUYV、RGB888 输入，输出 4:2:2 JPEG。
- [x] 支持 Full 动态质量、Lite 固定质量、连续变尺寸、重启标记和可选 EXIF。
- [x] **验收**　两套 RTL 均通过完整解码、量化表与系数检查，精度用例的最大系数绝对差不超过 1。
- [x] **验收**　对同一组输入和配置，逐帧比较两套 RTL 生成的 JPEG，所有字节一致。

下表记录 AXI 改造前的 ModelSim 验证基线。新版接口的专项结果见 [AXI 联合仿真](#axi-联合仿真)。

| 范围 | Verilog | VHDL | JPEG 逐字节比较 |
| --- | --- | --- | --- |
| 功能回归 | [30/30](../../verification/reports/modelsim-verilog-all.json) | [30/30](../../verification/reports/modelsim-vhdl-all.json) | 35 对一致 |
| 1280×720，质量 95 | [2/2](../../verification/reports/modelsim-verilog-720p.json) | [2/2](../../verification/reports/modelsim-vhdl-720p.json) | 2 对一致 |

## AXI 接口

[数据通路](architecture/axi-stream.md) · [控制逻辑](architecture/control.md) · [AXI 仿真](simulation/axi.md)

### JPEG 输出反压

- [x] 内部打包器支持暂停接收，已通过反压和重启边界单元测试。
- [x] 为两套 RTL 的 JPEG 输出增加 `TREADY`，等待期间保持 `TVALID`、数据和 `TLAST` 稳定。
- [x] 让 Full 和 Lite 的 JFIF 封装都能暂停，将反压传回打包器、块调度和输入缓存。
- [x] **验收**　在文件头、压缩数据和末字节 `D9` 分别停顿，再加入随机停顿，输出与无停顿时逐字节一致。

### DMA 整帧输入

- [x] 视频入口支持输入反压，通过 `TUSER` 和 `TLAST` 接收帧首与行尾标记。
- [x] 将读 DMA 传来的一包 YUYV 按配置宽高分行，按实际接收的像素数生成帧首与行尾标记。
- [x] **验收**　传入一帧 1280×720 原图并在行尾暂停，视频口接收 921,600 个像素、1 个帧首和 720 个行尾。
- [x] **验收**　包尾提前或末像素缺少包尾时停止接收，软复位后可重新编码。

### 寄存器与帧控制

- [x] 实现 8 个 AXI4-Lite 寄存器，支持逐帧配置尺寸、质量、重启间隔及读取帧计数和长度。
- [x] **验收**　地址与数据分拍写入、字节写使能、响应等待、状态清除和帧间参数切换均通过仿真。
- [x] 只统计握手成功的 JPEG 字节，在末字节被接收时更新 `FRAME_SIZE`。
- [x] **验收**　延迟接收末字节时，`FRAME_SIZE` 保留上一帧长度。恢复后读回本帧实际长度，`FRAME_CNT` 每帧只增加一次。

### AXI 联合仿真

- [x] 在 AXI4-Stream 端口模拟读写 DMA，独立控制输入间隙与输出停顿。
- [x] **验收**　使用相同的 YUYV 和配置，比较 DMA 路径与直接送入视频口的编码结果，两套 RTL 均逐字节一致。
- [x] **验收**　连续传输两张压缩长度不同的图，每帧仅有一次输出包尾握手，接收字节数分别与 `FRAME_SIZE` 一致。

2026-12-21 的 AXI 专项仿真中，[Verilog 3/3](../../verification/reports/modelsim-verilog-axi.json)
和 [VHDL 3/3](../../verification/reports/modelsim-vhdl-axi.json) 均通过。两种实现的 6 对 JPEG 逐字节一致。
720p 用例单独检查标记和握手，连续帧用例验证从输入到 JPEG 的完整数据通路。

## 通用 AXI 顶层

[接线与源文件](../../fpga/README.md) · [寄存器](architecture/control.md#通用-axi-顶层寄存器) · [专项仿真](simulation/axi.md#通用-axi-顶层)

- [x] 将 YUYV 拆成逐像素输入，将 JPEG 打包到 16、32 或 64 位总线，末拍按有效字节生成 `TKEEP`。
- [x] 设置每帧容量上限，分别记录核心产生的 JPEG 长度和外部实际接收的长度。
- [x] **验收**　Verilog 与 VHDL 核心各通过三种位宽。正常和刚好装满时输出均为 861 字节，与基准逐字节一致。
- [x] **验收**　覆盖整拍与非整拍截断、输入未结束时溢出、非法 `TKEEP`、包尾提前和复位恢复。

## Linux V4L2 M2M

[驱动架构](architecture/linux-v4l2-m2m.md) · [编译与主机测试](simulation/linux-v4l2-m2m.md#主机检查)
· [QEMU 联合仿真](simulation/linux-v4l2-m2m.md#qemu-联合仿真) · [验证记录](../../verification/reports/linux-qemu.json)

### Linux 单帧编码

- [x] 实现 M2M 节点注册、单平面 MMAP、YUYV 输入、JPEG 输出和质量设置。
- [x] 先提交 JPEG 接收描述符，再启动原图读取。硬件容量限制与接收描述符长度一致。
- [x] 检查读写 DMA 结果、错误位、`BYTES` 和 `FRAME_SIZE`，成功后填入 `bytesused`。
- [x] 用 Linux 5.15.0-139-generic 构建模块和设备端工具，检查示例设备树语法。
- [x] **接口检查**　`v4l2-compliance` 含流式测试 53/53 通过，0 条警告。支持 MMAP、追加缓冲区和色彩参数协商。
- [x] **仿真验收**　虚拟机内的应用提交 1280×720、Q95 样本，JPEG 为 776,979 字节，摘要与归档一致。主机输出完整解码且与 ModelSim 输出逐字节一致。

### 连续编码与异常恢复

- [x] 支持连续排队，将每帧原图的时间戳传给对应的 JPEG。
- [x] 实现停流、超时及 DMA 失败时的通道终止、同步和错误帧归还。
- [x] **主机检查**　38 项完成判定测试通过，覆盖通知顺序、取消、硬件错误、容量和长度不一致。
- [x] **内核检查**　先完成读或先完成写均无提前出队或重复归还。两个文件句柄分别排入三帧，质量、内容、长度与时间戳正确。
- [x] **故障恢复**　11 个故障用例均可在原流上继续编码。停流、关闭和解绑时的延迟回调均在同步结束前处理完毕。
- [ ] **验收**　连续提交不同图像，逐帧核对内容、长度与时间戳，记录测试配置、持续帧率和单帧延迟。
- [ ] **板上验收**　停流或传输失败后，确认实际 DMA 和外部 FIFO 已清空，重新启动后的首帧可独立解码。

## FPGA 平台集成

[外接 DMA 方案](architecture/README.md#外接-dma-与内置访存) · [整帧对照数据](simulation/linux-v4l2-m2m.md#准备对照数据)

- [ ] 确定板卡、目标时钟、Linux 内核版本和 DMA 型号，确认变长包接收方式与目标缓冲区容量保护。
- [ ] 连接 AXI4-Lite 控制口和双向 DMA，完成综合与布局布线，记录资源占用和时序结果。
- [ ] **验收**　目标频率下时序收敛，板上完成一次内存到内存编码，写回长度和 JPEG 内容与 RTL 对照结果一致。

## 后续方向

内存编码跑通后，再评估带内置访存的 TinyMjpeg Subsystem 和 TinyISP 视频直连。

## 版本记录

| 日期 | 进展 | 依据 |
| --- | --- | --- |
| 2026-09-30 | 建立双语言编码器、离线参考模型和功能仿真入口 | [初始版本](https://github.com/Nopiskl/TinyMjpeg/commit/13e7466f2754d1523f829c19598d0887ff140090) |
| 2026-12-21 | 支持连续帧切换尺寸，更新块缓冲和控制逻辑，补充 AXI4-Lite 与连续帧回归 | [编码器更新](https://github.com/Nopiskl/TinyMjpeg/commit/d740610e2c497ba26f08e90cc7cd4306cd73f286) |
| 2026-12-21 | 为连续帧增加定点系数对照，区分硬件舍入与浮点误差 | [校验模型更新](https://github.com/Nopiskl/TinyMjpeg/commit/5c46f9de701ae2e0aca6646c3df32b5223065e8f) |

[文档目录](README.md) · [系统架构](architecture/README.md) · [仿真与验证](simulation/README.md)
