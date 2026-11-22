"""E058: find objects present in one eye and missing in the other, from the simulator's composited captures
(<run>/sim/capture/<tag>_left.png / _right.png). Each composite is head-oriented and covers its eye's lens FOV
(xrsim PSVR2: left -61.5/+43.4, right -43.4/+61.5 deg, +-53 vertical), so both are resampled to a common
+-HALF deg window (linear in tangent), then for every pixel the best horizontal match within +-SEARCH px (stereo
disparity) is taken; what is left over (residual) marks content that the other eye does not have.
Output: <run>/stereo-missing-<tag>.png (left | right | residual L->R | residual R->L, red = large), and the share of
pixels with residual > 40 for each direction.
Usage: python tools/stereo_missing.py test-output/matrix/<run> [tag=full] [half_deg=40] [search_px=24]
       python tools/stereo_missing.py --raw <left.bmp> <right.bmp> <out.png> [cant_deg=9.05] [half_w=52.45] [half_v=53]
         raw = the mod's own same-frame eye captures (XrCaptureEverySeconds, eyes-<pid>-<tick>-left/right.bmp): canted
         eyes with a symmetric frustum, the left eye turned by -cant (to the left), the right by +cant (L4-ready).
"""
import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image

LENS = {'left': (-61.5, 43.4), 'right': (-43.4, 61.5)}
VERT = 53.0


def resample(img, eye, half, out_w, out_h):
    a = np.asarray(img.convert('RGB'), dtype=np.float32)
    h, w = a.shape[:2]
    l, r = (math.tan(math.radians(d)) for d in LENS[eye])
    u = math.tan(math.radians(VERT))
    t = math.tan(math.radians(half))
    tx = np.linspace(-t, t, out_w)
    ty = np.linspace(t * out_h / out_w, -t * out_h / out_w, out_h)
    px = ((tx - l) / (r - l) * (w - 1)).clip(0, w - 1).astype(int)
    py = ((u - ty) / (2 * u) * (h - 1)).clip(0, h - 1).astype(int)
    return a[py[:, None], px[None, :]]


def resample_raw(img, yaw_deg, half_w, half_v, half, out_w, out_h):
    """Head-frame window (+-half deg, linear in tangent) sampled from a canted eye image (yaw_deg > 0 = turned right)."""
    a = np.asarray(img.convert('RGB'), dtype=np.float32)
    h, w = a.shape[:2]
    t = math.tan(math.radians(half))
    tx = np.linspace(-t, t, out_w)[None, :]
    ty = np.linspace(t * out_h / out_w, -t * out_h / out_w, out_h)[:, None]
    c, s_ = math.cos(math.radians(yaw_deg)), math.sin(math.radians(yaw_deg))
    xe = tx * c - s_          # rotate the head ray (tx, ty, 1) into the eye frame (about +Y)
    ze = tx * s_ + c
    ex, ey = xe / ze, ty / ze
    hw, hv = math.tan(math.radians(half_w)), math.tan(math.radians(half_v))
    px = ((ex + hw) / (2 * hw) * (w - 1)).clip(0, w - 1).astype(int)
    py = ((hv - ey) / (2 * hv) * (h - 1)).clip(0, h - 1).astype(int)
    return a[py, px]


def residual(a, b, search):
    """min over horizontal shifts of |a - shift(b)| (luma)."""
    la = a @ [0.299, 0.587, 0.114]
    lb = b @ [0.299, 0.587, 0.114]
    best = np.full(la.shape, 1e9, dtype=np.float32)
    for dx in range(-search, search + 1):
        sh = np.roll(lb, dx, axis=1)
        best = np.minimum(best, np.abs(la - sh))
    # a little spatial robustness: 3x3 minimum of the residual (sub-pixel / AA differences)
    p = np.pad(best, 1, mode='edge')
    stack = [p[1 + dy:p.shape[0] - 1 + dy, 1 + dx:p.shape[1] - 1 + dx] for dy in (-1, 0, 1) for dx in (-1, 0, 1)]
    return np.min(stack, axis=0)


def main_raw(argv):
    lpath, rpath, out = argv[0], argv[1], Path(argv[2])
    cant = float(argv[3]) if len(argv) > 3 else 9.05
    half_w = float(argv[4]) if len(argv) > 4 else 52.45
    half_v = float(argv[5]) if len(argv) > 5 else 53.0
    half, search, out_w = 40.0, 48, 1336
    out_h = int(out_w * math.tan(math.radians(half_v * 0.95)) / math.tan(math.radians(half)))
    a = resample_raw(Image.open(lpath), -cant, half_w, half_v, half, out_w, out_h)
    b = resample_raw(Image.open(rpath), +cant, half_w, half_v, half, out_w, out_h)
    rl, rr = residual(a, b, search), residual(b, a, search)
    m = search + 2
    share_l = float((rl[:, m:-m] > 40).mean() * 100)
    share_r = float((rr[:, m:-m] > 40).mean() * 100)
    def heat(res):
        hm = np.zeros(res.shape + (3,), dtype=np.uint8); hm[..., 0] = np.clip(res * 3, 0, 255); hm[..., 1] = np.clip(res, 0, 255); return hm
    Image.fromarray(np.concatenate([a.astype(np.uint8), b.astype(np.uint8), heat(rl), heat(rr)], axis=1)).save(out)
    print(json.dumps({'left': str(lpath), 'onlyInLeftPct': round(share_l, 3), 'onlyInRightPct': round(share_r, 3), 'out': str(out)}))


def main(argv):
    if argv and argv[0] == '--raw':
        return main_raw(argv[1:])
    run = Path(argv[0])
    tag = argv[1] if len(argv) > 1 else 'full'
    half = float(argv[2]) if len(argv) > 2 else 40.0
    search = int(argv[3]) if len(argv) > 3 else 24
    cap = run / 'sim' / 'capture'
    L = Image.open(cap / f'{tag}_left.png')
    R = Image.open(cap / f'{tag}_right.png')
    out_w = L.size[0]
    out_h = int(out_w * math.tan(math.radians(VERT * 0.95)) / math.tan(math.radians(half)))
    out_h = min(out_h, L.size[1])
    a = resample(L, 'left', half, out_w, out_h)
    b = resample(R, 'right', half, out_w, out_h)
    rl = residual(a, b, search)
    rr = residual(b, a, search)
    m = search + 2
    share_l = float((rl[:, m:-m] > 40).mean() * 100)
    share_r = float((rr[:, m:-m] > 40).mean() * 100)

    def heat(res):
        hm = np.zeros(res.shape + (3,), dtype=np.uint8)
        hm[..., 0] = np.clip(res * 3, 0, 255)
        hm[..., 1] = np.clip(res, 0, 255)
        return hm
    row = np.concatenate([a.astype(np.uint8), b.astype(np.uint8), heat(rl), heat(rr)], axis=1)
    Image.fromarray(row).save(run / f'stereo-missing-{tag}.png')
    print(json.dumps({'run': run.name, 'tag': tag, 'onlyInLeftPct': round(share_l, 3), 'onlyInRightPct': round(share_r, 3)}))


if __name__ == '__main__':
    main(sys.argv[1:])
