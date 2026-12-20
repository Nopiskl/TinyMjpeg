# 功能仿真

## 环境配置

需要 Python 3.9 或更高版本。安装参考模型依赖：

```sh
python -m pip install -r requirements.txt
```

根据 RTL 语言选择仿真工具，并将对应命令加入 PATH：

| 仿真工具 | 支持的实现 | 所需命令 |
| --- | --- | --- |
| ModelSim / Questa | Verilog、VHDL | `vlib`、`vlog`、`vsim`；VHDL 另需 `vcom` |
| Icarus Verilog | Verilog | `iverilog`、`vvp` |
| GHDL + cocotb | VHDL | `ghdl`，以及 `requirements-cocotb.txt` 中的 Python 依赖 |

ModelSim 的 VHDL 路径使用 SystemVerilog 测试平台，需要混合语言仿真支持。

## 运行测试

在项目根目录执行：

```sh
python scripts/run_sim.py --sim modelsim --language verilog --suite all
python scripts/run_sim.py --sim modelsim --language vhdl --suite all
python scripts/run_sim.py --sim icarus --suite all
```

`--language` 默认为 `verilog`，`--suite` 默认为 `smoke`。
脚本按自身位置定位项目，可以从其他工作目录通过绝对路径调用。

| 套件 | 测试内容 | 用例数 |
| --- | --- | ---: |
| `smoke` | Full/Lite × Q50/Q75/Q95，64×8 | 6 |
| `regression` | smoke，以及 RGB、输入间隙、16×8、两帧、跨 MCU 行、EXIF、重启 | 20 |
| `unit` | 打包器反压和重启边界 | 2 |
| `stream` | 连续变尺寸、帧中控制、Lite Q100 双缓冲、4096 像素宽度 | 4 |
| `precision` | Full/Lite 的 Q100 小帧和 Q95 跨 MCU 行精度检查 | 4 |
| `all` | regression + precision + unit + stream | 30 |
| `720p` | Full/Lite Q95，1280×720 | 2 |

`regression` 中的跨 MCU 行用例为 Q75、64×16，其余边界用例采用 Q95。
Q75 的 64×8 常规用例同时检查 AXI4-Lite，包括地址和数据分拍到达、
延迟接受读写响应、按字节写和状态清除。完整 720p 测试需要单独运行。

```sh
python scripts/run_sim.py --sim modelsim --suite 720p
```

## 测试数据

`scripts/generate_test_vectors.py` 离线生成 1280×720 RGB 测试图及其裁剪图像，
然后输出 YUYV/RGB 激励、DCT/量化中间数据和参考 JPEG。
图像使用确定的整数公式，包含三通道渐变与周期回绕；另有灰阶和棋盘格向量。

统一仿真入口在每次编码测试前重新生成 `build/vectors/`。
仅运行模块级 `unit` 套件时不需要图像数据。也可以单独生成向量：

```sh
python scripts/generate_test_vectors.py
```

## 输出文件

每次运行在 `build/<仿真器>/<语言>/<时间戳>/` 下创建独立目录：

```text
<时间戳>/
├── report.json             各用例结果、工具版本和 RTL 哈希
├── tool_version.log
└── <用例名>/
    ├── compile.log         编译日志
    ├── simulation.log      仿真日志
    ├── frame_0.jpg         第一帧 JPEG
    ├── frame_1.jpg         多帧测试的第二帧 JPEG
    ├── sim_output.jpg      最后一帧 JPEG
    └── result.json         单个用例的检查结果
```

ModelSim 路径还会生成工作库、transcript 和 VHDL 编译日志。
720p 测试使用 `sim_output.jpg` 保存输出。连续帧用例的检查记录在 `stream.log`，
逐帧结果位于 `run/sim_output_f<序号>.jpg`。

全部用例通过时脚本返回 0；任一用例失败时返回非零值。
先查看 `report.json` 中失败用例的 `error`，再查看对应日志。
`build/` 中的文件均可通过重新运行生成。

## 检查内容

编码器测试检查以下内容：

1. 编译和仿真正常结束，测试平台打印 `ALL TESTS PASSED`，没有失败或超时信息。
2. 输出具有 SOI/EOI 标记，并能通过 Pillow `load()` 完整解码。
3. 图像尺寸、YCbCr 4:2:2 采样和量化表符合配置。
4. 解码后的 DC/AC 系数与参考模型比较，最大绝对差不超过 1。
5. 多帧测试逐帧检查；EXIF 测试额外检查 APP1/TIFF 和分辨率字段。
6. 重启测试要求存在 DRI/RST 标记，解码像素与同模式、同质量的无重启输出一致。

