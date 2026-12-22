#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Commons Clause v1.0 applies — commercial use requires written permission. Contact: hello@bard0.com
# Copyright (c) 2026 Leonardo Capossio — bard0 design
#
"""
Back-to-back multi-frame stream verification (Verilog and VHDL).

Feeds N *different* frames (multi-row crops of the test image) into the
encoder back to back — the next frame's start-of-frame arrives right after
the previous frame's last pixel, while that frame is still being encoded —
and checks every JPEG independently:

  * structure : SOI/EOI, SOF0 dimensions, DRI value
  * headers   : DQT and DHT segments byte-identical to the Python reference
                encoder at the quality that frame must use
  * scan      : restart-aware entropy decode (RSTn sequence checked mod 8,
                DC predictors reset per interval), every coefficient equal
                to the fixed-point model and, by default, within +/-1 of
                the floating-point reference
  * libjpeg   : Pillow decodes the frame

Optional stress knobs:
  --quality2 Q   write QUALITY=Q halfway through frame 0's input. Frame 0 must
                 keep --quality (per-frame latch); later frames use Q clamped
                 to 1..100 (full mode; lite ignores the write)
  --toggle-enable  clear CTRL.enable for 3000 cycles mid-frame 0 (the input
                 must stall, not drop pixels)
  --restart N    restart interval in MCUs (use enough MCUs to wrap RST7->RST0)
  --gaps         random input valid gaps
  --output-stalls  stall header, scan and EOI, compare with an always-ready run
                   (SystemVerilog bench on Icarus or ModelSim)
  --dma-input    supply one YUYV packet per frame, compare with video input
  --huff-banks N HUFF_BANKS=2/4/8 (default 4, the core default)
  --rgb          RGB_INPUT=1 (24-bit RGB stream through rgb_to_ycbcr)
  --exif         EXIF_ENABLE=1 (every frame must carry the APP1/Exif segment)
  --coeff-check fixed  require exact fixed-point results, report float error
                 separately (useful for dense Q100 images)
  --dims WxH,... runtime frame size: frame k is dims[k % len] (written to
                 FRAME_DIM before its first pixel, while the previous frame is
                 still encoding); the encoder is built with IMG = --width x
                 --height and MAX = the largest size (or --max-width/--max-height).
                 Also checks CAPS and the FRAME_DIM write sanitizing
  --dims-early   with --dims: write frame k+1's size right after frame k's SOF
                 pixel is accepted (frame k must keep the size latched at it)

Simulator (--sim):
  iverilog        tb/tb_iverilog.sv STREAM mode (default)
  modelsim-verilog or modelsim-vhdl  same STREAM bench on ModelSim
  cocotb-verilog  tb/cocotb/test_stream.py on Icarus
  cocotb-vhdl     tb/cocotb/test_stream.py on GHDL (the VHDL port)
  --xcheck        also run the iverilog testbench and require every frame to be
                  byte-identical (use with cocotb-vhdl: VHDL vs Verilog)

Examples:
  python scripts/verify_stream.py                          # 128x24, 3 frames
  python scripts/verify_stream.py --quality2 120 --restart 2
  python scripts/verify_stream.py --lite --toggle-enable --huff-banks 2
  python scripts/verify_stream.py --width 4096 --height 8 --frames 1
  python scripts/verify_stream.py --sim cocotb-vhdl --xcheck --restart 3 --gaps
  python scripts/verify_stream.py --dims 128x24,64x8,256x16 --frames 4
"""

import argparse
import os
import shutil
from pathlib import Path
from types import SimpleNamespace
import tempfile
import sys

import numpy as np

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJ_DIR = os.path.dirname(SCRIPT_DIR)
# TinyMjpeg uses the project manifests, local stimulus and simulation backends.
SIM_DIR = os.path.join(PROJ_DIR, 'tb')
BUILD_ROOT = os.path.join(PROJ_DIR, 'build', 'sim_stream')
from generate_test_vectors import source_image, words_to_planes
from run_sim import simulate, sources
from jpeg_common import (DCT_MATRIX, ZIGZAG_ORDER, STD_QUANT_TABLE_LUMA,
                         STD_QUANT_TABLE_CHROMA, scale_quant_table)
