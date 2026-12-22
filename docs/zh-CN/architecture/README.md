# TinyMjpeg 系统架构

[English](../../en/architecture/README.md) | **简体中文**

TinyMjpeg 以视频流为输入，每帧输出一张独立的 JPEG。现有 RTL 包括编码核心、视频输入、
JPEG 字节输出和 AXI4-Lite 控制口。下图给出 Linux 内存到内存编码的接入方案，
其中[通用 AXI 顶层](../../../fpga/README.md)已经通过 RTL 仿真，
[Linux 驱动](../../../linux/README.md)已在 QEMU 中接入 Verilog 编码器，外部 DMA 仍需在目标平台联调。

## 数据流与控制关系

```mermaid
flowchart TB
    app["Linux 应用"] <-->|原图与 JPEG 缓冲区| driver["V4L2 M2M 驱动"]
    driver -.->|DMAengine| rd["读 DMA"]
    driver -.->|AXI4-Lite| regs["寄存器与帧控制"]
    driver -.->|DMAengine| wr["写 DMA"]
    src["内存中的 YUYV"] --> rd
    rd --> adapter["拆分 YUYV 像素、生成行帧标记"]
    adapter --> core["JPEG 编码核心"]
    regs -.->|尺寸、质量、重启间隔| core
    core --> out["JPEG 字节打包、容量限制"]
    regs -.->|目标容量| out
    out --> wr
    wr --> dst["内存中的 JPEG"]
```

读 DMA 和写 DMA 可以同时工作。驱动先准备接收 JPEG，再启动原图读取。
一次任务使用一对缓冲区，读写完成并记录文件长度后，驱动才调度下一帧。

| 组成 | 负责的工作 | 主要接口 |
| --- | --- | --- |
| [编码核心](core.md) | 组织像素块，产生带文件头和结束标记的 JPEG | 视频像素、压缩字节 |
| [AXI 数据通路](axi-stream.md) | 将整帧输入还原成视频行，向下游传递完整 JPEG 包 | AXI4-Stream |
| [控制逻辑](control.md) | 锁存配置，调度图像块，记录编码进度和输出长度 | AXI4-Lite |
| [Linux 驱动](linux-v4l2-m2m.md) | 配对缓冲区，协调 DMA，向应用返回结果 | V4L2 M2M、Videobuf2、DMAengine |

## 外接 DMA 与内置访存

| 方案 | 访存由谁负责 | 适用条件 |
| --- | --- | --- |
| TinyMjpeg AXI | 平台提供读写 DMA，编码器只收发数据流 | 已有 Linux DMA 驱动，写通道支持变长包 |
| TinyMjpeg Subsystem | 子系统管理源地址、目标地址、容量和 AXI 读写响应 | 平台缺少合适的 DMA，或需要独立交付访存与编码功能 |

TinyMjpeg AXI 使用单时钟和 Full 模式。核心每次输出一个 JPEG 字节，顶层将字节打包成
16、32 或 64 位的流数据。驱动按目标缓冲区设置容量，硬件在达到上限时结束输出包。

以后若直接接入 TinyISP，ISP 可以从视频输入端送入像素，省去原图写回和再次读取。
摄像头无法等待时，需要额外考虑帧缓存和丢帧处理。

## 联合验证思路

用同一张 YUYV 原图和相同参数分别做核心仿真与内存编码。比较两份 JPEG 的有效字节，
再核对解码尺寸。连续提交内容不同的两帧，检查每一帧的长度和归属，排除结果串帧。

[仿真与验证](../simulation/README.md) · [实现进度](../Milestone.md) · [文档目录](../README.md)
