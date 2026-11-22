"""E061: check the mask-shaped foveation cull (FoveationMaskCull) on simulator shots.

The simulator's composited shot (<tag>_left/right.png + <tag>.json) is drawn in the runtime view's own frame (fovDeg of
the view), so the runtime's visibility-mask line loop (view-space tangents) applies to it directly. Two shots of the
same static pose, one with the cull and one without, are compared: pixels that change strongly mark what the cull
removed. Everything changed inside the visible loop (beyond the frame-to-frame noise of foliage/wind, measured as the
change rate far from the culled corners) would mean the cull reached the visible area.
Usage: python tools/mask_shot_check.py <shot-on.json> <shot-off.json> test-output/e59/visibility-mask.json [--out overlay.png]
Prints per eye: changed pixels inside / outside the loop (percent of each area) and writes an overlay (loop in green,
changed pixels in red).
"""
import argparse, json, math, sys
from PIL import Image, ImageDraw


def load(path):
    meta = json.load(open(path, encoding='utf-8'))
    base = path[:-5]
    return meta, {e: Image.open(f'{base}_{e}.png').convert('RGB') for e in ('left', 'right')}


def point_in_poly(px, py, poly):
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        x1, y1 = poly[i]; x2, y2 = poly[j]
        if (y1 > py) != (y2 > py) and px < x1 + (py - y1) * (x2 - x1) / (y2 - y1):
            inside = not inside
        j = i
    return inside


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('on'); ap.add_argument('off'); ap.add_argument('mask')
    ap.add_argument('--threshold', type=int, default=40)
    ap.add_argument('--out', default='')
    a = ap.parse_args()
    meta_on, on = load(a.on)
    _, off = load(a.off)
    mask = json.load(open(a.mask, encoding='utf-8'))
    overlays = []
    worst = 0.0
    for vi, eye in enumerate(('left', 'right')):
        fov = meta_on['views'][vi]['fovDeg']
        tl, tr = math.tan(math.radians(fov['l'])), math.tan(math.radians(fov['r']))
        tu, td = math.tan(math.radians(fov['u'])), math.tan(math.radians(fov['d']))
        loop = [tuple(p) for p in mask['views'][vi]['lineLoop']['vertices']]
        A, B = on[eye], off[eye]
        w, h = A.size
        pa, pb = A.load(), B.load()
        ov = A.copy(); po = ov.load()
        n_in = n_out = c_in = c_out = 0
        for y in range(0, h):
            ty = tu - (y + 0.5) / h * (tu - td)
            for x in range(0, w):
                tx = tl + (x + 0.5) / w * (tr - tl)
                d = max(abs(pa[x, y][k] - pb[x, y][k]) for k in range(3))
                changed = d > a.threshold
                if point_in_poly(tx, ty, loop):
                    n_in += 1; c_in += changed
                else:
                    n_out += 1; c_out += changed
                if changed:
                    po[x, y] = (255, 0, 0)
        dr = ImageDraw.Draw(ov)
        pts = [((px - tl) / (tr - tl) * w, (tu - py) / (tu - td) * h) for px, py in loop]
        dr.line(pts + [pts[0]], fill=(0, 255, 0), width=2)
        overlays.append(ov)
        pin = 100.0 * c_in / max(1, n_in); pout = 100.0 * c_out / max(1, n_out)
        worst = max(worst, pin)
        print(f'{eye}: inside visible loop {n_in} px, changed {pin:.3f} %; outside (hidden) {n_out} px, changed {pout:.2f} %')
    if a.out:
        W = sum(o.size[0] for o in overlays); H = max(o.size[1] for o in overlays)
        sbs = Image.new('RGB', (W, H)); x = 0
        for o in overlays:
            sbs.paste(o, (x, 0)); x += o.size[0]
        sbs.save(a.out)
        print('overlay', a.out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