from jpeg_encoder import encode_jpeg_from_planes  # noqa: E402
from yuyv_convert import rgb_array_to_yuyv_words, rtl_rgb_to_ycbcr_planes  # noqa: E402


def fixed_coefficients(planes, quality):
    """Independent matrix model of the two rounded DCT passes and quantizer."""
    y, cb, cr = planes
    height = y.shape[0]

    # Arrange each MCU in JPEG scan order, Y-left, Y-right, Cb, Cr.
    def blocks(plane):
        return plane.reshape(height // 8, 8, -1, 8).transpose(0, 2, 1, 3)

    luma = blocks(y)
    samples = np.stack((luma[:, 0::2], luma[:, 1::2], blocks(cb), blocks(cr)), axis=2)
    samples = samples.reshape(-1, 4, 8, 8).astype(np.int64) - 128
    matrix = np.rint(DCT_MATRIX * 4096).astype(np.int64)
    rows = (samples @ matrix.T + 2048) >> 12
    dct = (matrix @ rows + 2048) >> 12

    # Use absolute magnitudes and restore the sign after rounding. The
    # 16-bit reciprocal of a unit quantization step saturates at 65535.
    yq = scale_quant_table(STD_QUANT_TABLE_LUMA, quality)
    cq = scale_quant_table(STD_QUANT_TABLE_CHROMA, quality)
    steps = np.stack((yq, yq, cq, cq)).astype(np.int64)
    reciprocal = np.minimum((65536 + steps // 2) // steps, 65535)
    quantized = np.sign(dct) * ((np.abs(dct) * reciprocal + 32768) >> 16)
    return quantized.reshape(-1, 64)[:, ZIGZAG_ORDER]


def make_frames(img, dims):
    """One different crop per (width, height) in dims (tiled if the source is
    too small)."""
    h_img, w_img = img.shape[:2]
    frames = []
    for k, (width, height) in enumerate(dims):
        reps_x = -(-width // w_img) + 1
        reps_y = -(-height // h_img) + 1
        big = np.tile(img, (reps_y, reps_x, 1))
        oy = (k * 37 * 8) % (big.shape[0] - height + 1)
        ox = (k * 53 * 16) % (big.shape[1] - width + 1)
        oy -= oy % 8
        ox -= ox % 16
        crop = big[oy:oy + height, ox:ox + width, :].copy()
        if k % 2 == 1:
            crop = 255 - crop          # make consecutive frames clearly different
        frames.append(crop)
    return frames


# ---------------------------------------------------------------------------
# JPEG parsing / restart-aware decoding
# ---------------------------------------------------------------------------
class JpegError(Exception):
    pass


def parse_segments(data):
    """Return (segments, scan_start). segments: list of (marker, payload)."""
    if data[:2] != b'\xff\xd8':
        raise JpegError('missing SOI')
    i = 2
    segs = []
    while i < len(data):
        if data[i] != 0xFF:
            raise JpegError(f'expected marker at {i}')
        m = data[i + 1]
        ln = (data[i + 2] << 8) | data[i + 3]
        payload = data[i + 4:i + 2 + ln]
        segs.append((m, payload))
        i += 2 + ln
        if m == 0xDA:
            return segs, i
    raise JpegError('SOS not found')


def build_tables(dht_payloads):
    tables = {}
    for p in dht_payloads:
        j = 0
        while j < len(p):
            tc_th = p[j]
            bits = list(p[j + 1:j + 17])
            nvals = sum(bits)
            vals = list(p[j + 17:j + 17 + nvals])
            j += 17 + nvals
            t = {}
            code = 0
            vi = 0
            for ln in range(1, 17):
                for _ in range(bits[ln - 1]):
                    t[(ln, code)] = vals[vi]
                    code += 1
                    vi += 1
                code <<= 1
            tables[tc_th] = t
    return tables


class BitReader:
    def __init__(self, data, pos):
        self.data = data
        self.pos = pos
        self.cur = 0
        self.left = 0

    def bit(self):
        if self.left == 0:
            b = self.data[self.pos]
            if b == 0xFF:
                nxt = self.data[self.pos + 1]
                if nxt != 0x00:
                    raise JpegError(f'unexpected marker FF{nxt:02X} inside entropy data')
                self.pos += 2
            else:
                self.pos += 1
            self.cur = b
            self.left = 8
        self.left -= 1
        return (self.cur >> self.left) & 1

    def bits(self, n):
        v = 0
        for _ in range(n):
            v = (v << 1) | self.bit()
        return v

    def huff(self, table):
        code = 0
        for ln in range(1, 17):
            code = (code << 1) | self.bit()
            if (ln, code) in table:
                return table[(ln, code)]
        raise JpegError('bad Huffman code')

    def align_and_marker(self):
        """Drop pad bits (must be 1s), then read a marker; return its code."""
        if self.left:
            pad = self.cur & ((1 << self.left) - 1)
            if pad != (1 << self.left) - 1:
                raise JpegError('restart pad bits are not all 1s')
            self.left = 0
        if self.data[self.pos] != 0xFF:
            raise JpegError(f'expected marker at byte {self.pos}')
        m = self.data[self.pos + 1]
        self.pos += 2
        return m


def extend(v, cat):
    if cat == 0:
        return 0
    return v if v >= (1 << (cat - 1)) else v - (1 << cat) + 1


def decode(data):
    """Decode a 4:2:2 baseline JPEG. Returns dict with header info + blocks."""
    segs, pos = parse_segments(data)
    info = {'dqt': b'', 'dht': b'', 'dri': 0, 'w': None, 'h': None, 'exif': False}
    dht = []
    for m, p in segs:
        if m == 0xDB:
            info['dqt'] += bytes(p)
        elif m == 0xC4:
            info['dht'] += bytes(p)
            dht.append(p)
        elif m == 0xC0:
            info['h'] = (p[1] << 8) | p[2]
            info['w'] = (p[3] << 8) | p[4]
        elif m == 0xDD:
            info['dri'] = (p[0] << 8) | p[1]
        elif m == 0xE1 and bytes(p[:6]) == b'Exif\x00\x00':
            info['exif'] = True
    t = build_tables(dht)
    dc_l, ac_l, dc_c, ac_c = t[0x00], t[0x10], t[0x01], t[0x11]
    n_mcus = (info['w'] // 16) * (info['h'] // 8)
    br = BitReader(data, pos)
    blocks = []
    pred = [0, 0, 0]
    rst_seq = 0
    rst_count = 0
    for mcu in range(n_mcus):
        if info['dri'] and mcu and mcu % info['dri'] == 0:
            m = br.align_and_marker()
            if m != 0xD0 + (rst_seq % 8):
                raise JpegError(f'MCU {mcu}: expected RST{rst_seq % 8}, got FF{m:02X}')
            rst_seq += 1
            rst_count += 1
            pred = [0, 0, 0]
        for comp in (0, 0, 1, 2):
            luma = comp == 0
            cat = br.huff(dc_l if luma else dc_c)
            pred[comp] += extend(br.bits(cat), cat)
            ac = [0] * 63
            k = 0
            while k < 63:
                sym = br.huff(ac_l if luma else ac_c)
                if sym == 0x00:
                    break
                if sym == 0xF0:
                    k += 16
                    continue
                k += sym >> 4
                if k >= 63:
                    raise JpegError('AC index overflow')
                ac[k] = extend(br.bits(sym & 15), sym & 15)
                k += 1
            blocks.append((pred[comp], ac))
    if br.align_and_marker() != 0xD9:
        raise JpegError('scan not followed by EOI')
    if br.pos != len(data):
        raise JpegError(f'{len(data) - br.pos} trailing bytes after EOI')
    info['blocks'] = blocks
    info['rst_count'] = rst_count
    return info


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------
def run_sv(args, build, backend, *, output_stalls=False, dma_input=False):
    """Run the same streaming bench with Icarus or ModelSim."""
    defines = {
        'STREAM': 1, 'NUM_FRAMES': args.frames,
        'TB_IMG_WIDTH': args.width, 'TB_IMG_HEIGHT': args.height,
        'TV_HEX_FILE': '"test_vectors/stream.hex"',
        'TEST_QUALITY': args.quality, 'HUFF_BANKS': args.huff_banks,
    }
    if args.lite:
        defines['LITE_MODE'] = 1
        defines['LITE_QUALITY'] = args.quality
    if args.quality2 is not None:
        defines['QUALITY_2'] = args.quality2
    if args.restart:
        defines['RESTART_INTERVAL'] = args.restart
    if args.gaps:
        defines['RANDOM_GAPS'] = 1
    if output_stalls:
        defines['OUTPUT_STALLS'] = 1
    if dma_input:
        defines['DMA_INPUT'] = 1
    if args.toggle_enable:
        defines['TOGGLE_ENABLE'] = 1
    if args.rgb:
        defines['RGB_INPUT'] = 1
    if args.exif:
        defines['EXIF_ENABLE'] = 1
    if args.dims:
        defines['FRAME_DIMS'] = 1
        defines['DIMS_HEX'] = '"test_vectors/dims.hex"'
        defines['TB_NUM_VEC'] = sum(w * h for w, h in args.frame_dims)
        defines['TB_MAX_WIDTH'] = args.max_width
        defines['TB_MAX_HEIGHT'] = args.max_height
        if args.dims_early:
            defines['DIMS_EARLY'] = 1

    sim = SimpleNamespace(sim='icarus', language='verilog')
    if backend.startswith('modelsim-'):
        sim.sim, sim.language = backend.split('-')
    try:
        out = simulate(sim, Path(build), 'tb_iverilog', Path(SIM_DIR) / 'tb_iverilog.sv', defines)
    except RuntimeError as exc:
        print(exc)
        return False
    for line in out.splitlines():
        if 'complete' in line or 'Mid-frame' in line or 'Backpressure frame' in line:
            print('  ' + line)
    return True


def run_cocotb(args, build, lang):
    """tb/cocotb/test_stream.py on Icarus (verilog) or GHDL (vhdl)."""
    cocotb_dir = os.path.join(SIM_DIR, 'cocotb')
    sys.path.insert(0, cocotb_dir)
    from cocotb_tools.runner import get_runner, get_results
    from test_runner import augment_path_for_ghdl

    # GHDL's work library is cwd-relative and cocotb runs the test in
    # test_dir, so build and test share one dir holding the test module.
    shutil.copy2(os.path.join(cocotb_dir, 'test_stream.py'),
                 os.path.join(build, 'test_stream.py'))
    env = {
        'STREAM_HEX': os.path.join(build, 'test_vectors', 'stream.hex'),
        'STREAM_OUT': build, 'STREAM_W': args.width, 'STREAM_H': args.height,
        'STREAM_FRAMES': args.frames, 'STREAM_QUALITY': args.quality,
        'STREAM_RESTART': args.restart, 'STREAM_GAPS': int(args.gaps),
        'STREAM_TOGGLE_EN': int(args.toggle_enable),
        'STREAM_DIMS': ','.join(f'{w}x{h}' for w, h in args.frame_dims) if args.dims else '',
        'STREAM_MAX_W': args.max_width, 'STREAM_MAX_H': args.max_height,
        'STREAM_DIMS_EARLY': int(args.dims_early),
    }
    if args.quality2 is not None:
        env['STREAM_QUALITY2'] = args.quality2
    os.environ.update({k: str(v) for k, v in env.items()})
    params = {
        'IMG_WIDTH': args.width, 'IMG_HEIGHT': args.height,
        'LITE_MODE': int(args.lite), 'LITE_QUALITY': args.quality,
        'RGB_INPUT': int(args.rgb), 'HUFF_BANKS': args.huff_banks,
        'EXIF_ENABLE': int(args.exif),
    }
    if args.dims:
        params['MAX_WIDTH'] = args.max_width
        params['MAX_HEIGHT'] = args.max_height
    if lang == 'vhdl':
        augment_path_for_ghdl()
        runner = get_runner('ghdl')
        ghdl_args = ['--std=93', '--syn-binding']
        runner.build(vhdl_sources=[str(f) for f in sources('vhdl')],
                     hdl_toplevel='mjpegzero_enc_top', parameters=params,
                     build_args=ghdl_args, build_dir=build, always=True)
        test_args = ghdl_args
    else:
        runner = get_runner('icarus')
        runner.build(verilog_sources=[str(f) for f in sources('verilog')],
                     hdl_toplevel='mjpegzero_enc_top', parameters=params,
                     timescale=('1ns', '1ps'), build_dir=build, always=True)
        test_args = []
    xml = runner.test(hdl_toplevel='mjpegzero_enc_top', test_module='test_stream',
                      test_dir=build, build_dir=build, parameters=params,
                      test_args=test_args)
    n, failed = get_results(xml)
    return n > 0 and failed == 0


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--lite', action='store_true')
    ap.add_argument('--width', type=int, default=128)
    ap.add_argument('--height', type=int, default=24)
    ap.add_argument('--frames', type=int, default=3)
    ap.add_argument('--quality', type=int, default=75)
    ap.add_argument('--quality2', type=int, default=None)
    ap.add_argument('--restart', type=int, default=0)
    ap.add_argument('--gaps', action='store_true')
    ap.add_argument('--output-stalls', action='store_true',
                    help='Exercise JPEG backpressure and compare against an always-ready sink')
    ap.add_argument('--dma-input', action='store_true',
                    help='Send one YUYV packet per frame and compare with direct video')
    ap.add_argument('--toggle-enable', action='store_true')
    ap.add_argument('--huff-banks', type=int, default=4)
    ap.add_argument('--rgb', action='store_true')
    ap.add_argument('--exif', action='store_true')
    ap.add_argument('--coeff-check', choices=['both', 'fixed'], default='both',
                    help='require exact fixed-point coefficients and optionally float error <= 1')
    ap.add_argument('--dims', default=None,
                    help='per-frame sizes WxH[,WxH...] (runtime FRAME_DIM)')
    ap.add_argument('--dims-early', action='store_true',
                    help='with --dims: write the next size right after the SOF pixel')
    ap.add_argument('--max-width', type=int, default=None)
    ap.add_argument('--max-height', type=int, default=None)
    ap.add_argument('--sim', default='iverilog',
                    choices=['iverilog', 'modelsim-verilog', 'modelsim-vhdl',
                             'cocotb-verilog', 'cocotb-vhdl'])
    ap.add_argument('--xcheck', action='store_true',
                    help='also run the iverilog testbench; frames must be byte-identical')
    ap.add_argument('--build-dir', help='fresh directory for this run')
    args = ap.parse_args()
    if (args.output_stalls or args.dma_input) and args.sim.startswith('cocotb-'):
        ap.error('--output-stalls and --dma-input require the ModelSim or Icarus SystemVerilog bench')
    if args.dma_input and args.rgb:
        ap.error('--dma-input requires 16-bit YUYV')
    if args.frames < 1 or not 1 <= args.quality <= 100 or args.huff_banks not in (2, 4, 8):
        ap.error('expected positive frames, quality 1..100, Huffman banks 2, 4 or 8')
    if args.quality2 is not None and not 0 <= args.quality2 <= 127:
        ap.error('--quality2 must fit the 7-bit quality field')
    if not 0 <= args.restart <= 65535:
        ap.error('--restart must fit the 16-bit interval field')

    sizes = [(args.width, args.height)]
    if args.dims:
        try:
            sizes = [tuple(int(v) for v in d.lower().split('x')) for d in args.dims.split(',')]
            if any(len(size) != 2 for size in sizes):
                raise ValueError
        except ValueError:
            sys.exit('ERROR: --dims takes WxH[,WxH...]')
    args.frame_dims = [sizes[k % len(sizes)] for k in range(args.frames)]
    if args.dims_early and not args.dims:
        sys.exit('ERROR: --dims-early needs --dims')
    if args.max_width is None:
        args.max_width = max([args.width] + [w for w, _ in sizes])
    if args.max_height is None:
        args.max_height = max([args.height] + [h for _, h in sizes])
    for w, h in [(args.width, args.height), (args.max_width, args.max_height)] + sizes:
        if w > 65535 or h > 65535:
            ap.error('dimensions must fit the 16-bit width and height fields')
        if w % 16 or h % 8 or w < 16 or h < 8:
            sys.exit('ERROR: width must be a multiple of 16, height a multiple of 8')
        if w > args.max_width or h > args.max_height:
            sys.exit('ERROR: a frame size exceeds --max-width/--max-height')
    if (args.quality2 is not None or args.toggle_enable) and args.frame_dims[0][1] < 16:
        sys.exit('ERROR: --quality2/--toggle-enable need --height >= 16 so the '
                 'mid-frame write lands after frame 0 has latched its settings')

    tag = (f"{args.sim}_{'lite' if args.lite else 'full'}_{args.width}x{args.height}"
           f"_f{args.frames}_q{args.quality}"
           + (f"_q2-{args.quality2}" if args.quality2 is not None else '')
           + (f"_rst{args.restart}" if args.restart else '')
           + ('_gaps' if args.gaps else '') + ('_en' if args.toggle_enable else '')
           + ('_stalls' if args.output_stalls else '')
           + ('_dma' if args.dma_input else '')
           + (f"_hb{args.huff_banks}" if args.huff_banks != 4 else '')
           + ('_rgb' if args.rgb else '') + ('_exif' if args.exif else '')
           + (('_d' + '-'.join(f'{w}x{h}' for w, h in sizes)
               + f'_max{args.max_width}x{args.max_height}'
               + ('_early' if args.dims_early else '')) if args.dims else ''))
    if args.build_dir:
        build = os.path.abspath(args.build_dir)
        os.makedirs(build)
    else:
        os.makedirs(BUILD_ROOT, exist_ok=True)
        build = tempfile.mkdtemp(prefix=tag + '_', dir=BUILD_ROOT)
    print(f'Build: {build}')
    os.makedirs(os.path.join(build, 'test_vectors'), exist_ok=True)

    print('=' * 70)
    print(f'Stream test [{tag}]')
    print('=' * 70)

    frames = make_frames(source_image(), args.frame_dims)
    words, planes = [], []
    for f in frames:
        if args.rgb:
            rgb = f.astype(np.int64)
            words.extend(((rgb[:, :, 0] << 16) | (rgb[:, :, 1] << 8) | rgb[:, :, 2])
                         .flatten().tolist())
            planes.append(tuple(p.astype(np.float64) for p in rtl_rgb_to_ycbcr_planes(f)))
        else:
            w, _, _ = rgb_array_to_yuyv_words(f)
            words.extend(w)
            planes.append(words_to_planes(w, f.shape[1], f.shape[0]))
    fmt = '{:06X}' if args.rgb else '{:04X}'
    with open(os.path.join(build, 'test_vectors', 'stream.hex'), 'w') as fh:
        fh.write('\n'.join(fmt.format(w) for w in words) + '\n')
    with open(os.path.join(build, 'test_vectors', 'dims.hex'), 'w') as fh:
        fh.write('\n'.join(f'{h:04X}{w:04X}' for w, h in args.frame_dims) + '\n')

    def clamp(q):
        return min(max(q, 1), 100)

    exp_q = []
    for k in range(args.frames):
        if args.lite or args.quality2 is None or k == 0:
            exp_q.append(args.quality)
        else:
            exp_q.append(clamp(args.quality2))

    if args.sim == 'iverilog' or args.sim.startswith('modelsim-'):
        ok = run_sv(args, build, args.sim, output_stalls=args.output_stalls, dma_input=args.dma_input)
    else:
        ok = run_cocotb(args, build, args.sim.split('-')[1])
    if not ok:
        print('RESULT: FAIL (simulation)')
        return 1

    from PIL import Image
    import io
    all_ok = True
    for k, (pl, q, (fw, fh)) in enumerate(zip(planes, exp_q, args.frame_dims)):
        path = os.path.join(build, f'sim_output_f{k}.jpg')
        if not os.path.exists(path):
            print(f'  frame {k}: FAIL - no output file')
            all_ok = False
            continue
        rtl = open(path, 'rb').read()
        ref = encode_jpeg_from_planes(*pl, quality=q)
        errs = []
        try:
            got = decode(rtl)
            exp = decode(ref)
        except (JpegError, IndexError, KeyError) as e:
            print(f'  frame {k}: FAIL - decode error: {e}')
            all_ok = False
            continue
        if (got['w'], got['h']) != (fw, fh):
            errs.append(f"SOF {got['w']}x{got['h']}")
        if got['dri'] != args.restart:
            errs.append(f"DRI {got['dri']} != {args.restart}")
        if got['exif'] != args.exif:
            errs.append(f"APP1/Exif {'missing' if args.exif else 'unexpected'}")
        if got['dqt'] != exp['dqt']:
            errs.append(f'DQT differs from reference at Q={q}')
        if got['dht'] != exp['dht']:
            errs.append('DHT differs from reference')
        if args.restart:
            n_mcus = (fw // 16) * (fh // 8)
            want = (n_mcus - 1) // args.restart
            if got['rst_count'] != want:
                errs.append(f"{got['rst_count']} RST markers, expected {want}")
        actual = np.array([[dc] + ac for dc, ac in got['blocks']])
        floating = np.array([[dc] + ac for dc, ac in exp['blocks']])
        fixed = fixed_coefficients(pl, q)
        if actual.shape != fixed.shape or floating.shape != fixed.shape:
            print(f'  frame {k}: FAIL - unexpected coefficient count')
            all_ok = False
            continue
        mismatches = np.count_nonzero(actual != fixed)
        if mismatches:
            block, coeff = np.argwhere(actual != fixed)[0]
            errs.append(f'{mismatches} fixed-point mismatches, first at block {block} '
                        f'coefficient {coeff}: got {actual[block, coeff]}, expected {fixed[block, coeff]}')
        maxd = np.max(np.abs(actual - floating))
        if args.coeff_check == 'both' and maxd > 1:
            errs.append(f'floating-point max |diff| = {maxd} (> 1)')
        try:
            im = Image.open(io.BytesIO(rtl))
            im.load()
            if im.size != (fw, fh):
                errs.append(f'libjpeg size {im.size}')
        except Exception as e:
            errs.append(f'libjpeg decode error: {e}')
        status = 'PASS' if not errs else 'FAIL'
        extra = f", {got['rst_count']} RST" if args.restart else ''
        print(f'  frame {k}: {status}  {fw}x{fh}  Q={q}  {len(rtl)} bytes  '
              f'fixed_mismatches={mismatches} float_max_diff={maxd}{extra}'
              + ('' if not errs else '  <- ' + '; '.join(errs)))
        all_ok &= not errs

    comparisons = []
    if args.dma_input:
        comparisons.append(('direct_video', args.sim))
    elif args.output_stalls:
        comparisons.append(('always_ready', args.sim))
    if args.xcheck and args.sim != 'iverilog':
        comparisons.append(('xcheck_iverilog', 'iverilog'))
    for name, backend in comparisons:
        xbuild = os.path.join(build, name)
        os.makedirs(os.path.join(xbuild, 'test_vectors'), exist_ok=True)
        for f in ('stream.hex', 'dims.hex'):
            shutil.copy2(os.path.join(build, 'test_vectors', f),
                         os.path.join(xbuild, 'test_vectors', f))
        print(f'  cross-check: {name} ({backend}) ...')
        if not run_sv(args, xbuild, backend):
            print(f'  cross-check: FAIL ({name} simulation)')
            all_ok = False
        else:
            for k in range(args.frames):
                a = os.path.join(build, f'sim_output_f{k}.jpg')
                b = os.path.join(xbuild, f'sim_output_f{k}.jpg')
                same = (os.path.exists(a) and os.path.exists(b)
                        and Path(a).read_bytes() == Path(b).read_bytes())
                print(f"  cross-check frame {k}: {'IDENTICAL' if same else 'DIFFER'} "
                      f'({args.sim} vs {name})')
                all_ok &= same

    print(f"RESULT: {'PASS' if all_ok else 'FAIL'}")
    return 0 if all_ok else 1


if __name__ == '__main__':
    sys.exit(main())
