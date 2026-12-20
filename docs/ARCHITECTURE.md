# 编码器结构与接口

## 数据通路

```text
YUYV ──────────────┐
RGB → rgb_to_ycbcr ┴→ input_buffer → dct_2d → quantizer
                                                 ↓
JPEG ← jfif_writer ← bitstream_packer ← huffman_encoder
```

`mjpegzero_enc_top` 实例化整条流水线、AXI-Lite 寄存器、帧控制和块身份跟踪。
一个 4:2:2 MCU 对应 16×8 像素，含两个 Y 块、一个 Cb 块和一个 Cr 块。

| 模块 | 职责 |
| --- | --- |
| `input_buffer` | 拆分 YUYV、缓存输入行并按 MCU 顺序输出 8×8 块 |
| `bram_sdp` | 行为级简单双口 RAM；内部缓存依赖该模块 |
| `dct_1d` / `dct_2d` | 固定点一维/二维 DCT |
| `quantizer` | 按质量因子缩放量化表并量化 DCT 系数 |
| `huffman_encoder` | 按 Zigzag 位置写入块缓冲，执行 DC 差分、AC 游程和标准 Huffman 编码 |
| `bitstream_packer` | 变长比特拼接、字节填充、重启边界处理 |
| `jfif_writer` | JPEG/JFIF 标记、量化/Huffman 表、可选 EXIF 和压缩数据输出 |
| `axi4_lite_regs` | 控制和状态寄存器 |
| `rgb_to_ycbcr` | 可选 RGB888 到内部 YUYV 路径 |

Verilog 与 VHDL 是同一接口的两套实现，集成时选用其中一套。
主机软件模型位于 `model/`，不参与 HDL 综合。

输入按 8 行一组缓存。编码器在开始一个 8×8 块前预留 Huffman 缓冲空间，
块一旦开始就连续送入 DCT。每帧的块数为 `(width / 16) × (height / 8) × 4`。
`HUFF_BANKS` 限制在途块数，默认 4，可选 2 或 8。上一帧写完 EOI 前，
输入可利用空闲行缓存预收下一帧，编码流水线按帧顺序处理。

## 输入时序

输入只在 `s_axis_vid_tvalid && s_axis_vid_tready` 时被接受。
`tuser=1` 表示帧的第一个像素；每行最后一个像素对应 `tlast=1`。
YUYV 每个像素一个 16 位字：偶数像素 `{Cb,Y}`，奇数像素 `{Cr,Y}`。
RGB888 为 `{R[23:16], G[15:8], B[7:0]}`。两种语言都从 `RGB_INPUT` 推导位宽。
反压时保持像素和标记不变。输入端必须按实际配置的宽高生成完整帧。

## 输出时序

`m_axis_jpg_tvalid=1` 表示本周期有一个有效 JPEG 字节。
`m_axis_jpg_tlast` 标识该帧最后一个字节。输出不支持反压。
连续帧分别输出完整 JPEG；模块本身不提供 AVI、HTTP、RTP 等容器或传输协议。

## 寄存器

控制口使用 32 位数据和 5 位字节地址，地址按 4 字节对齐。AW 与 W 可独立到达，
写操作按 `WSTRB` 合并字节。读写方向各支持一个未完成事务。

| 偏移 | 名称 | 用途 |
| --- | --- | --- |
| `0x00` | CTRL | bit 0 使能，bit 1 保持数据通路复位，软件写 0 解除 |
| `0x04` | STATUS | bit 0 为 busy，bit 1 为 frame_done，写 1 清除，硬件同拍置位优先 |
| `0x08` | FRAME_CNT | 只读，最后一个 Huffman 块完成时计数加一 |
| `0x0C` | QUALITY | Full 使用低 7 位，编码时限制到 1–100，复位为 95。Lite 读出 `LITE_QUALITY` 并忽略写入 |
| `0x10` | RESTART | 低 16 位为重启间隔，单位为 MCU，0 禁用 |
| `0x14` | FRAME_SIZE | 只读，最近输出完整 JPEG 的字节数，包含 SOI 和 EOI |
| `0x18` | FRAME_DIM | 低 16 位为宽，高 16 位为高，复位取 `IMG_WIDTH`、`IMG_HEIGHT` |
| `0x1C` | CAPS | 只读，低 16 位为最大宽度，高 16 位为最大高度 |

### 逐帧配置

`MAX_WIDTH` 和 `MAX_HEIGHT` 为 0 时分别沿用默认宽高。最大尺寸必须能容纳默认尺寸。
宽度按 16 像素对齐，高度按 8 行对齐。写 `FRAME_DIM` 后硬件向下对齐，
再限制在 16×8 到 `CAPS` 之间。建议整字写入并读回确认。
例如 640×480 对应 `0x01E00280`。

外部输入首次握手且 `tuser=1` 时锁存该帧宽高。质量和重启间隔在首组行已缓存、
帧控制器从 `F_IDLE` 进入 `F_QWAIT` 时锁存。连续帧可以在当前帧首像素握手后
写下一帧的尺寸。若要同时改变质量或重启间隔，最简单的做法是先等上一帧
输出结束，写好各项配置，再放行下一帧首像素。

清除使能会暂停输入和新块启动，已经进入流水线的数据仍可输出。
`STATUS.frame_done` 可能在 `FRAME_SIZE` 更新前置位。接收端应以
`m_axis_jpg_tvalid && m_axis_jpg_tlast` 判断字节流结束。
使用 DMA 时还需等待 DMA 写入完成，详见 [SoC 接入建议](SOC_INTEGRATION.md)。
