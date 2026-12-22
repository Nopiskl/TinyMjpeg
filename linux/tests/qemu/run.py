#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the actual V4L2 driver with a guest DMA provider and host RTL simulation."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import mmap
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
OUT = ROOT / "build/linux/qemu"
DRIVER = ROOT / "linux/drivers/media/platform/tinymjpeg"
MODULES = ("mc", "videodev", "videobuf2-common", "videobuf2-memops",
           "videobuf2-v4l2", "videobuf2-dma-contig", "v4l2-mem2mem")


def run(*cmd, cwd=ROOT, **kwargs):
    return subprocess.run(cmd, cwd=cwd, check=True, **kwargs)


def simulate(raw, quality, capacity):
    if len(raw) != 1024 or not 1 <= quality <= 100 or not 4096 <= capacity <= 16384:
        raise ValueError("Unexpected DMA request")
    words = struct.unpack("<512H", raw)
    (OUT / "yuyv_input.hex").write_text("".join(f"{x:04x}\n" for x in words))
    jpeg = OUT / "capture.jpg"
    jpeg.unlink(missing_ok=True)
    proc = run("vvp", "encoder.vvp", f"+guest_quality={quality}",
               f"+guest_limit={capacity}", cwd=OUT, stdout=subprocess.PIPE,
               stderr=subprocess.STDOUT, timeout=5)
    data = jpeg.read_bytes()
    if (f"GUEST FRAME OK {len(data)}".encode() not in proc.stdout or
            not data.startswith(b"\xff\xd8") or not data.endswith(b"\xff\xd9") or
            len(data) > capacity):
        raise RuntimeError(proc.stdout.decode(errors="replace"))
    return data


def build_hd(work):
    obj = work / "verilator"
    obj.mkdir()
    files = []
    for manifest in ("rtl/files_verilog.f", "fpga/files.f"):
        for entry in (ROOT / manifest).read_text().splitlines():
            if entry.strip() and not entry.lstrip().startswith("#"):
                files.append(ROOT / entry.strip())
    # Old Verilator rejects newer lint directive names even in comments.
    # Only remove unsupported diagnostic annotations in the private copy.
    rtl = "\n".join(p.read_text() for p in files)
    rtl = re.sub(r"/\* *verilator lint_(on|off) (UNUSEDSIGNAL|WIDTHEXPAND|WIDTHTRUNC) *\*/",
                 "", rtl)
    (obj / "encoder.sv").write_text(rtl)
    with (OUT / "verilator.log").open("wb") as log:
        run("verilator", "--cc", "--top-module", "tinymjpeg_axi", "--Mdir", obj,
            "-Wno-fatal", obj / "encoder.sv", "--exe", HERE / "encoder.cpp",
            stdout=log, stderr=subprocess.STDOUT)
        run("make", "-C", obj, "-f", "Vtinymjpeg_axi.mk", "-j4",
            stdout=log, stderr=subprocess.STDOUT)
    return obj / "Vtinymjpeg_axi"


def hd_fixture(root, vector):
    case = "full_q95_1280x720_normal"
    cases = json.loads((ROOT / "verification/reports/modelsim-verilog-720p.json").read_text())["cases"]
    digest = next(c["frames"][0]["sha256"] for c in cases if c["case"] == case)
    raw = b"".join(int(s, 16).to_bytes(2, "little") for s in vector.read_text().split())
    if len(raw) != 1280 * 720 * 2:
        raise ValueError("Expected exactly one 720p YUYV input")
    (root / "hd.yuyv").write_bytes(raw)
    (root / "hd.sha256").write_text(f"{digest}  /hd.jpg\n")


def compile_tests(args, root):
    # Keep the production module unchanged and build the fixture separately.
    run("make", "-C", "linux", "module", f"KDIR={args.kdir}")
    shutil.copyfile(OUT.parent / "module/tinymjpeg.ko", root / "tinymjpeg.ko")
    mod = OUT / "module"
    mod.mkdir(exist_ok=True)
    for path in (HERE / "Makefile", HERE / "tmj_sim.c", HERE / "modes.h",
                 DRIVER / "tinymjpeg.h"):
        shutil.copyfile(path, mod / path.name)
    run("make", "-C", args.kdir, f"M={mod}", "W=1", "modules")
    shutil.copyfile(mod / "tmj_sim.ko", root / "tmj_sim.ko")
    for src, name in ((ROOT / "linux/tools/tinymjpeg-encode.c", "encode"),
                      (HERE / "test-v4l2.c", "test-v4l2")):
        run("cc", "-O2", "-static", "-Wall", "-Wextra", "-Werror",
            "-I", DRIVER, src, "-o", root / name)
    run("iverilog", "-g2012", "-DTEST_WIDTH=64", "-s", "tb_tinymjpeg_axi",
        "-o", OUT / "encoder.vvp", "-f", "rtl/files_verilog.f",
        "-f", "fpga/files.f", "fpga/tb/tb_tinymjpeg_axi.sv")


