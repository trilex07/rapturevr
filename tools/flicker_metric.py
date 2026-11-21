"""E057 flicker metric over raw eye captures from the simulated runtime (tools/xrsim `raw` captures).

Input: <evidence>/sim/capture/<tag>_f<frame>_raw_{left,right}.png - centre crops of the images the mod submitted, in
frame order (consecutive frames: `capture next N`).

Metrics per tag and eye (luma 0..255, sRGB-encoded bytes as submitted):
  static tag (head still):
    tdiff     mean |L(t) - L(t-1)| over all pixels and frame pairs        - overall temporal change (wind, flicker)
    flick%    share of pixels whose |dL| > 12 in at least 25 % of the pairs - pixels that keep flickering
    hfdiff    mean |HP(t) - HP(t-1)|, HP = 3x3 Laplacian                   - temporal change of fine detail only
  yaw tag (slow head yaw, ~2 deg/s): each pair is first aligned by the best integer horizontal/vertical shift
    (search +-12 px, minimises the HP difference), then
    yawres    mean |HP(t) - HP_shifted(t-1)| after alignment             - crawl/shimmer of edges under motion
    yawnorm   yawres / mean |HP(t)|                                       - the same relative to the detail present
  frames: number of frame pairs used; missing frames (dropped by the encoder queue) break a pair.
Higher = more flicker. Only comparable between runs at the same eye size, scene and script.
Usage: python tools/flicker_metric.py test-output/matrix/<evidence> [more evidence dirs...] [--json out.json]
"""
import json
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image


def luma(path):
    a = np.asarray(Image.open(path).convert('RGB'), dtype=np.float32)
    return 0.299 * a[..., 0] + 0.587 * a[..., 1] + 0.114 * a[..., 2]


def highpass(l):
    p = np.pad(l, 1, mode='edge')
    return 4 * p[1:-1, 1:-1] - p[:-2, 1:-1] - p[2:, 1:-1] - p[1:-1, :-2] - p[1:-1, 2:]


def frames(capdir, tag, eye):
    out = []
    for f in capdir.glob(f'{tag}_f*_raw_{eye}.png'):
        m = re.search(r'_f(\d+)_raw_', f.name)
        if m:
            out.append((int(m.group(1)), f))
    return sorted(out)


def pairs(seq):
    return [(a, b) for a, b in zip(seq, seq[1:]) if b[0] - a[0] == 1]


def static_metrics(seq):
    ps = pairs(seq)
    if not ps:
        return None
    cache = {}

    def L(item):
        if item[0] not in cache:
            cache[item[0]] = luma(item[1])
        return cache[item[0]]
    td, hf, over = [], [], None
    for a, b in ps:
        la, lb = L(a), L(b)
        d = np.abs(lb - la)
        td.append(d.mean())
        hf.append(np.abs(highpass(lb) - highpass(la)).mean())
        o = (d > 12).astype(np.float32)
        over = o if over is None else over + o
    flick = float(((over / len(ps)) >= 0.25).mean() * 100)
    return {'pairs': len(ps), 'tdiff': float(np.mean(td)), 'hfdiff': float(np.mean(hf)), 'flick%': flick}


def best_shift(ha, hb, r=12):
    best = (1e30, 0, 0)
    h, w = ha.shape
    m = r + 1
    core_b = hb[m:h - m, m:w - m]
    for dy in range(-3, 4):
        for dx in range(-r, r + 1):
            core_a = ha[m + dy:h - m + dy, m + dx:w - m + dx]
            e = np.abs(core_b - core_a).mean()
            if e < best[0]:
                best = (e, dx, dy)
    return best


def yaw_metrics(seq):
    ps = pairs(seq)
    if not ps:
        return None
    res, shifts, energy = [], [], []
    for a, b in ps:
        ha, hb = highpass(luma(a[1])), highpass(luma(b[1]))
        e, dx, dy = best_shift(ha, hb)
        res.append(e)
        shifts.append(dx)
        energy.append(np.abs(hb).mean())
    # yawnorm: residual relative to the image's own fine-detail energy (a blurrier image has less of both)
    return {'pairs': len(ps), 'yawres': float(np.mean(res)), 'yawnorm': float(np.mean(res) / max(np.mean(energy), 1e-6)),
            'meanShiftPx': float(np.mean(shifts))}


def analyse(evidence):
    capdir = Path(evidence) / 'sim' / 'capture'
    result = {'evidence': str(evidence)}
    for eye in ('left', 'right'):
        st = static_metrics(frames(capdir, 'static', eye))
        yw = yaw_metrics(frames(capdir, 'yaw', eye))
        result[eye] = {'static': st, 'yaw': yw}
    return result


def main(argv):
    out = None
    if '--json' in argv:
        i = argv.index('--json')
        out = argv[i + 1]
        argv = argv[:i] + argv[i + 2:]
    rows = [analyse(e) for e in argv]
    print(f"{'evidence':28} {'eye':5} {'pairs':>5} {'tdiff':>7} {'hfdiff':>7} {'flick%':>7} | {'ypairs':>6} {'yawres':>7} {'shift':>6}")
    for r in rows:
        for eye in ('left', 'right'):
            st, yw = r[eye]['static'], r[eye]['yaw']
            s = f"{st['pairs']:5d} {st['tdiff']:7.3f} {st['hfdiff']:7.3f} {st['flick%']:7.3f}" if st else f"{'-':>5} {'-':>7} {'-':>7} {'-':>7}"
            y = f"{yw['pairs']:6d} {yw['yawres']:7.3f} {yw['meanShiftPx']:6.2f}" if yw else f"{'-':>6} {'-':>7} {'-':>6}"
            print(f"{Path(r['evidence']).name:28} {eye:5} {s} | {y}")
    if out:
        Path(out).write_text(json.dumps(rows, indent=1))


if __name__ == '__main__':
    main(sys.argv[1:])
