"""E063: flicker under slow head motion, from the simulator's consecutive raw centre crops (tools/xrsim `raw 768 only`
+ `capture next N`, tags of tools/sim-e63-script.txt).

Per pair of consecutive frames the global image motion is estimated with sub-pixel phase correlation and removed by a
Fourier shift (exact for band-limited content). What remains is what does not move rigidly with the view: edge crawl,
aliasing shimmer, alpha-test sparkle, wind, LOD/shadow changes. A 16-px border is ignored (shift wrap-around).

Metrics (luma 0..255): mflick% = share of pixels with |dL| > 12 in >= 25 % of the pairs (pixels that keep
flickering while the head moves); mres = mean |dL| after alignment; shift = mean estimated motion in px/frame.
Also `--map` writes <evidence>/flicker-<tag>-left.png (frame | heat map, red = flickers in >= 25 % of the pairs).
Usage: python tools/flicker_motion.py [--tags static,yaw,micro] [--map] <evidence> [<evidence> ...]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).parent))
from flicker_metric import frames, pairs, luma  # noqa: E402

B = 16


def phase_shift(a, b):
    fa, fb = np.fft.fft2(a), np.fft.fft2(b)
    r = fa * np.conj(fb)
    r /= np.abs(r) + 1e-9
    c = np.fft.ifft2(r).real
    h, w = c.shape
    y, x = np.unravel_index(np.argmax(c), c.shape)

    def sub(v, m, axis):
        p = [(y, x)]
        i0 = (v - 1) % m
        i2 = (v + 1) % m
        c0 = c[i0, x] if axis == 0 else c[y, i0]
        c1 = c[y, x]
        c2 = c[i2, x] if axis == 0 else c[y, i2]
        d = c0 - 2 * c1 + c2
        off = 0.5 * (c0 - c2) / d if abs(d) > 1e-12 else 0.0
        vv = v + off
        return vv - m if vv > m / 2 else vv
    return sub(y, h, 0), sub(x, w, 1)


def fshift(img, dy, dx):
    h, w = img.shape
    ky = np.fft.fftfreq(h)[:, None]
    kx = np.fft.fftfreq(w)[None, :]
    return np.fft.ifft2(np.fft.fft2(img) * np.exp(-2j * np.pi * (ky * dy + kx * dx))).real


def refine(la, lb, dy, dx, it=4):
    """Gauss-Newton (Lucas-Kanade) refinement of the global shift on the inner area."""
    for _ in range(it):
        al = fshift(la, dy, dx)
        gy, gx = np.gradient(al)
        r = (lb - al)[B:-B, B:-B]; gx = gx[B:-B, B:-B]; gy = gy[B:-B, B:-B]
        a = np.array([[np.sum(gy * gy), np.sum(gy * gx)], [np.sum(gy * gx), np.sum(gx * gx)]])
        bb = -np.array([np.sum(gy * r), np.sum(gx * r)])
        try:
            d = np.linalg.solve(a, bb)
        except np.linalg.LinAlgError:
            break
        dy, dx = dy + d[0], dx + d[1]
        if abs(d[0]) + abs(d[1]) < 1e-3:
            break
    return dy, dx


def analyse(seq, want_map=False):
    ps = pairs(seq)
    if not ps:
        return None, None
    over, res, sh = None, [], []
    for a, b in ps:
        la, lb = luma(a[1]), luma(b[1])
        dy, dx = refine(la, lb, *phase_shift(lb, la))
        al = fshift(la, dy, dx)
        d = np.abs(lb - al)[B:-B, B:-B]
        res.append(d.mean())
        sh.append(float(np.hypot(dx, dy)))
        o = (d > 12).astype(np.float32)
        over = o if over is None else over + o
    share = over / len(ps)
    m = {'pairs': len(ps), 'mflick%': float((share >= 0.25).mean() * 100), 'mres': float(np.mean(res)), 'shift': float(np.mean(sh))}
    return m, share if want_map else None


def main(argv):
    tags, want_map = ['static', 'yaw', 'micro'], False
    if '--tags' in argv:
        i = argv.index('--tags'); tags = argv[i + 1].split(','); argv = argv[:i] + argv[i + 2:]
    if '--map' in argv:
        want_map = True; argv = [a for a in argv if a != '--map']
    print(f"{'evidence':26} {'tag':7} {'eye':5} {'pairs':>5} {'mflick%':>8} {'mres':>7} {'shift':>6}")
    for ev in argv:
        ev = Path(ev)
        for tag in tags:
            for eye in ('left', 'right'):
                seq = frames(ev / 'sim' / 'capture', tag, eye)
                m, share = analyse(seq, want_map and eye == 'left')
                if not m:
                    continue
                print(f"{ev.name:26} {tag:7} {eye:5} {m['pairs']:5d} {m['mflick%']:8.3f} {m['mres']:7.3f} {m['shift']:6.2f}")
                if share is not None:
                    img = np.asarray(Image.open(seq[0][1]).convert('RGB')).copy()
                    heat = np.zeros_like(img)
                    pad = np.zeros(img.shape[:2], np.float32); pad[B:-B, B:-B] = share
                    heat[..., 0] = np.clip(pad * 4 * 255, 0, 255).astype(np.uint8)
                    heat[..., 1] = np.clip(pad * 255, 0, 255).astype(np.uint8)
                    Image.fromarray(np.concatenate([img, heat], axis=1)).save(ev / f'flicker-{tag}-{eye}.png')


if __name__ == '__main__':
    main(sys.argv[1:])
