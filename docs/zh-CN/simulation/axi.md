# AXI 接口与帧控制仿真

[English](../../en/simulation/axi.md) | **简体中文**

[顶层测试平台](../../../tb/tb_iverilog.sv)通过 AXI4-Lite 配置编码器，从视频口送入像素，
按 JPEG 包尾分帧保存。输入和输出均支持暂停，测试平台只记录握手成功的字节。

## 通用 AXI 顶层

在项目根目录运行[专项脚本](../../../scripts/verify_axi_ip.py)。默认逐一检查 16、32、64 位总线，
调试某一种位宽时加 `--width 64`。VHDL 核心需要混合语言仿真支持。

```sh
python scripts/verify_axi_ip.py
python scripts/verify_axi_ip.py --language vhdl
python scripts/verify_axi_ip.py --sim icarus --width 64
```

[测试平台](../../../fpga/tb/tb_tinymjpeg_axi.sv)将写地址与数据错开，延迟读写响应，
在输入插入空拍，在输出施加反压。结果保存在 `build/axi-ip/<仿真器>-<语言>-<位宽>/`。

| 激励 | 检查内容 |
| --- | --- |
| 64×8，质量 95，容量分别为 1024 和 861 字节 | `normal.jpg` 和 `exact.jpg` 都是 861 字节，与[核心基准](../../../verification/reports/modelsim-verilog-all.json)中 `full_q95_64x8_normal` 一致 |
| 暂停接收最后一拍 | `FRAME_SIZE` 已记录完整长度，`BYTES` 仍为 0，恢复握手后更新为 861 |
| 容量为 856 或 857 字节 | `full-beat.bin` 和 `short.bin` 分别保留对应长度的前缀，均报告溢出 |
| 64×16 只输入前 8 行，容量为 3 字节 | 在原图送完前发出包尾、报告溢出，复位后可重新编码 |
| 容量为 0、输入 `TKEEP` 缺失或包尾提前 | 分别检查禁止输入、`FLAGS[2]` 和 `STATUS[2]` |

## 寄存器读写

