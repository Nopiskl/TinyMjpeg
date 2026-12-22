# Linux V4L2 M2M 编码架构

[English](../../en/architecture/linux-v4l2-m2m.md) | **简体中文**

[TinyMjpeg 驱动](../../../linux/drivers/media/platform/tinymjpeg/tinymjpeg.c)通过一个 V4L2 视频节点
提供 YUYV 到 JPEG 的内存编码。每个文件句柄有两条单平面 MMAP 队列，硬件一次处理一帧。
[设备树示例](../../../linux/devicetree/tinymjpeg.dtsi)中，`tx` 读原图，`rx` 写 JPEG。

## 驱动分工

| 组成 | 职责 |
| --- | --- |
| V4L2 视频节点 | 协商原图和压缩格式，通过 [JPEG 质量控件](https://docs.kernel.org/userspace-api/media/v4l/ext-ctrls-jpeg.html)设置 Full 模式的质量 |
| Videobuf2 | 管理两条队列的缓冲区、内存映射和归还状态 |
| V4L2 M2M | 从同一实例选取一对缓冲区，调度共享编码器 |
| TinyMjpeg 驱动 | 配置[帧参数](control.md#逐帧配置)，协调两个 DMA 通道，核对长度和处理异常 |
| DMAengine 和平台 DMA 驱动 | 从原图缓冲区读出像素，把 JPEG 写入目标缓冲区，分别报告传输结果 |

## 缓冲区归属

| 队列 | 格式 | 应用入队时 | 驱动成功归还时 |
| --- | --- | --- | --- |
| OUTPUT | `V4L2_PIX_FMT_YUYV` | 提交紧密排列的原图，行跨度为宽度的两倍 | 读 DMA 已结束，可复用原图缓冲区 |
| CAPTURE | `V4L2_PIX_FMT_JPEG` | 提交容量足够的空缓冲区 | 一张完整 JPEG，`bytesused` 为实际长度 |

每次打开设备都有独立的格式、质量和两条缓冲区队列。驱动在任务中保存源和目标的配对关系，
完成后把原图时间戳传给对应的 JPEG。
应用可以提前排队，入队后的缓冲区在出队前由驱动管理。

OUTPUT 的色彩空间、YCbCr 编码、量化范围与传递函数会同步到 CAPTURE。
编码器保留输入样本值。用于普通 JFIF 显示时，建议在送入前转换为全范围 BT.601 YUYV。
单独修改格式描述不会改变像素值。

## 一次编码的调度

```mermaid
sequenceDiagram
    participant Q as V4L2 M2M
    participant D as TinyMjpeg 驱动
    participant E as 编码器
    participant W as 写 DMA
    participant R as 读 DMA
    Q->>D: 两条队列已启动，分配一对缓冲区
    D->>E: 复位，配置尺寸、质量和目标容量
    D->>W: 准备目标缓冲区并启动接收
    D->>E: 允许接收像素
    D->>R: 开始读取原图
    par 原图传输
        R-->>D: 读取结果
    and JPEG 传输
        W-->>D: 写回结果
    end
    D->>E: 核对 STATUS、FLAGS、BYTES 与 FRAME_SIZE
    D-->>Q: 填写有效长度，归还两块缓冲区并结束任务
```

读写完成通知可能先后到达。两个回调只记录传输结果并唤醒工作线程。
`tmj_work` 负责归还这对缓冲区并结束任务。等待期间每隔约 10 ms 检查硬件错误，
单帧超时为 2 秒。编码器无需独立的完成中断。
`STATUS.frame_done` 只用于观察[编码进度](control.md#完成事件)。

## 长度限制与异常恢复

- **启动前**，按实际 DMA 设备分配缓冲区。将 CAPTURE 的 `sizeimage` 同时写入
  [`CAPACITY`](control.md#通用-axi-顶层寄存器)和接收描述符。接收通道须支持变长包。
- **写回后**，确认两条 DMA 均已完成、输出包尾已握手、没有错误，且
  `0 < BYTES = FRAME_SIZE ≤ CAPACITY`。接收回调报告非零剩余长度时，再核对写入量。
- **容量不足**时，硬件主动发送包尾并置位 `FLAGS[1]`。压缩队列返回错误，`bytesused=0`。
  应用可释放两条队列的缓冲区后增大 CAPTURE 的 `sizeimage`，再重新分配。
- **超时、取消或传输错误**时，停止两个 DMA 通道并等待相关回调退出，清空未完成的帧。
  当前任务只结束一次，未完成的缓冲区按错误归还，下一次编码从新帧开始。
- **输入包尾错误**时，`STATUS[2]` 置位，输入暂停。即使已有部分 JPEG 写回，也要丢弃该帧。
  在两个 DMA 通道停止后执行[数据通路软复位](axi-stream.md#输入适配)。

## 验证思路

[QEMU 联合仿真](../simulation/linux-v4l2-m2m.md#qemu-联合仿真)在内核中运行驱动，
用模拟 DMA 检查回调顺序、缓冲区归还和错误恢复。设备联调时再确认实际写回范围、
缓存同步、持续帧率和延迟。

## 接口参考

[内核 M2M 调度接口](https://docs.kernel.org/driver-api/media/v4l2-mem2mem.html) ·
[V4L2 缓冲区](https://docs.kernel.org/userspace-api/media/v4l/buffer.html) ·
[DMAengine 客户端](https://docs.kernel.org/driver-api/dmaengine/client.html)

[系统架构](README.md) · [AXI 数据通路](axi-stream.md) · [实现进度](../Milestone.md)
