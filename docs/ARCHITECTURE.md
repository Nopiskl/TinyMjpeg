# 编码器结构与接口

## 数据通路

```text
YUYV 输入 ───────────────────┐
RGB 输入 → rgb_to_ycbcr ─────┤
                            ↓
input_buffer → dct_2d → quantizer → zigzag_reorder
                                       ↓
              jfif_writer ← bitstream_packer ← huffman_encoder
                   ↓
               JPEG 字节流
```

`mjpegzero_enc_top` 实例化整条流水线、AXI-Lite 寄存器、帧控制和块身份跟踪。
一个 4:2:2 MCU 对应 16×8 像素，含两个 Y 块、一个 Cb 块和一个 Cr 块。

| 模块 | 职责 |
| --- | --- |
| `input_buffer` | 拆分 YUYV、缓存输入行并按 MCU 顺序输出 8×8 块 |
| `bram_sdp` | 行为级简单双口 RAM；内部缓存依赖该模块 |
| `dct_1d` / `dct_2d` | 固定点一维/二维 DCT |
| `quantizer` | 按质量因子缩放量化表并量化 DCT 系数 |
| `zigzag_reorder` | 系数 Zigzag 重排和块缓冲 |
| `huffman_encoder` | DC 差分、AC 游程和标准 Huffman 编码 |
| `bitstream_packer` | 变长比特拼接、字节填充、重启边界处理 |
| `jfif_writer` | JPEG/JFIF 标记、量化/Huffman 表、可选 EXIF 和压缩数据输出 |
| `axi4_lite_regs` | 控制和状态寄存器 |
| `rgb_to_ycbcr` | 可选 RGB888 到内部 YUYV 路径 |

Verilog 与 VHDL 是同一接口的两套实现，集成时选用其中一套。
主机软件模型位于 `model/`，不参与 HDL 综合。

## 输入时序

输入只在 `s_axis_vid_tvalid && s_axis_vid_tready` 时被接受。
`tuser=1` 表示帧的第一个像素；每行最后一个像素对应 `tlast=1`。
YUYV 每个像素一个 16 位字：偶数像素 `{Cb,Y}`，奇数像素 `{Cr,Y}`。
RGB888 为 `{R[23:16], G[15:8], B[7:0]}`。

## 输出时序

`m_axis_jpg_tvalid=1` 表示本周期有一个有效 JPEG 字节。
`m_axis_jpg_tlast` 标识该帧最后一个字节。输出不支持反压。
连续帧分别输出完整 JPEG；模块本身不提供 AVI、HTTP、RTP 等容器或传输协议。

## 寄存器

| 偏移 | 名称 | 用途 |
| --- | --- | --- |
| `0x00` | CTRL | bit 0：使能；bit 1：软复位 |
| `0x04` | STATUS | busy、frame_done 状态；frame_done 可写 1 清除 |
| `0x08` | FRAME_CNT | 已完成帧计数 |
| `0x0C` | QUALITY | Full 模式运行时 JPEG 质量，1–100 |
| `0x10` | RESTART | MCU 重启间隔；0 禁用 |
| `0x14` | FRAME_SIZE | 最近完成帧的字节数 |

具体寄存器行为以 `rtl/*/axi4_lite_regs.*` 为准。现有回归使用确定的 AXI 访问模式，
未覆盖所有 AW/W 相对到达顺序、字节写和帧中控制更新场景。