已有 [smoke](README.md#编码第一张图) 结果时，查看 `full_q75_64x8_normal` 和
`lite_q75_64x8_normal` 的 `simulation.log`，搜索 `AXI REGISTER CHECKS`。
也可用 Icarus 单独运行两帧的[寄存器测试](../../../scripts/verify_axi_regs.py)。

```sh
python scripts/verify_axi_regs.py --quality 75
python scripts/verify_axi_regs.py --lite --quality 75
```

| 激励 | 预期结果 |
| --- | --- |
| 分别先送写地址 AW、先送写数据 W，延迟拉高 `BREADY`、`RREADY` | 地址和数据收齐后只写一次，等待期间响应和读数据保持稳定 |
| 分字节写 `RESTART`，最后一次 `WSTRB=0` | 两次有效写把寄存器改成 `0x1234`，零写使能后读值不变 |
| 分别写 Full 和 Lite 的 `QUALITY` | Full 读回写入值，Lite 写入其他值后仍读回固定质量 |
| 读帧计数、长度和状态，再向 `STATUS` 位 1 写 1 | 独立两帧测试中 `FRAME_CNT=2`，`FRAME_SIZE` 等于末帧实际字节数，`frame_done` 清零 |

寄存器偏移和参数生效时间见[帧控制](../architecture/control.md#寄存器)。

## 连续帧与配置切换

```sh
python scripts/run_sim.py --sim modelsim --suite stream
```

| 用例目录 | 操作 | 检查结果 |
| --- | --- | --- |
| `stream_dimensions` | 连续输入 RGB 图像，当前帧首像素握手后写下一帧尺寸 | 三张 JPEG 依次为 128×24、64×8、256×16，每帧带 EXIF。另检查 `CAPS` 读值及 `FRAME_DIM` 的对齐、限幅 |
| `stream_control` | 首帧中途把质量从 75 改为 50，暂停使能，插入输入间隙 | 三帧的量化表依次对应 Q75、Q50、Q50，重启间隔为 2 个 MCU |
| `stream_lite` | 两个 Huffman 缓冲区，Lite Q100，连续送两帧 | 两张 64×8 图像均可解码，定点系数逐个匹配 |
| `stream_wide` | 输入一张 4096×8 图像 | 尺寸与块数正确，行尾无截断 |

打开用例目录的 `stream.log` 查看每帧的尺寸、质量、长度和系数差异。
`run/sim_output_f0.jpg` 对应第一帧。输入图案随帧变化，便于发现重复帧或串帧。

只复现某个场景时，直接使用 [verify_stream.py](../../../scripts/verify_stream.py)。
下列命令依次测试提前写尺寸、帧中切换质量、两种 RTL 逐字节对照。

```sh
python scripts/verify_stream.py --sim modelsim-verilog --dims 128x24,64x8,256x16 --dims-early --rgb --exif
python scripts/verify_stream.py --sim modelsim-vhdl --quality2 50 --toggle-enable --restart 2 --gaps
python scripts/verify_stream.py --sim cocotb-vhdl --xcheck --width 64 --height 16 --restart 3 --gaps
```

独立运行的结果位于 `build/sim_stream/`。第三条命令用 GHDL 和 [cocotb 测试平台](../../../tb/cocotb/test_stream.py)
驱动 VHDL，再用 Icarus 运行 Verilog，对比每帧 JPEG。需同时安装这两套仿真工具和
[cocotb 依赖](core.md#使用-cocotb)。

## 观察握手与帧尾

| 波形位置 | 计数方法 |
| --- | --- |
| `s_axis_vid_*` | 视频模式检查首像素的 `TUSER` 和每行的 `TLAST`。整帧模式仅末像素带 `TLAST` |
| `m_axis_jpg_*` | 只在 `TVALID && TREADY` 时接收一个字节，`TLAST` 与 `FF D9` 中的 `D9` 同拍 |
| `STATUS` 和 `FRAME_SIZE` | `frame_done` 可能先于 JPEG 末字节到达。按输出包尾结束计数，再核对长度 |

单独检查打包器的暂停和重启边界时运行下面的命令。

```sh
python scripts/run_sim.py --sim modelsim --suite unit
```

[反压用例](../../../tb/unit/tb_packer_backpressure.sv)周期性拉低打包器的 `out_ready`，
还原输出比特并与已接收的码字逐位比较。[重启用例](../../../tb/unit/tb_packer_restart.sv)
检查 13 位码字的尾部补位，预期字节为 `AA AF FF D0`。两项都只覆盖内部打包器。

## 整帧输入与输出反压

```sh
python scripts/run_sim.py --sim modelsim --suite axi
python scripts/run_sim.py --sim modelsim --language vhdl --suite axi
```

测试平台在 AXI4-Stream 端口模拟读写 DMA 的收发节奏。720p 用例只检查适配器，
Full 和 Lite 用例分别连续编码 128×24、64×8、256×16 三帧。平台 DMA 和 DDR 留到上板验证。

| 操作 | 通过条件 |
| --- | --- |
| [720p 适配器测试](../../../tb/unit/tb_axis_frame_adapter.sv)每行末像素暂停 3 拍 | 输入包尾 1 次，视频口实际接收 921,600 个像素、1 个帧首和 720 个行尾 |
| 让包尾提前出现，或在末像素省略包尾 | 两种情况均置位 `STATUS[2]` 并暂停输入，软复位清除错误，后续正常帧可解码 |
| 在文件头、两张量化表、压缩区首字节和末字节 `D9` 拉低 `TREADY`，其余周期随机停顿 | 压缩区首字节等待 4,096 拍，等待时数据和标记稳定。整帧输入的 JPEG 与逐行输入、全程就绪时逐字节一致 |
| 每帧末字节握手前后读取寄存器 | 握手前 `FRAME_SIZE` 仍为上一帧长度，握手后等于本帧接收的字节数。`FRAME_CNT` 每帧只递增一次 |

在 `axi_full/` 或 `axi_lite/` 下查看 `stream.log`，三帧均应显示 `IDENTICAL`。
输出保存在 `run/sim_output_f*.jpg`，逐行输入的对照文件在 `run/direct_video/`。
只检查输出暂停时，可运行以下命令，参照文件位于该次运行的 `always_ready/`。

```sh
python scripts/verify_stream.py --sim modelsim-verilog --output-stalls --rgb --exif --dims 128x24,64x8,256x16 --dims-early
```

[AXI 数据通路](../architecture/axi-stream.md) · [Linux 驱动验证](linux-v4l2-m2m.md) · [仿真目录](README.md)