模块级测试检查打包器反压期间的数据完整性和重启边界的尾部比特。
这部分反压发生在编码器内部，顶层 JPEG 端口仍要求接收端始终可用。
`tb_rgb_to_ycbcr.sv` 和 `tb/vhdl/tb_rgb_to_ycbcr.vhd` 用于观察颜色转换输出，
不属于统一入口的自检查套件；RGB 功能通过端到端 RGB 用例检查。

## 数值精度检查

RTL 使用固定点计算，Python 参考编码器使用浮点模型。
`precision` 套件对高质量配置执行最大系数差为 1 的严格检查：

```sh
python scripts/run_sim.py --sim modelsim --suite precision
python scripts/run_sim.py --sim modelsim --language vhdl --suite precision
```

YUYV 参考图从送入 RTL 的 16 位字拆出 Y、Cb、Cr 三个 8 位分量，再进行浮点 DCT。
若从原始 RGB 直接计算浮点分量，就会把输入取整差异也算入编码误差。
RGB888 路径单独模拟 RTL 的定点颜色转换和色度采样。两种路径都要求
在默认回归中量化后的 DC 和 AC 系数与浮点模型的最大绝对差都不能超过 1。

## 连续帧和吞吐量

以下命令分别验证提前写入下一帧尺寸、帧中修改质量并暂停输入，以及两种语言的输出一致性。

```sh
python scripts/verify_stream.py --sim modelsim-verilog --dims 128x24,64x8,256x16 --dims-early --rgb --exif
python scripts/verify_stream.py --sim modelsim-vhdl --quality2 50 --toggle-enable --restart 2 --gaps
python scripts/verify_stream.py --sim cocotb-vhdl --xcheck --width 64 --height 16 --restart 3 --gaps
```

独立运行时输出位于 `build/sim_stream/`。每帧使用不同的测试图，逐帧检查尺寸、
量化表、Huffman 表、重启标记顺序、系数和 JPEG 完整解码。
`--xcheck` 额外使用 Icarus 编译 Verilog 并逐字节比较，需同时安装 Icarus。

流式测试默认同时要求与定点模型逐系数相等。定点模型使用 12 位小数的余弦矩阵，
在行、列 DCT 后各舍入一次，再用 16 位倒数量化。额外的 RGB Q100 变尺寸用例中，
两帧各有一个系数与浮点模型相差 2。该用例使用 `--coeff-check fixed`，
要求与定点模型完全一致，并单独报告浮点差值。默认回归和 `precision` 的浮点容差保持为 1。

吞吐量脚本使用 Verilog 内部信号统计首个块发出到最后一个 EOB 的周期数。

```sh
python scripts/measure_throughput.py --sim modelsim --quality 75 95 100 --rows 0 360
python scripts/measure_throughput.py --sim icarus --quality 100 --rows 0 --min-fps 75
```

每次取 1280×8 的图像条带。脚本以 150 MHz、每帧 28,800 个块推算 720p 帧率，
不计帧首填充、帧尾排空和下游等待。实际帧率还取决于目标器件时序和图像内容。

## cocotb / GHDL

安装 cocotb 依赖后执行：

```sh
python -m pip install -r requirements-cocotb.txt
python tb/cocotb/test_runner.py vhdl full 95 2
python tb/cocotb/test_runner.py vhdl lite 75 2
python tb/cocotb/test_runner.py verilog full 95 2
```

参数依次为语言、模式、质量因子、帧数。Verilog 使用 Icarus，VHDL 使用 GHDL。
参考质量支持 50、75、95、100；输出写入 `build/cocotb/`。
该入口执行逐帧系数比较，完整 JPEG 解码检查由 `scripts/run_sim.py` 提供。

## 专项检查

检查 Huffman 表、固定质量量化表和质量缩放公式：

```sh
python scripts/verify_huffman_rom.py
python scripts/verify_lite_quality.py
python scripts/verify_quality_scale.py
```

以下脚本使用 Icarus Verilog，分别检查编码器输出、寄存器和 EXIF：

```sh
python scripts/verify_rtl_sim.py
python scripts/verify_rtl_sim.py --lite
python scripts/verify_axi_regs.py
python scripts/verify_exif.py
```

## 常见问题

| 现象 | 检查方式 |
| --- | --- |
| 提示仿真工具不在 PATH | 在当前终端执行 `vsim -version` 或 `iverilog -V`，检查工具安装和 PATH |
| VHDL 编译或加载失败 | 确认 `vcom` 可用，且仿真器支持 VHDL 与 SystemVerilog 混合仿真 |
| 超时或没有输出 JPEG | 查看 `simulation.log`，检查复位、使能、输入握手和帧行标记 |
| 系数比较失败 | 查看 `result.json` 中的误差；高质量配置参见数值精度检查 |
| 修改源码后需要排除旧产物影响 | 使用统一入口重新运行，每次运行使用新的工作目录 |
