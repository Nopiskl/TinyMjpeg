# AXI 数据通路

[English](../../en/architecture/axi-stream.md) | **简体中文**

编码器共用一组 `s_axis_vid_*` 输入端口。综合时通过 `DMA_INPUT` 选择包尾含义，
两个方向都在 `TVALID && TREADY` 时传输。寄存器访问和逐帧配置见[控制逻辑](control.md)。

## 通用 AXI 顶层

[`tinymjpeg_axi`](../../../fpga/rtl/tinymjpeg_axi.sv)连接平台提供的两条 DMA 通道。
`DATA_WIDTH` 同时设置两侧位宽，可选 16、32 或 64，默认 64。两侧都是低字节先传。

| 端口 | 每次握手 | 包尾 |
| --- | --- | --- |
| `s_axis_*` | 从低位向高位拆出 1、2 或 4 个 YUYV 像素，`TKEEP` 必须全为 1 | 最后一拍置 `TLAST`，拆分后只有最后一个像素携带包尾 |
| `m_axis_*` | 从低位开始填入 JPEG 字节，`TKEEP` 指示有效字节 | 收到 `D9` 结束标记或达到容量上限时置 `TLAST` |

例如 64 位输出的 861 字节 JPEG 占 108 拍，最后一拍有 5 个有效字节，`TKEEP=0x1F`。
等待接收期间，数据、`TKEEP` 和 `TLAST` 保持不变。超过容量时硬件会截断本帧，
软件按[顶层状态](control.md#通用-axi-顶层寄存器)丢弃结果并复位。

## 核心端口与数据边界

| 接口 | 数据格式 | 边界标记 |
| --- | --- | --- |
| 视频输入，`DMA_INPUT=0` | 16 位 YUYV 或 24 位 RGB888 | `TUSER` 标帧首，`TLAST` 标行尾 |
| 整帧输入，`DMA_INPUT=1` | 16 位 YUYV，要求 `RGB_INPUT=0` | `TUSER` 接低，`TLAST` 仅在整帧最后一个像素置位 |
| `m_axis_jpg_*` | 8 位 JPEG，每拍一个字节 | `TLAST` 与结束标记 `FF D9` 的 `D9` 同拍 |

## 输入适配

读 DMA 每帧读取 `宽 × 高 × 2` 个字节。[输入适配器](../../../rtl/verilog/axis_frame_adapter.v)
在首像素握手时锁存宽高，按实际接收的像素数生成内部帧首与行尾标记。
行列计数在暂停时保持不变。提前写下一帧尺寸不会改变当前帧的行长。

[输入缓存](../../../rtl/verilog/input_buffer.v)按偶数位置 `{Cb,Y}`、奇数位置 `{Cr,Y}` 收数，
对应内存里的 [Y0、Cb、Y1、Cr](https://docs.kernel.org/userspace-api/media/v4l/pixfmt-packed-yuv.html)。
现有 RGB888 入口接收 `{R,G,B}`，各占 8 位，首次 M2M 接入只使用 YUYV。

如果 `TLAST` 提前出现，或最后一个像素缺少 `TLAST`，适配器接收并丢弃该拍，
阻止后续输入，置位 `STATUS[2]`。已发出的 JPEG 数据可能只有半帧。
软件应停止并同步两条 DMA 通道，丢弃未完成的输出，向 `CTRL` 写 `2` 再写 `0`，
清空流水线后从一帧的首像素重新开始。源端中途停止且不再送数时，由软件超时处理。

## 输出反压

将 `m_axis_jpg_tready` 接到下游的就绪信号。接收端始终可用时将该输入接高。
输出寄存器为空时可以装入一个字节，已有字节尚未被接收时保持数据、有效信号和包尾不变。

```mermaid
flowchart RL
    dma["写 DMA"] -->|接收就绪| writer["JFIF 封装"]
    writer -->|scan_ready| packer["比特流打包"]
    packer -->|bp_ready| huff["Huffman 编码"]
    huff -->|块缓冲余量| ctrl["块调度"]
    ctrl -->|允许新块启动| buf["行缓存"]
```

- [JFIF 封装](../../../rtl/verilog/jfif_writer.v)在输出等待时暂停文件头索引和扫描数据读取。
  Full 模式同步拉低 `qt_rd_en`，保留已预读的量化表项。
- [打包器](../../../rtl/verilog/bitstream_packer.v)已支持内部反压。它送出的扫描结束标记由封装模块消费，
  对外的包尾由封装模块写出 JPEG 结束标记时产生。
- [块调度](core.md#块调度与缓存)允许已启动的块完成。缓冲位置用尽后暂停启动新块，
  行缓存写满后再暂停输入。

只有 `TVALID` 与 `TREADY` 同时有效才累计输出字节。
若外接位宽转换器，首字节放在最低字节通道，
末拍用 `TKEEP` 标明有效字节，下一帧从新拍开始。

## 验证思路

在视频行尾和 JPEG 末字节插入停顿，用同一帧原图对比整帧输入和逐行输入的编码结果，
核对有效字节和帧长。具体操作见[整帧输入与输出反压](../simulation/axi.md#整帧输入与输出反压)。

[AXI 仿真](../simulation/axi.md) · [系统架构](README.md) · [编码完成与写回](control.md#完成事件)
