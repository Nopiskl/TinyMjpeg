# Linux V4L2 M2M 驱动验证

[English](../../en/simulation/linux-v4l2-m2m.md) | **简体中文**

目标是向 `OUTPUT` 队列提交一帧 YUYV，从 `CAPTURE` 队列取回一张 JPEG，
与同一输入、同一配置的 RTL 输出逐字节比较。没有板卡时，可以先完成主机测试和模块构建。

## 主机检查

在 Linux 下进入项目根目录。第一条命令只需要 C 编译器和 Linux 用户空间头文件。
第二条命令使用目标内核的构建目录，配置要求见[驱动构建说明](../../../linux/README.md)。

```sh
make -C linux test tools
make -C linux module KDIR=/path/to/kernel/build
modinfo build/linux/module/tinymjpeg.ko
```

[主机测试](../../../linux/tests/test-job.c)直接调用[驱动的完成判定函数](../../../linux/drivers/media/platform/tinymjpeg/tinymjpeg.h)。
38 项检查包括通知顺序、取消、异常标记、容量和长度。成功时输出 `PASS: 38 driver completion checks`。
这些测试不启动内核队列，也不触发真实 DMA 回调。

## 准备对照数据

已有 [720p 整帧仿真](core.md#整帧仿真)结果时，进入本地 `report.json` 旁的
`full_q95_1280x720_normal/`。设备端采用相同配置，使用 Full 模式、质量 95，关闭 EXIF 和重启标记。

| 文件 | 用途 |
| --- | --- |
| `test_vectors/yuyv_720p.hex` | 本次仿真实际送入的 16 位像素字 |
| `input.yuyv` | 转换后交给应用的原图，每行 2,560 字节 |
| `sim_output.jpg` | 本次 RTL 输出，作为设备编码结果的对照文件 |

在用例目录的 Python 解释器中执行以下代码。每个字先写低字节，两个相邻像素按 `Y0 Cb Y1 Cr` 排列。

```python
from pathlib import Path

raw = bytearray()
with Path("test_vectors/yuyv_720p.hex").open(encoding="ascii") as words:
    for word in words:
        raw.extend(int(word, 16).to_bytes(2, "little"))

assert len(raw) == 1280 * 720 * 2
Path("input.yuyv").write_bytes(raw)
```

只有[归档报告](../../../verification/reports/modelsim-verilog-720p.json)时，可以在项目根目录执行
`python scripts/generate_test_vectors.py`，从 `build/vectors/yuyv_720p.hex` 读取原图。
设备端编码后，可用 `sha256sum capture.jpg` 与报告中相同 RTL 版本、相同配置的 `frames[0].sha256` 核对。

原图固定为 1,843,200 字节。归档样例的 JPEG 为 776,979 字节。
压缩长度随画面和配置变化，不能用这个样例长度确定目标缓冲区容量。

## QEMU 联合仿真

虚拟机运行 Linux、正式驱动和用户态程序。独立的[测试模块](../../../linux/tests/qemu/tmj_sim.c)
提供寄存器窗口与两条 DMAengine 通道。主机通过 4 MiB 共享内存读取 YUYV、尺寸、质量和容量，
执行 Verilog 编码，再把 JPEG 送回虚拟机的 CAPTURE 缓冲区。

```text
QEMU   /dev/video0 → V4L2 M2M → tinymjpeg.ko → tmj_sim.ko
                                                  ↕ 共享内存
主机   AXI 测试平台 ←→ tinymjpeg_axi ←→ Verilog 编码核心
```

### 运行

使用 x86-64 Linux 主机，准备同一版本的内核镜像、构建目录和未压缩的媒体模块。
主机需要 Python、静态 BusyBox、cpio、QEMU、可静态链接的 C 工具链和 Icarus Verilog。
`--compliance` 需要 v4l-utils，`--hd` 需要 Verilator 和 C++ 编译器。首次运行按
[仿真环境说明](README.md#环境配置)安装 Python 依赖。已有输入向量时可以跳过生成步骤。

```sh
python3 scripts/generate_test_vectors.py
version=5.15.0-139-generic
python3 linux/tests/qemu/run.py \
    --kernel "/boot/vmlinuz-$version" \
    --kdir "/lib/modules/$version/build" \
    --modules "/lib/modules/$version" \
    --compliance --hd
```

版本号可替换为本机准备的内核版本。脚本在虚拟机内加载和卸载模块，主机无需加载驱动。
如需指定静态 BusyBox 和 SeaBIOS，分别传入 `--busybox` 和 `--bios-dir`。
默认使用 64×8 样本。增加 `--hd` 后，测试会重新加载模拟设备，改用 1280×720 的能力上限。

### 检查内容

| 场景 | 通过条件 |
| --- | --- |
| `v4l2-compliance -s 2` | 检查格式、控制、缓冲区和 MMAP 流式操作，包含阻塞等待、select、epoll |
| 只有 CAPTURE 开流 | 读 DMA 启动次数不变。两侧就绪后，先启动 JPEG 接收 |
| 先完成 TX 或先完成 RX | 保留第一次回调，暂缓第二次。两端非阻塞出队都返回 `EAGAIN`，第二次回调后各出队一次 |
| 两个文件句柄各排三对缓冲区 | 质量 95 与 50 相互独立，逐帧核对 JPEG、长度、缓冲区索引、时间戳和序号 |
| DMA 描述符准备失败、传输失败、包尾或掩码错误、溢出、零长度、计数或剩余长度不符、超时 | 11 个用例均按错误归还本帧，JPEG 长度为 0。同一条流的下一帧正确 |
| 中途停流、关闭文件、解绑平台驱动 | 在 DMA 同步完成前触发延迟回调。再次开流、重新打开或重新绑定后，首帧正确 |
| 720p，质量 95 | 虚拟机对应用保存的文件计算 SHA-256，与[归档基准](../../../verification/reports/modelsim-verilog-720p.json)一致 |

[队列测试](../../../linux/tests/qemu/test-v4l2.c)通过标准 ioctl 操作设备。
[主机脚本](../../../linux/tests/qemu/run.py)为每次编码单独启动 RTL 仿真，64×8 使用
[Icarus 测试平台](../../../fpga/tb/tb_tinymjpeg_axi.sv)，720p 使用
[Verilator 测试平台](../../../linux/tests/qemu/encoder.cpp)。测试保留驱动的 2 秒超时，
主机负载过高时应结合仿真耗时排查超时。

### 输出文件

| `build/linux/qemu/` 下的文件 | 内容 |
| --- | --- |
| `guest.log` | 内核启动、V4L2 接口检查、队列用例和卸载结果 |
| `report.json` | 成功后写入，包含驱动摘要、检查结果及每次 RTL 传输的尺寸、质量、容量、长度和 SHA-256 |
| `720p.jpg` | 启用 `--hd` 时主机返回的 JPEG。虚拟机内的用户态文件另行校验 |
| `verilator.log` | 720p 模型编译记录和位宽告警 |

这里验证的是帧级数据交换。模拟模块使用内存搬运和软件完成通知，各帧单独复位。
真实 DMA 的总线时序、缓存一致性、外部 FIFO 清空、持续帧率和板上延迟需要单独验证。

## 设备单帧联调

按[设备树示例](../../../linux/devicetree/tinymjpeg.dtsi)接好时钟、寄存器和 DMA，启动匹配的内核。
加载驱动后，使用实际节点替换 `/dev/videoX`。输入文件和 RTL 输出应来自同一用例。

```sh
build/linux/tinymjpeg-encode /dev/videoX 1280 720 95 input.yuyv capture.jpg
```

[示例程序](../../../linux/tools/tinymjpeg-encode.c)使用单平面 MMAP，按
[V4L2 M2M](https://docs.kernel.org/userspace-api/media/v4l/dev-mem2mem.html)
和[编码器格式协商流程](https://docs.kernel.org/userspace-api/media/v4l/dev-encoder.html)操作。

| 步骤 | 应用操作 | 核对内容 |
| --- | --- | --- |
| 查询设备 | `VIDIOC_QUERYCAP` | 支持单平面 M2M 和流式 I/O |
| 协商格式 | `VIDIOC_S_FMT` 先设置 CAPTURE 的 JPEG，再设置 OUTPUT 的 YUYV。设置质量 95，读回两端格式 | 尺寸 1280×720，原图行跨度 2,560 字节，记录压缩端的 `sizeimage` |
| 准备缓冲区 | 两端分别调用 `VIDIOC_REQBUFS`、`VIDIOC_QUERYBUF` 和 `mmap` | 目标容量满足协商值。将 `input.yuyv` 写入原图缓冲区 |
| 提交一帧 | `VIDIOC_QBUF` 提交空目标和原图，原图 `bytesused` 为 1,843,200。两端分别 `VIDIOC_STREAMON` | 记录原图时间戳，确认两端均已启动 |
| 收取结果 | 等待就绪，对两端调用 `VIDIOC_DQBUF`。检查错误标志、时间戳和长度，保存 `capture.jpg`，最后两端 `VIDIOC_STREAMOFF` | 成功帧满足 `0 < bytesused <= 目标容量`，且 `bytesused` 与该帧 `FRAME_SIZE` 一致 |

按 CAPTURE 返回的 [`bytesused`](https://docs.kernel.org/userspace-api/media/v4l/buffer.html)
保存有效数据。将 `capture.jpg` 和 `sim_output.jpg` 放在同一目录，在 Linux 下比较。

```sh
cmp sim_output.jpg capture.jpg
python -c "from PIL import Image; im = Image.open('capture.jpg'); im.load(); print(im.size)"
```

`cmp` 返回 0 且完整解码得到 `(1280, 720)` 时，单帧对照通过。再连续提交两张内容和时间戳不同的图，
按时间戳分别核对输出。示例程序在同一次开流中依次处理每对文件并检查序号。

```sh
build/linux/tinymjpeg-encode /dev/videoX 1280 720 95 a.yuyv a.jpg b.yuyv b.jpg
```

还需单独验证中途停流后重新启动，检查首帧可独立解码且没有上一任务的残留数据。

[Linux 驱动架构](../architecture/linux-v4l2-m2m.md) · [AXI 仿真](axi.md) · [仿真目录](README.md)
