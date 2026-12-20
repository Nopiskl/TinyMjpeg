#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Commons Clause v1.0 applies — commercial use requires written permission. Contact: hello@bard0.com
# Copyright (c) 2026 Leonardo Capossio — bard0 design
#
"""
measure_throughput.py — encoder throughput on a synthetic image (Icarus or ModelSim).

Encodes 1280x8 strips cut from the 720p YUYV vector (build/vectors/
yuyv_720p.hex) with tb/tb_iverilog.sv built with +PERF, and reports:

  cycles/block   encode window (first block issued -> last EOB) / blocks
  720p fps       projected at 150 MHz: 150e6 / (cycles/block * 28800 blocks)
  ring full      % of cycles the Huffman input ring was full (Huffman-bound)
  packer stall   % of cycles a Huffman code waited on the bitstream packer
  Huffman ctl    % of cycles per controller state (idle / AC / EOB / drain)

Each run's JPEG is kept as build/perf/out_q<Q>_r<row>.jpg so RTL changes that
must be bit-exact can be diffed against a baseline (--compare DIR).

Usage:
    python scripts/measure_throughput.py                  # Q 50/75/95, rows 0/360
    python scripts/measure_throughput.py --quality 95 --rows 0 200 400
    python scripts/measure_throughput.py --compare build/perf_baseline
    python scripts/measure_throughput.py --min-fps 60     # exit 1 below this
"""

import argparse
import filecmp
import os
import re
import shutil
from pathlib import Path
import tempfile
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJ_DIR = os.path.dirname(SCRIPT_DIR)
# TinyMjpeg uses the same offline stimulus and simulators as the functional suite.
from run_sim import simulate, prepare_vectors

TV_720P = os.path.join(PROJ_DIR, 'build', 'vectors', 'yuyv_720p.hex')
BUILD = os.path.join(PROJ_DIR, 'build', 'perf')
W, H_FULL, CLK_HZ, BLOCKS_720P = 1280, 720, 150e6, 1280 * 720 // 32

# Huffman controller states (huffman_encoder.v ctl): report groups
GROUPS = [('idle', [0]), ('issue ac', [1]), ('issue eob', [2]), ('drain', [3])]


def cut_strip(row, path):
    with open(TV_720P) as f:
        words = f.read().split()
    if len(words) != W * H_FULL:
        sys.exit(f'ERROR: {TV_720P} has {len(words)} words, expected {W * H_FULL}')
    with open(path, 'w') as f:
        f.write('\n'.join(words[row * W:(row + 8) * W]) + '\n')


def run_case(args, quality, row):
    lite = args.lite
    tag = f'q{quality}_r{row}' + ('_lite' if lite else '')
    os.makedirs(BUILD, exist_ok=True)
    run_dir = tempfile.mkdtemp(prefix=tag + '_', dir=BUILD)
    hex_path = os.path.join(run_dir, 'strip.hex')
    cut_strip(row, hex_path)
    defines = {'PERF': 1, 'TB_IMG_WIDTH': W, 'TEST_QUALITY': quality,
               'TV_HEX_FILE': '"strip.hex"'}
    if lite:
        defines['LITE_MODE'] = 1
        defines['LITE_QUALITY'] = quality
    output = simulate(args, Path(run_dir), 'tb_iverilog',
                      Path(PROJ_DIR) / 'tb/tb_iverilog.sv', defines)
    out_jpg = os.path.join(run_dir, 'sim_output.jpg')
    m = re.search(r'PERF blocks=(\d+) cycles=(\d+) ring_full=(\d+) '
                  r'packer_stall=(\d+) ibuf_idle=(\d+)', output)
    s = re.search(r'PERF states((?: \d+)+)', output)
    if not m or not s or not os.path.exists(out_jpg):
        print(output[-3000:])
        sys.exit(f'ERROR: no PERF result for {tag}')
    blocks, cycles, ring, stall, idle = map(int, m.groups())
    states = list(map(int, s.group(1).split()))
    kept = os.path.join(BUILD, f'out_{tag}.jpg')
    shutil.copyfile(out_jpg, kept)
    return dict(tag=tag, blocks=blocks, cycles=cycles, ring=ring, stall=stall,
                idle=idle, states=states, jpg=kept,
                size=os.path.getsize(out_jpg))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--sim', choices=['icarus', 'modelsim'], default='icarus')
    ap.set_defaults(language='verilog')
    ap.add_argument('--quality', type=int, nargs='+', default=[50, 75, 95])
    ap.add_argument('--rows', type=int, nargs='+', default=[0, 360],
                    help='strip start rows in the 720p image (multiple of 8)')
    ap.add_argument('--lite', action='store_true')
    ap.add_argument('--compare', metavar='DIR',
                    help='directory of out_*.jpg from a baseline run; '
                         'fail if any output differs')
    ap.add_argument('--min-fps', type=float, default=None,
                    help='exit 1 if any case projects below this 720p fps')
    args = ap.parse_args()

    if any(not 1 <= q <= 100 for q in args.quality):
        ap.error('expected quality 1..100')
    prepare_vectors()
    for row in args.rows:
        if row % 8 or not 0 <= row <= H_FULL - 8:
            sys.exit(f'ERROR: row {row} must be a multiple of 8 in 0..{H_FULL - 8}')

    results = [run_case(args, q, row)
               for q in args.quality for row in args.rows]

    print()
    hdr = (f'{"case":<14}{"bytes":>7}{"cyc/blk":>9}{"720p fps":>10}'
           f'{"ring full":>11}{"pk stall":>10}  Huffman ctl % '
           + ' / '.join(g for g, _ in GROUPS))
    print(hdr)
    print('-' * len(hdr))
    ok = True
    for r in results:
        cpb = r['cycles'] / r['blocks']
        fps = CLK_HZ / (cpb * BLOCKS_720P)
        groups = ' / '.join(f'{100 * sum(r["states"][i] for i in idx) / r["cycles"]:.0f}'
                            for _, idx in GROUPS)
        print(f'{r["tag"]:<14}{r["size"]:>7}{cpb:>9.1f}{fps:>10.1f}'
              f'{100 * r["ring"] / r["cycles"]:>10.0f}%{100 * r["stall"] / r["cycles"]:>9.0f}%'
              f'  {groups}')
        if args.min_fps is not None and fps < args.min_fps:
            print(f'  FAIL: {fps:.1f} fps < --min-fps {args.min_fps}')
            ok = False

    if args.compare:
        for r in results:
            base = os.path.join(args.compare, os.path.basename(r['jpg']))
            if not os.path.exists(base):
                print(f'  compare: no baseline {base}')
                ok = False
            elif not filecmp.cmp(base, r['jpg'], shallow=False):
                print(f'  FAIL: {os.path.basename(r["jpg"])} differs from baseline')
                ok = False
            else:
                print(f'  bit-exact vs baseline: {os.path.basename(r["jpg"])}')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