def fixtures(root, vector):
    raw = b"".join(int(s, 16).to_bytes(2, "little") for s in vector.read_text().split())
    other = bytes((64, 128, 64, 128)) * 256
    (root / "input.yuyv").write_bytes(raw)
    (root / "other.yuyv").write_bytes(other)
    cases = json.loads((ROOT / "verification/reports/modelsim-verilog-all.json").read_text())["cases"]
    for quality, name in ((95, "reference"), (50, "q50")):
        data = simulate(raw, quality, 5120)
        golden = next(c["frames"][0] for c in cases
                      if c["case"] == f"full_q{quality}_64x8_normal")
        if hashlib.sha256(data).hexdigest() != golden["sha256"]:
            raise RuntimeError(f"RTL Q{quality} differs from the archived baseline")
        (root / (name + ".jpg")).write_bytes(data)
    different = simulate(other, 95, 5120)
    if different == (root / "reference.jpg").read_bytes():
        raise RuntimeError("The two images must produce different data")
    (root / "other.jpg").write_bytes(different)


def install_compliance(root):
    binary = shutil.which("v4l2-compliance")
    if not binary:
        raise FileNotFoundError("Install v4l-utils or omit --compliance")
    shutil.copy(binary, root / "bin/v4l2-compliance")
    libs = run("ldd", binary, stdout=subprocess.PIPE, text=True).stdout
    for path in re.findall(r"(?:=> |^\s*)(/\S+) \(", libs, re.M):
        src = Path(path)
        # Ubuntu's dynamic loader resides under /lib64. Dependent libraries
        # go in /lib even if the build machine uses a private tool prefix.
        target = root / (path[1:] if src.name.startswith("ld-linux") else "lib/" + src.name)
        target.parent.mkdir(exist_ok=True, parents=True)
        shutil.copy(src, target)


def initrd(args, root):
    for folder in ("bin", "dev", "sys", "proc"):
        (root / folder).mkdir()
    shutil.copy(args.busybox, root / "bin/busybox")
    if args.compliance:
        install_compliance(root)
    shutil.copyfile(HERE / "init", root / "init")
    (root / "init").chmod(0o755)
    available = {p.stem: p for p in args.modules.rglob("*.ko") if p.stem in MODULES}
    for name in MODULES:
        src = available.get(name)
        if src is None:
            raise FileNotFoundError(f"Missing uncompressed {name}.ko under {args.modules}")
        shutil.copyfile(src, root / src.name)
    paths = [str(p.relative_to(root)) for p in root.rglob("*")]
    with (OUT / "initramfs.cpio").open("wb") as dest:
        run("cpio", "-o", "-H", "newc", "--owner=0:0", cwd=root,
            input=("\n".join(sorted(paths)) + "\n").encode(), stdout=dest)


