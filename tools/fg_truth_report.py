"""E073: ground-truth report of frame generation (XrFrameGenTruth sets fgt-<pid>-<tick>-{A,G,B,S,R}-left.bmp).

A, G, B = three consecutive engine frames (Performance pacing, 90 Hz) while the camera moves; S = synthesized from (A, B)
at G's position (t from the world translation) with the library's image-rotation search (as the mod runs), R = the same
without it - or, E074 (XrFrameGenMotion=1), M = the same pair with the mod's game motion vectors from the eye depth. G is the true intermediate frame, so the error of S against G is the synthesis error. Baselines: A and B
(what the repeat shows), blend (A+B)/2 (a cross-fade = the worst-case ghost).

Per set and in total:
  PSNR(x, G) for x in S, R, A, B, blend (whole eye, a centre window, and the motion region)
  motion region = pixels where A and B differ (luma > 16 after 3x3 box): where parallax / motion is
  ghost % = share of the motion region where |luma(x) - luma(G)| > 32 (doubled / misplaced edges)
Writes <dir>/fg-truth-report.txt and <dir>/fgt-crop-<set>.png (worst 160 px block of S: A | G | B | S | R, x2).
Usage: python tools/fg_truth_report.py <dir-with-fgt-bmps> [--log RaptureVR.log]
"""
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image


def load(p):
    return np.asarray(Image.open(p).convert('RGB'), dtype=np.float32)


def luma(a):
    return a[..., 0] * 0.299 + a[..., 1] * 0.587 + a[..., 2] * 0.114


def box3(a):
    p = np.pad(a, 1, mode='edge')
    return sum(p[dy:dy + a.shape[0], dx:dx + a.shape[1]] for dy in range(3) for dx in range(3)) / 9.0


def psnr(a, b, mask=None):
    d = (a - b) ** 2
    if mask is not None:
        d = d[mask]
    m = float(d.mean()) if d.size else 0.0
    return 99.0 if m <= 1e-9 else 10.0 * np.log10(255.0 ** 2 / m)


def main(argv):
    root = Path(argv[1])
    log = None
    if '--log' in argv:
        log = Path(argv[argv.index('--log') + 1]).read_text(errors='replace')
    meta = {}
    if log:
        for m in re.finditer(r'xr-fg truth: set (\d+)/\d+ (fgt-\d+-\d+)-\{A,G,B,S,[RM]\}-left\.bmp: G at t=([\d.]+), A->B world ([\d.]+) cm \(([\d.]+) cm/frame\), head rot ([\d.]+) deg', log):
            meta[m.group(2)] = (float(m.group(3)), float(m.group(4)), float(m.group(6)))
    sets = sorted({p.name.rsplit('-', 2)[0] for p in root.glob('fgt-*-S-left.bmp')})
    if not sets:
        print('no fgt-*-S-left.bmp in', root)
        return 1
    X = 'M' if any(root.glob('fgt-*-M-left.bmp')) else 'R'   # E074: second variant
    keys = ['S', X, 'A', 'B', 'blend']
    out = []
    head = f"{'set':24s} {'t':>5s} {'A->B':>6s} {'mot%':>5s} | " + ' '.join(f'{k + " all":>9s}' for k in keys) + ' | ' + \
        ' '.join(f'{k + " mot":>9s}' for k in keys) + ' | ' + ' '.join(f'{k + " gh%":>8s}' for k in keys)
    out.append(head)
    tot = {k: [] for k in keys}
    totm = {k: [] for k in keys}
    totg = {k: [] for k in keys}
    blk = {'S': [], X: []}   # PSNR in the worst 160 px block of S (near content: the ghost the user sees)
    for s in sets:
        f = {k: root / f'{s}-{k}-left.bmp' for k in ['A', 'G', 'B', 'S', X]}
        if not all(p.exists() for p in f.values()):
            continue
        A, G, B, S, R = (load(f[k]) for k in ['A', 'G', 'B', 'S', X])
        imgs = {'S': S, X: R, 'A': A, 'B': B, 'blend': (A + B) * 0.5}
        lA, lB, lG = luma(A), luma(B), luma(G)
        motion = box3(np.abs(lA - lB)) > 16.0
        mot = 100.0 * motion.mean()
        line_all, line_mot, line_g = [], [], []
        for k in keys:
            x = imgs[k]
            pa = psnr(x, G)
            pm = psnr(x, G, motion) if motion.any() else 99.0
            gh = 100.0 * (np.abs(luma(x) - lG)[motion] > 32.0).mean() if motion.any() else 0.0
            tot[k].append(pa); totm[k].append(pm); totg[k].append(gh)
            line_all.append(f'{pa:9.2f}'); line_mot.append(f'{pm:9.2f}'); line_g.append(f'{gh:8.2f}')
        t, ab, _ = meta.get(s, (float('nan'), float('nan'), 0))
        out.append(f'{s:24s} {t:5.2f} {ab:6.1f} {mot:5.1f} | ' + ' '.join(line_all) + ' | ' + ' '.join(line_mot) + ' | ' + ' '.join(line_g))
        # worst block of S against G (crop for the eye)
        err = box3(np.abs(luma(S) - lG))
        h, w = err.shape
        bs = 160
        best, by, bx = -1.0, 0, 0
        for y in range(0, h - bs, bs // 2):
            for x0 in range(0, w - bs, bs // 2):
                v = float(err[y:y + bs, x0:x0 + bs].mean())
                if v > best:
                    best, by, bx = v, y, x0
        for k in ('S', X):
            blk[k].append(psnr(imgs[k][by:by + bs, bx:bx + bs], G[by:by + bs, bx:bx + bs]))
        out[-1] += f' | worst-S block S {blk["S"][-1]:6.2f} {X} {blk[X][-1]:6.2f}'
        strip = np.concatenate([imgs[k][by:by + bs, bx:bx + bs] if k != 'G' else G[by:by + bs, bx:bx + bs] for k in ['A', 'G', 'B', 'S', X]], axis=1)
        Image.fromarray(np.clip(strip, 0, 255).astype(np.uint8)).resize((strip.shape[1] * 2, strip.shape[0] * 2), Image.NEAREST).save(root / f'fgt-crop-{s}.png')
    out.append('')
    out.append('mean over sets (PSNR dB vs the true middle frame G; ghost % of the motion region with |luma error| > 32):')
    for k in keys:
        if tot[k]:
            out.append(f'  {k:6s} all {np.mean(tot[k]):6.2f}  motion {np.mean(totm[k]):6.2f}  ghost {np.mean(totg[k]):6.2f} %')
    if blk['S']:
        out.append(f'  worst 160 px block of S (per set): S {np.mean(blk["S"]):6.2f} dB, {X} {np.mean(blk[X]):6.2f} dB')
    out.append(f'  crops fgt-crop-<set>.png: A | G | B | S | {X}')
    text = '\n'.join(out)
    print(text)
    (root / 'fg-truth-report.txt').write_text(text + '\n')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
