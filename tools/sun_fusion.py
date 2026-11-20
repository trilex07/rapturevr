"""E028: does the sun fuse? Measures, in same-frame eye captures, the horizontal disparity of the sun disc
against the far background around it.

For each capture pair (eyes-<pid>-<tick>-left/right.bmp) with a saturated sun disc:
  sun dx  = x(left) - x(right) of the disc centroid (pixels at or near the image maximum),
  far dx  = median block-matching disparity of textured blocks in a ring around the disc,
  excess  = sun dx - far dx  (0 = the sun is as far as the background; >0 = in front of it).
A compact saturated blob is taken as the disc; check the listed pairs by eye (a bright window passes too).
Usage: python tools/sun_fusion.py <evidence folder> [--max-excess PX]
"""
import argparse
import glob
import os
import sys

import numpy as np
from PIL import Image


def load(path):
    return np.asarray(Image.open(path).convert('L')).astype(np.float32)


def sun_centroid(img):
    peak = img.max()
    ys, xs = np.nonzero(img >= peak - 1)
    if len(xs) < 40:
        return None
    cx, cy = np.median(xs), np.median(ys)
    keep = (np.abs(xs - cx) < 120) & (np.abs(ys - cy) < 120)
    n = int(keep.sum())
    if n < 200 or n > 20000:
        return None
    x, y = xs[keep], ys[keep]
    w, h = x.max() - x.min() + 1, y.max() - y.min() + 1
    if w > 160 or h > 160 or n < 0.5 * w * h:   # a compact, filled disc, not a bright page or window
        return None
    return float(x.mean()), float(y.mean()), n


def block_disparity(left, right, cx, cy, half_h=24, half_w=40, search=90):
    h, w = left.shape
    if cy - half_h < 0 or cy + half_h > h or cx - half_w - search < 0 or cx + half_w + search > w:
        return None
    a = left[cy - half_h:cy + half_h, cx - half_w:cx + half_w]
    if a.std() < 4 or a.max() >= 254:   # flat or saturated: not usable
        return None
    a = a - a.mean()
    best = None
    for d in range(-search, search + 1):
        b = right[cy - half_h:cy + half_h, cx - half_w - d:cx + half_w - d]
        b = b - b.mean()
        den = float(np.sqrt((a * a).sum() * (b * b).sum())) + 1e-6
        c = float((a * b).sum()) / den
        if best is None or c > best[1]:
            best = (d, c)
    return best if best[1] > 0.9 else None


def measure(left_path):
    right_path = left_path.replace('-left.bmp', '-right.bmp')
    left, right = load(left_path), load(right_path)
    sl, sr = sun_centroid(left), sun_centroid(right)
    if not sl or not sr or abs(sl[1] - sr[1]) > 6:
        return None
    sun_dx = sl[0] - sr[0]
    far = []
    cx, cy = int(sl[0]), int(sl[1])
    for radius in (150, 250, 350):
        for k in range(16):
            ang = 2 * np.pi * k / 16
            r = block_disparity(left, right, int(cx + radius * np.cos(ang)), int(cy + radius * np.sin(ang)))
            if r:
                far.append(r[0])
    if len(far) < 4:
        return None
    # Blocks around a low sun are mostly sky edges and horizon: their median is the far field.
    far_dx = float(np.median(far))
    return {'pair': os.path.basename(left_path)[:-9], 'sun': (round(sl[0], 1), round(sl[1], 1)), 'sunDx': round(sun_dx, 1),
            'farDx': round(far_dx, 1), 'excess': round(sun_dx - far_dx, 1), 'blocks': len(far)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('folder')
    parser.add_argument('--max-excess', type=float, default=None)
    args = parser.parse_args()
    results = [m for m in (measure(p) for p in sorted(glob.glob(os.path.join(args.folder, 'eyes-*-left.bmp')))) if m]
    for m in results:
        print(f"{m['pair']} sun=({m['sun'][0]},{m['sun'][1]}) sunDx={m['sunDx']} farDx={m['farDx']} excess={m['excess']} blocks={m['blocks']}")
    if not results:
        print('no capture with a measurable sun disc')
        return 2
    if args.max_excess is not None:
        worst = max(abs(m['excess']) for m in results)
        print(f'verdict: {"FUSED" if worst <= args.max_excess else "NOT FUSED"} (worst |excess| {worst} px, limit {args.max_excess})')
        return 0 if worst <= args.max_excess else 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
