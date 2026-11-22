"""E059: check the foveation lens-ellipse cull (FoveationLensCull) against the runtime's real visibility mask.

Input: JSON from build/Release/xr_visibility_mask.exe (SteamVR, XR_KHR_visibility_mask, view-space tangents on z=-1).
The mod's canted eyes (VrCameraCanted=1) render a symmetric frustum turned outward by the centre of the eye's lens FOV;
foveation's lens = rendered frustum, and the cull ellipse has half-axes = rendered half-tangents x pct/100 (fovea_math.h
ZoneIndex). Every visible-area boundary point (line loop) is moved into the canted frame and tested against the ellipse;
the visible region lies inside the convex hull of its loop, so max(e) <= 1 means nothing visible is culled.
Also reports the share of rendered tiles culled and the share of hidden-mask area they cover (raster 16x16 tiles).
Usage: python tools/lens_cull_check.py test-output/e59/visibility-mask.json [--size 2400x2448] [--pct 100 110 120]
"""
import argparse, json, math, sys


def to_canted(x, y, yaw):
    # direction (x, y, -1) in the view frame -> tangents in a frame turned by `yaw` (radians, + = to the right).
    fx, fz = math.sin(yaw), -math.cos(yaw)
    rx, rz = math.cos(yaw), math.sin(yaw)
    df = x * fx + (-1.0) * fz
    return (x * rx + (-1.0) * rz) / df, y / df


def point_in_poly(px, py, poly):
    inside = False
    n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]; x2, y2 = poly[(i + 1) % n]
        if (y1 > py) != (y2 > py):
            xi = x1 + (py - y1) * (x2 - x1) / (y2 - y1)
            if px < xi:
                inside = not inside
    return inside


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('mask')
    ap.add_argument('--size', default='2400x2448')
    ap.add_argument('--pct', type=float, nargs='*', default=[100, 105, 110, 115, 120])
    a = ap.parse_args()
    w, h = (int(v) for v in a.size.split('x'))
    data = json.load(open(a.mask, encoding='utf-8'))
    for v in data['views']:
        loop = [tuple(p) for p in v['lineLoop']['vertices']]
        xs = [p[0] for p in loop]; ys = [p[1] for p in loop]
        l, r, u, d = min(xs), max(xs), max(ys), min(ys)
        yaw = (math.atan(r) + math.atan(l)) / 2.0           # centre of the horizontal lens span
        half_h = (math.atan(r) - math.atan(l)) / 2.0
        tx_half = math.tan(half_h)
        # vertical half-tangent of the rendered frustum: the mod uses the runtime's up/down (symmetric +-53 deg on PSVR2)
        ty_half = max(abs(u), abs(d))
        canted = [to_canted(x, y, yaw) for x, y in loop]
        cty = max(abs(p[1]) for p in canted)
        print(f"view {v['view']}: lens L{math.degrees(math.atan(l)):.2f} R{math.degrees(math.atan(r)):.2f} "
              f"U{math.degrees(math.atan(u)):.2f} D{math.degrees(math.atan(d)):.2f} deg; cant {math.degrees(yaw):+.2f} deg; "
              f"rendered half-tangents x{tx_half:.3f} y{ty_half:.3f} (loop max |y'| {cty:.3f}); loop points {len(loop)}")
        # hidden share of the rendered frame (tile centres) and culled share per pct
        tw, th = (w + 15) // 16, (h + 15) // 16
        visible_tiles = []
        for ty in range(th):
            for tx in range(tw):
                px = min(1.0, (tx * 16 + 8) / w); py = min(1.0, (ty * 16 + 8) / h)
                cx = -tx_half + px * 2 * tx_half; cy = ty_half - py * 2 * ty_half
                visible_tiles.append(point_in_poly(cx, cy, canted))
        n = len(visible_tiles); vis = sum(visible_tiles)
        print(f"  tiles {tw}x{th}: visible {vis / n * 100:.1f} %, hidden {100 - vis / n * 100:.1f} %")
        for pct in a.pct:
            hx, hy = tx_half * pct / 100, ty_half * pct / 100
            emax = max((x / hx) ** 2 + (y / hy) ** 2 for x, y in canted)
            worst = max(canted, key=lambda p: (p[0] / hx) ** 2 + (p[1] / hy) ** 2)
            culled = culled_visible = 0
            i = 0
            for ty in range(th):
                for tx in range(tw):
                    px = min(1.0, (tx * 16 + 8) / w); py = min(1.0, (ty * 16 + 8) / h)
                    cx = -tx_half + px * 2 * tx_half; cy = ty_half - py * 2 * ty_half
                    if (cx / hx) ** 2 + (cy / hy) ** 2 > 1:
                        culled += 1
                        if visible_tiles[i]:
                            culled_visible += 1
                    i += 1
            print(f"  ellipse {pct:.0f} %: max e on visible boundary {emax:.3f} ({'nothing visible culled' if emax <= 1 else 'CUTS VISIBLE AREA'}"
                  f", worst point x'={worst[0]:+.3f} y'={worst[1]:+.3f}); culled tiles {culled / n * 100:.1f} % of frame, "
                  f"{(culled - culled_visible) / max(1, n - vis) * 100:.1f} % of hidden area, visible tiles culled {culled_visible}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
