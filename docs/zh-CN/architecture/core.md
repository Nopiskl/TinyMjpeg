# JPEG 编码核心

[English](../../en/architecture/core.md) | **简体中文**

[Verilog 顶层](../../../rtl/verilog/mjpegzero_enc_top.v)和
[VHDL 顶层](../../../rtl/vhdl/mjpegzero_enc_top.vhd)共用模块名 `mjpegzero_enc_top`。
两套实现使用相同的数据通路，综合或仿真时选用其中一套。
源文件顺序见 [Verilog 清单](../../../rtl/files_verilog.f)和 [VHDL 清单](../../../rtl/files_vhdl.f)。

## 数据通路

```mermaid
flowchart LR
    rgb["RGB888"] --> cvt["颜色转换"]
    cvt --> buf["行缓存"]
    yuv["YUYV"] --> buf
    buf --> dct["二维 DCT"]
    dct --> q["量化"]
    q --> h["Huffman 编码"]
    h --> p["比特流打包"]
    p --> j["JFIF 封装"]
    q -.->|Full 模式量化表| j
    j --> jpg["JPEG"]
```

| 模块 | 输入与输出 |
| --- | --- |
| `rgb_to_ycbcr` | 可选的 RGB888 入口，转换成内部 YUYV 格式 |
| `input_buffer`、`bram_sdp` | 按 8 行缓存像素，按 MCU 顺序读出 8×8 块 |
| `dct_2d`、`dct_1d` | 对每个块依次做行、列定点变换，按列输出频率系数 |
| `quantizer` | 按亮度或色度表量化系数，Full 模式还向文件头提供量化表 |
| `huffman_encoder` | 写入块缓冲时完成 Zigzag 重排，再做 DC 差分、AC 游程和 Huffman 编码 |
| `bitstream_packer` | 将变长码拼成字节，处理字节填充、重启标记和帧尾补位 |
| `jfif_writer` | 在压缩数据前写入文件头及可选 EXIF，末尾写入 JPEG 结束标记 |

## 块调度与缓存

4:2:2 的一个最小编码单元（MCU）覆盖 16×8 像素。每个 MCU 按左侧 Y、右侧 Y、Cb、Cr
的顺序送入四个块。一帧的块数为 `(宽度 / 16) × (高度 / 8) × 4`。

输入缓存可以在上一帧输出结束前预收下一帧。进入 DCT 的每个块都要预留一个 Huffman
缓冲位置，直到打包器接收该块的结束码才释放。位置用尽时暂停启动新块，已开始的块连续完成。
`HUFF_BANKS` 可选 2、4、8，默认 4。具体启动条件见[帧控制](control.md#帧状态机)。

## 吞吐量估算

按每块 64 周期、每个 MCU 四块估算，平均每像素需要两个核心周期。
下表没有计入文件头、流水线排空、复杂图像的编码等待和下游停顿。

| 目标 | YUYV 有效输入带宽 | 理想最低核心频率 |
| --- | ---: | ---: |
| 720p60 | 110.592 MB/s | 110.592 MHz |
| 1080p30 | 124.416 MB/s | 124.416 MHz |
| 1080p60 | 248.832 MB/s | 248.832 MHz |

## 验证思路

- 用同一组样本对照 Python 模型，核对采样方式、量化表、系数和完整解码结果。
- 连续输入不同尺寸的帧，检查块数、重启标记位置和帧间 DC 预测值复位。
- 对相同配置逐帧比较 Verilog 与 VHDL 的 JPEG 字节。周期统计见[吞吐量测量](../simulation/core.md#吞吐量测量)。

[核心仿真](../simulation/core.md) · [系统架构](README.md) · [AXI 数据通路](axi-stream.md) · [控制逻辑](control.md)
