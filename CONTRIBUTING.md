# 贡献与维护

本仓库范围是 JPEG 编码器 RTL 和功能仿真。板级、网络、JTAG、视频源或操作系统驱动
应放在独立工程中，通过公开接口连接本核心。

## 修改前

- 阅读 `LICENSE` 和 `NOTICE`，保留原有版权声明。
- 安装 `requirements.txt`，确认所用仿真器工具在 PATH。
- 从 `rtl/files_verilog.f` 或 `rtl/files_vhdl.f` 确认源文件顺序。

## 验证修改

```sh
python scripts/verify_huffman_rom.py
python scripts/verify_lite_quality.py
python scripts/verify_quality_scale.py
python scripts/run_sim.py --sim modelsim --suite all
python scripts/run_sim.py --sim modelsim --language vhdl --suite all
```

也可以使用文档中的 Icarus/GHDL 路径。修改流水线或缓存时，加入能复现行为的
自检查用例，并检查跨块、跨行、多帧和输入停顿。修改参数或寄存器时同步更新接口文档。
高质量数值精度检查存在已知偏差，修复相关算术时应单独运行 `--suite precision`，
不能通过放宽容差使其通过。

提交源文件、文档和必要的测试代码，不提交 `build/` 的工作库、波形或生成图像。
报告问题时附上运行命令、工具版本、失败日志以及 `report.json`。
文档中的验证结果必须区分本地实际执行、CI 配置和未执行的工具链。
