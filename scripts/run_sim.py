#!/usr/bin/env python3
"""Run TinyMjpeg functional simulations from any working directory."""

import argparse
import contextlib
from datetime import datetime, timezone
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "model"))
from verify_rtl_sim import compare_jpegs
from verify_exif import validate_exif


def sources(language):
    manifest = ROOT / "rtl" / f"files_{language}.f"
    return [ROOT / line.strip() for line in manifest.read_text().splitlines()
            if line.strip() and not line.lstrip().startswith("#")]


def command(args, folder, name, timeout=600):
    args = [str(a) for a in args]
    args[0] = shutil.which(args[0]) or args[0]
    result = subprocess.run(args, cwd=folder, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, encoding="utf-8",
                            errors="replace", timeout=timeout)
    (folder / f"{name}.log").write_text(
        json.dumps(args) + "\n\n" + result.stdout, encoding="utf-8")
    if result.returncode:
        raise RuntimeError(f"{name} exited {result.returncode}:\n{result.stdout[-2500:]}")
    return result.stdout


def prepare_vectors():
    # Always regenerate: never accept stale fixtures from a previous model revision.
    folder = ROOT / "build"
    folder.mkdir(exist_ok=True)
    command([sys.executable, ROOT / "scripts/generate_test_vectors.py"],
            folder, "generate_vectors")


def simulate(args, folder, top, bench, defines):
    flags = [f"{key}={value}" for key, value in defines.items()]
    if args.sim == "modelsim":
        command(["vlib", "work"], folder, "vlib")
        if args.language == "vhdl":
            command(["vcom", "-93", "-work", "work", *sources("vhdl")], folder, "vcom")
            rtl = []
        else:
            rtl = sources("verilog")
        command(["vlog", "-sv", "-work", "work",
                 *["+define+" + flag for flag in flags], *rtl, bench], folder, "compile")
        (folder / "run.do").write_text(
            "onerror {quit -force -code 1}\nrun -all\nquit -force -code 0\n",
            encoding="ascii")
        output = command(["vsim", "-c", "-onfinish", "exit", "-wlf", "simulation.wlf",
                          "-l", "transcript.log", f"work.{top}", "-do", "run.do"],
                         folder, "simulation")
    else:
        command(["iverilog", "-g2012", "-s", top, "-o", "sim.vvp",
                 *["-D" + flag for flag in flags], *sources("verilog"), bench],
                folder, "compile")
        output = command(["vvp", "sim.vvp"], folder, "simulation")
    failures = ("SOME TESTS FAILED", "FAIL:", "WATCHDOG", "** Error:", "** Fatal:")
    if "ALL TESTS PASSED" not in output or any(word in output for word in failures):
        raise RuntimeError("Testbench failed or did not finish cleanly:\n" + output[-2500:])
    return output


