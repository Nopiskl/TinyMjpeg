# 本地验证记录

验证日期：2026-09-30。

环境：Windows，ModelSim SE-64 2020.4，Python 及 NumPy/Pillow。
本记录仅陈述实际执行结果。机器可读汇总见 [summary.json](summary.json)。

## 默认功能回归

| 检查 | 结果 | 证据 |
| --- | --- | --- |
| Verilog，`--suite all` | 23/23 PASS | [报告](reports/modelsim-verilog-all.json) |
| VHDL，`--suite all` | 23/23 PASS | [报告](reports/modelsim-vhdl-all.json) |
| 仅复制源文件，带空格路径，从外部工作目录运行 | 6/6 PASS | [报告](reports/portability-smoke.json) |
| Verilog/VHDL 输出比较 | 默认回归的 22 对 JPEG 全部逐字节一致 | [汇总](summary.json) |
| Huffman 标准表检查 | PASS | [输出](reports/verify_huffman_rom.txt) |
| Lite 质量表检查 | PASS | [输出](reports/verify_lite_quality.txt) |
| Verilog/VHDL/Python 质量缩放一致性 | PASS | [输出](reports/verify_quality_scale.txt) |
| 人为损坏 DHT 表编号的 JPEG | 被完整解码检查拒绝 | [汇总](summary.json) |

默认回归包含：

- 两种模式的 Q50/Q75/Q95 编码，共 6 项。
- 两种模式各 7 项边界测试：RGB、输入间隙、16×8、两帧、Q75 的 64×16 跨行、EXIF、重启。
- Zigzag 连续块、打包器反压、打包器重启，共 3 项。

每种语言有 20 项端到端编码测试，其中两个多帧用例各输出两帧，总计 22 帧。
这些结果支持已测配置和激励下的功能行为，不代表所有参数组合均已覆盖。

## 保留的严格数值对照失败

```sh
python scripts/run_sim.py --sim modelsim --suite precision
python scripts/run_sim.py --sim modelsim --language vhdl --suite precision
```

| 配置 | 最大 DC 差 | 最大 AC 差 | 原容差 | Verilog / VHDL |
| --- | ---: | ---: | ---: | --- |
| Full，Q100，64×8 | 1 | 3 | 1 | FAIL / FAIL |
| Lite，Q100，64×8 | 1 | 3 | 1 | FAIL / FAIL |
| Full，Q95，64×16 | 1 | 2 | 1 | FAIL / FAIL |
| Lite，Q95，64×16 | 1 | 2 | 1 | FAIL / FAIL |

逐项证据：[Verilog](reports/modelsim-verilog-precision.json)、
[VHDL](reports/modelsim-vhdl-precision.json)。两个命令均返回退出码 1。

这些用例在仿真 testbench、JPEG 完整解码、尺寸、采样和量化表检查之后，
因系数误差超过容差而失败。RTL 和 Python 参考使用不同数值实现，
具体算术偏差仍需定位。

默认跨行用例采用 Q75，Q95 跨行与 Q100 被明确放在 `precision` 套件中，
用于持续保留这组已知失败。默认回归通过不表示严格压力套件通过。

## 还没有执行的路径

- Icarus Verilog 仿真后端。
- GHDL/cocotb 仿真后端。
- GitHub Actions 远端 CI。
- 完整 720p 套件。
- 综合、布局布线、时序和上板验证；项目范围不包含这些流程。

相关入口或 CI 配置已经整理，但没有将“提供入口”记为“验证通过”。

## 证据保留方式

`verification/reports/` 保存本次汇总报告快照。JSON 中的 `source_report` 与 `artifact_root`
指向当时的项目内相对路径；详细编译日志、仿真日志、工作库和图像位于 `build/`。
可删除并重新生成 `build/`，但删除后历史报告中的详细产物路径将不可访问。
