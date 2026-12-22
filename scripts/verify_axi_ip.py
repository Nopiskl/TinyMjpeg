#!/usr/bin/env python3
"""Exercise the DMA-facing wrapper against a known core output."""
import argparse
import hashlib
import json
import shutil

from PIL import Image

from run_sim import ROOT, prepare_vectors, simulate


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sim", choices=["modelsim", "icarus"], default="modelsim")
    parser.add_argument("--language", choices=["verilog", "vhdl"], default="verilog")
    parser.add_argument("--width", choices=[16, 32, 64], type=int, nargs="+", default=[16, 32, 64])
    args = parser.parse_args()
    if args.language == "vhdl" and args.sim != "modelsim":
        parser.error("Mixed-language simulation requires ModelSim")
    report = ROOT / "verification/reports/modelsim-verilog-all.json"
    cases = json.loads(report.read_text(encoding="utf-8"))["cases"]
    golden = next(c["frames"][0] for c in cases if c["case"] == "full_q95_64x8_normal")
    wrapper = (ROOT / "fpga/files.f").read_text(encoding="utf-8").splitlines()
    prepare_vectors()
    for width in args.width:
        folder = ROOT / "build/axi-ip" / f"{args.sim}-{args.language}-{width}"
        folder.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / "build/vectors/yuyv_input.hex", folder / "yuyv_input.hex")
        bench = folder / "bench.sv"
        bench.write_text("".join(f'`include "{(ROOT / src).as_posix()}"\n' for src in
                                 [*wrapper, "fpga/tb/tb_tinymjpeg_axi.sv"]),
                         encoding="utf-8")
        for name in ("normal.jpg", "exact.jpg", "full-beat.bin", "short.bin"):
            (folder / name).unlink(missing_ok=True)
        simulate(args, folder, "tb_tinymjpeg_axi", bench, {"TEST_WIDTH": width})
        data = (folder / "normal.jpg").read_bytes()
        if hashlib.sha256(data).hexdigest() != golden["sha256"]:
            raise RuntimeError(f"{width} bits: JPEG differs from the 64x8 Q95 baseline")
        with Image.open(folder / "normal.jpg") as image:
            image.load()
        for name, size in (("exact.jpg", 861), ("full-beat.bin", 856), ("short.bin", 857)):
            if (folder / name).read_bytes() != data[:size]:
                raise RuntimeError(f"{width} bits: unexpected data in {name}")
        print(f"PASS {args.language} {width} bits: {len(data)} bytes, exact fit and overflow")


if __name__ == "__main__":
    main()