def check_jpeg(path, reference, width, height, restart_baseline=None, exif=False):
    data = path.read_bytes()
    if not data.startswith(b"\xff\xd8") or not data.endswith(b"\xff\xd9"):
        raise RuntimeError("JPEG SOI/EOI missing")
    with Image.open(path) as actual, Image.open(reference) as expected:
        actual.load()  # Force complete entropy/pixel decoding, not just header inspection.
        expected.load()
        if actual.size != (width, height) or actual.size != expected.size:
            raise RuntimeError(f"Unexpected image dimensions: {actual.size}")
        if actual.quantization != expected.quantization:
            raise RuntimeError("Quantization tables differ from reference")
        if actual.layer != [(1, 2, 1, 0), (2, 1, 1, 1), (3, 1, 1, 1)]:
            raise RuntimeError("JPEG is not the expected YCbCr 4:2:2 format")
        pixels = actual.convert("YCbCr").tobytes()
    checks = {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
              "dimensions": [width, height], "pillow_full_decode": True,
              "quantization_tables_match": True, "sampling_422": True}
    if restart_baseline:
        if b"\xff\xdd" not in data or not any(bytes([255, 208+n]) in data for n in range(8)):
            raise RuntimeError("DRI/RST markers missing")
        with Image.open(restart_baseline) as baseline:
            baseline.load()
            if pixels != baseline.convert("YCbCr").tobytes():
                raise RuntimeError("Restart JPEG pixels differ from no-restart RTL output")
        checks["restart_matches_baseline"] = True
    else:
        capture = io.StringIO()
        with contextlib.redirect_stdout(capture):
            passed, dc, ac = compare_jpegs(str(reference), str(path), width * height // 128)
        checks.update(max_dc_difference=dc, max_ac_difference=ac, coefficient_tolerance=1)
        if not passed:
            raise RuntimeError(capture.getvalue())
    if exif:
        with contextlib.redirect_stdout(io.StringIO()):
            results = validate_exif(str(path), 72, 72, 2)
        if not results or not all(item[1] for item in results):
            raise RuntimeError(f"EXIF validation failed: {results}")
        checks["exif_valid"] = True
    return checks


def encoder_case(args, run_root, mode, quality, feature="normal", large=False):
    width, height = (1280, 720) if large else ((16, 8) if feature == "min_width" else
                                           ((64, 16) if feature == "multirow" else (64, 8)))
    tag = f"{mode}_q{quality}_{width}x{height}_{feature}"
    folder = run_root / tag
    folder.mkdir()
    result = {"case": tag, "status": "FAIL", "artifacts": tag}
    started = time.monotonic()
    print(f"RUN {tag}", flush=True)
    try:
        vectors = ROOT / "build/vectors"
        local = folder / "test_vectors"
        local.mkdir()
        for name in ("yuyv_input.hex", "rgb_input.hex", "yuyv_16x8.hex",
                     "reference_4mcu_bytes.hex"):
            shutil.copy2(vectors / name, local / name)
        defines = {"TEST_QUALITY": quality}
        if feature == "normal" and quality == 75:
            defines["VERIFY_AXI_REGS"] = 1
        if mode == "lite":
            defines.update(LITE_MODE=1, LITE_QUALITY=quality)
        reference = vectors / ("reference_4mcu.jpg" if quality == 95 else f"reference_4mcu_q{quality}.jpg")
        frames = 1
        if feature == "rgb":
            defines["RGB_INPUT"] = 1
            reference = vectors / "reference_4mcu_rgb.jpg"
        elif feature == "gaps":
            defines["RANDOM_GAPS"] = 1
        elif feature == "min_width":
            defines.update(TB_IMG_WIDTH=16, TV_HEX_FILE='"test_vectors/yuyv_16x8.hex"')
            reference = vectors / "reference_1mcu.jpg"
        elif feature == "multiframe":
            frames = 2
            defines["NUM_FRAMES"] = frames
        elif feature == "multirow":
            shutil.copy2(vectors / "yuyv_64x16.hex", local / "yuyv_64x16.hex")
            defines.update(TB_IMG_HEIGHT=16, TV_HEX_FILE='"test_vectors/yuyv_64x16.hex"')
            reference = vectors / ("reference_64x16.jpg" if quality == 95 else f"reference_64x16_q{quality}.jpg")
        elif feature == "exif":
            defines["EXIF_ENABLE"] = 1
        elif feature == "restart":
            defines["RESTART_INTERVAL"] = 1
        top = "tb_iverilog"
        if large:
            from generate_test_vectors import words_to_planes
            from jpeg_encoder import encode_jpeg_from_planes
            reference = folder / "reference.jpg"
            with (vectors / "yuyv_720p.hex").open() as src:
                words = [int(line, 16) for line in src]
            with contextlib.redirect_stdout(io.StringIO()):
                encode_jpeg_from_planes(*words_to_planes(words, width, height),
                                        quality=quality, output_path=str(reference))
            shutil.copy2(vectors / "yuyv_720p.hex", local / "yuyv_720p.hex")
            defines.update(TB_IMG_WIDTH=width, TB_IMG_HEIGHT=height,
                           TV_HEX_FILE='"test_vectors/yuyv_720p.hex"')
            if args.language == "vhdl":
                defines["VHDL_DUT"] = 1
            top = "tb_mjpegzero_enc"
        simulate(args, folder, top, ROOT / "tb" / f"{top}.sv", defines)
        baseline = (run_root / f"{mode}_q95_64x8_normal/frame_0.jpg") if feature == "restart" else None
        outputs = [folder / "sim_output.jpg"] if large else [folder / f"frame_{i}.jpg" for i in range(frames)]
        result["frames"] = [check_jpeg(p, reference, width, height, baseline, feature == "exif") for p in outputs]
        result["status"] = "PASS"
    except Exception as exc:
        result["error"] = str(exc)
    result["seconds"] = round(time.monotonic() - started, 3)
    (folder / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{result['status']} {tag}" + (": " + result["error"] if "error" in result else ""), flush=True)
    return result


def unit_case(args, run_root, top):
    folder = run_root / top
    folder.mkdir()
    result = {"case": top, "status": "FAIL", "artifacts": top}
    try:
        simulate(args, folder, top, ROOT / "tb/unit" / f"{top}.sv", {})
        result["status"] = "PASS"
    except Exception as exc:
        result["error"] = str(exc)
    (folder / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{result['status']} {top}" + (": " + result["error"] if "error" in result else ""), flush=True)
    return result


def stream_case(args, run_root, tag, options):
    folder = run_root / tag
    folder.mkdir()
    backend = "iverilog" if args.sim == "icarus" else "modelsim-" + args.language
    result = {"case": tag, "status": "FAIL", "artifacts": tag, "options": options}
    try:
        command([sys.executable, ROOT / "scripts/verify_stream.py", "--sim", backend,
                 "--build-dir", folder / "run", *options], folder, "stream")
        result["frames"] = []
        for p in sorted((folder / "run").glob("sim_output_f*.jpg")):
            data = p.read_bytes()
            result["frames"].append({"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()})
        result["status"] = "PASS"
    except Exception as exc:
        result["error"] = str(exc)
    (folder / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{result['status']} {tag}" + (": " + result["error"] if "error" in result else ""), flush=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sim", choices=["modelsim", "icarus"], default="modelsim")
    parser.add_argument("--language", choices=["verilog", "vhdl"], default="verilog")
    parser.add_argument("--suite", choices=["smoke", "regression", "unit", "stream", "axi", "precision", "720p", "all"], default="smoke",
                        help="all = regression + unit + stream + axi + precision; 720p runs separately")
    args = parser.parse_args()
    if args.sim == "icarus" and args.language == "vhdl":
        parser.error("Icarus supports Verilog only; use ModelSim or tb/cocotb/test_runner.py for VHDL")
    required = ["vlib", "vlog", "vsim"] if args.sim == "modelsim" else ["iverilog", "vvp"]
    if args.language == "vhdl":
        required.append("vcom")
    missing = [name for name in required if not shutil.which(name)]
    if missing:
        parser.error("Required simulator tools are not on PATH: " + ", ".join(missing))
    os.environ["PYTHONIOENCODING"] = "utf-8"
    run_root = ROOT / "build" / args.sim / args.language / datetime.now().strftime("%Y%m%d_%H%M%S_%f")
    run_root.mkdir(parents=True)
    report = {"project": "TinyMjpeg", "simulator": args.sim, "language": args.language,
              "suite": args.suite, "started_utc": datetime.now(timezone.utc).isoformat(), "cases": []}
    version_args = ["vsim", "-version"] if args.sim == "modelsim" else ["iverilog", "-V"]
    report["tool_version"] = command(version_args, run_root, "tool_version").splitlines()[0]
    report["rtl_sha256"] = {p.relative_to(ROOT).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                            for p in sources(args.language)}

    def record(result):
        report["cases"].append(result)
        report["passed"] = sum(c["status"] == "PASS" for c in report["cases"])
        report["failed"] = len(report["cases"]) - report["passed"]
        (run_root / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if args.suite not in ("unit", "stream", "axi"):
        prepare_vectors()
    if args.suite in ("smoke", "regression", "all"):
        for mode in ("full", "lite"):
            for q in (50, 75, 95):
                record(encoder_case(args, run_root, mode, q))
    if args.suite in ("regression", "all"):
        for mode in ("full", "lite"):
            for feature in ("rgb", "gaps", "min_width", "multiframe", "multirow", "exif", "restart"):
                record(encoder_case(args, run_root, mode, 75 if feature == "multirow" else 95, feature))
    if args.suite in ("precision", "all"):
        for mode in ("full", "lite"):
            record(encoder_case(args, run_root, mode, 100))
            record(encoder_case(args, run_root, mode, 95, "multirow"))
    if args.suite == "720p":
        for mode in ("full", "lite"):
            record(encoder_case(args, run_root, mode, 95, large=True))
    if args.suite in ("unit", "all"):
        for top in ("tb_packer_backpressure", "tb_packer_restart"):
            record(unit_case(args, run_root, top))
    if args.suite in ("stream", "all"):
        for tag, options in [
            ("stream_dimensions", ["--dims", "128x24,64x8,256x16", "--dims-early", "--rgb", "--exif"]),
            ("stream_control", ["--quality2", "50", "--toggle-enable", "--restart", "2", "--gaps"]),
            ("stream_lite", ["--lite", "--quality", "100", "--width", "64", "--height", "8",
                             "--frames", "2", "--huff-banks", "2"]),
            ("stream_wide", ["--width", "4096", "--height", "8", "--frames", "1"]),
        ]:
            record(stream_case(args, run_root, tag, options))
    if args.suite in ("axi", "all"):
        record(unit_case(args, run_root, "tb_axis_frame_adapter"))
        for mode in ("full", "lite"):
            options = ["--dma-input", "--output-stalls", "--dims", "128x24,64x8,256x16",
                       "--dims-early", "--quality", "95", "--gaps", "--restart", "2"]
            options += (["--quality2", "50", "--exif"] if mode == "full" else
                        ["--lite", "--huff-banks", "2"])
            record(stream_case(args, run_root, f"axi_{mode}", options))
    print(f"RESULT: {report['passed']}/{len(report['cases'])} passed; {run_root / 'report.json'}")
    return 1 if report["failed"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