def boot(args, work, hd):
    # The guest only sees a private 4 MiB BAR. No disk or network is attached.
    shared = work / "bar"
    shared.write_bytes(bytes(4 << 20))
    log = OUT / "guest.log"
    cmd = ["qemu-system-x86_64", "-m", "512", "-smp", "2", "-cpu", "max",
           "-nodefaults", "-no-reboot", "-display", "none", "-serial", "stdio",
           "-nic", "none", "-kernel", args.kernel, "-initrd", OUT / "initramfs.cpio",
           "-object", f"memory-backend-file,id=tmj,size=4M,mem-path={shared},share=on",
           "-device", "ivshmem-plain,memdev=tmj", "-append",
           "console=ttyS0 panic=1 oops=panic panic_on_warn=1 iommu=off loglevel=6"]
    if args.bios_dir:
        cmd.extend(["-L", args.bios_dir])
    records = []
    with shared.open("r+b") as fd, mmap.mmap(fd.fileno(), 0) as buf, log.open("wb") as out:
        struct.pack_into("<I", buf, 0x40, 0x54455354)
        deadline = time.monotonic() + 90
        with subprocess.Popen(cmd, stdout=out, stderr=subprocess.STDOUT) as guest:
            try:
                while guest.poll() is None:
                    if time.monotonic() >= deadline:
                        raise TimeoutError(f"Guest did not exit, see {log}")
                    request, response = struct.unpack_from("<II", buf, 0x44)
                    if request == response:
                        time.sleep(0.002)
                        continue
                    quality = struct.unpack_from("<I", buf, 0x0c)[0]
                    limit = struct.unpack_from("<I", buf, 0x24)[0]
                    width, height = struct.unpack_from("<HH", buf, 0x18)
                    raw = buf[0x1000:0x1000 + 2 * width * height]
                    if (width, height) == (64, 8):
                        data = simulate(raw, quality, limit)
                    elif hd and (width, height) == (1280, 720):
                        data = run(hd, str(width), str(height), str(quality), str(limit),
                                   input=raw, stdout=subprocess.PIPE, timeout=6).stdout
                        (OUT / "720p.jpg").write_bytes(data)
                    else:
                        raise ValueError(f"Unexpected geometry {width}x{height}")
                    buf[0x200000:0x200000+len(data)] = data
                    struct.pack_into("<I", buf, 0x4c, len(data))
                    struct.pack_into("<I", buf, 0x48, request)
                    records.append(dict(job=request, width=width, height=height,
                                        quality=quality, capacity=limit,
                                        bytes=len(data), sha256=hashlib.sha256(data).hexdigest()))
            finally:
                if guest.poll() is None:
                    guest.kill()
    text = log.read_text(errors="replace")
    print(text[-2200:])
    if (guest.returncode or "TINY_MJPEG_GUEST_PASS" not in text or
            re.search(r"BUG:|WARNING:|Oops:|Kernel panic|GUEST FAILED", text)):
        raise RuntimeError(f"Guest verification failed, see {log}")
    if args.compliance and not re.search(r"Total for .*Failed: 0, Warnings: 0", text):
        raise RuntimeError(f"Check v4l2-compliance results in {log}")
    if hd and ("PASS 1280x720 Q95" not in text or
               not any(r["width"] == 1280 and r["quality"] == 95 for r in records)):
        raise RuntimeError("720p case did not run")
    return records, text


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("kernel", "kdir", "modules"):
        parser.add_argument("--" + key, type=Path, required=True)
    parser.add_argument("--bios-dir", type=Path)
    parser.add_argument("--compliance", action="store_true")
    parser.add_argument("--hd", action="store_true",
                        help="also verify the 1280x720 Q95 vector using Verilator")
    parser.add_argument("--busybox", type=Path, default=shutil.which("busybox"))
    parser.add_argument("--vector", type=Path, default=ROOT / "build/vectors/yuyv_input.hex")
    args = parser.parse_args()
    if not args.busybox:
        parser.error("provide a static BusyBox binary with --busybox")
    if not args.vector.is_file():
        parser.error("generate the input vector with scripts/generate_test_vectors.py")
    OUT.mkdir(parents=True, exist_ok=True)
    report = OUT / "report.json"
    report.unlink(missing_ok=True)
    (OUT / "720p.jpg").unlink(missing_ok=True)
    with tempfile.TemporaryDirectory(prefix="tmj-") as path:
        work = Path(path)
        root = work / "root"
        root.mkdir()
        compile_tests(args, root)
        fixtures(root, args.vector)
        hd = build_hd(work) if args.hd else None
        if hd:
            hd_fixture(root, args.vector.with_name("yuyv_720p.hex"))
        initrd(args, root)
        records, text = boot(args, work, hd)
    checks = re.findall(r"^PASS .+$", text, re.M)
    if not any(line.startswith("PASS DMA checks") for line in checks):
        raise RuntimeError("Missing guest test results")
    results = {
        "project": "TinyMjpeg",
        "completed_utc": datetime.now(timezone.utc).isoformat(),
        "kernel": args.kernel.name,
        "transport": "QEMU ivshmem, simulated DMAengine provider",
        "driver_sha256": hashlib.sha256((DRIVER / "tinymjpeg.c").read_bytes()).hexdigest(),
        "compliance": re.findall(r"^Total for .*", text, re.M),
        "checks": checks,
        "rtl": records,
    }
    report.write_text(json.dumps(results, indent=2) + "\n")
    print(f"PASS, {len(records)} RTL transfers, see {report}")


if __name__ == "__main__":
    main()
