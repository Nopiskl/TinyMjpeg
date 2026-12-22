# TinyMjpeg 开发文档

[English](../en/README.md) | **简体中文**

TinyMjpeg 提供 Verilog 和 VHDL 两套 JPEG 编码器。输入可选逐行视频流或整帧 YUYV 包，
JPEG 输出支持反压。内存编码使用[通用 AXI 顶层](../../fpga/README.md)和
[Linux V4L2 M2M 驱动](../../linux/README.md)，具体的 DMA 和板卡由平台提供。

[实现进度](Milestone.md) · [系统架构](architecture/README.md) · [仿真与验证](simulation/README.md) · [验证记录](../../verification/README.md)

## 按模块查阅

| 模块 | 设计架构 | 仿真与验证 |
| --- | --- | --- |
| JPEG 编码核心 | [行缓存、块调度与压缩流水线](architecture/core.md) | [图像、系数和吞吐量](simulation/core.md) |
| 通用 AXI 顶层 | [流接口](architecture/axi-stream.md#通用-axi-顶层)与[寄存器](architecture/control.md#通用-axi-顶层寄存器) | [位宽、末拍和容量保护](simulation/axi.md#通用-axi-顶层) |
| AXI 数据通路 | [视频行边界、JPEG 包尾和反压](architecture/axi-stream.md) | [整帧输入与输出反压](simulation/axi.md#整帧输入与输出反压) |
| AXI4-Lite 控制 | [寄存器与帧状态机](architecture/control.md) | [寄存器读写](simulation/axi.md#寄存器读写) |
| Linux V4L2 M2M | [缓冲区归属与 DMA 调度](architecture/linux-v4l2-m2m.md) | [主机检查、QEMU 联合仿真与设备联调](simulation/linux-v4l2-m2m.md) |

首次运行可从[编码第一张图](simulation/README.md#编码第一张图)开始。
