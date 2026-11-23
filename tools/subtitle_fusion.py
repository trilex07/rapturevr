# E069: angular placement of the subtitle line in a same-frame eye pair (raw canted captures, --raw geometry as
# stereo_missing.py: cant ±9.05°, half-tangents 1.302 x 1.329, times an optional overscan factor) or a simulator
# composited pair (--sim: xrsim shot, half-tangents from argv). Reports for each eye the head-frame yaw/pitch of the
# text's left end, right end and centre, and the binocular mismatch: vertical disparity at both ends and the change of
# horizontal disparity along the line (0 = the line lies on one fronto-parallel plane, both eyes agree).
# usage: python tools/subtitle_fusion.py left.bmp right.bmp [y0 y1 band fractions] [overscan] [--sim cant halfW halfH]
import sys, math
import numpy as np
from PIL import Image
a = [x for x in sys.argv[1:]]
sim = '--sim' in a
if sim:
    i = a.index('--sim'); cant, hw, hh = float(a[i+1]), float(a[i+2]), float(a[i+3]); a = a[:i]
else:
    cant, hw, hh = 9.05, 1.302, 1.329
L, R = a[0], a[1]
y0 = float(a[2]) if len(a) > 2 else 0.5; y1 = float(a[3]) if len(a) > 3 else 0.98
k = float(a[4]) if len(a) > 4 else 1.0
hw *= k; hh *= k
def text_box(path):
    im = np.asarray(Image.open(path).convert('RGB')).astype(int)
    h, w = im.shape[:2]
    band = im[int(h*y0):int(h*y1)]
    m = (band.min(axis=2) > 232) & (np.ptp(band, axis=2) < 25)
    rows = np.where(m.sum(axis=1) > 3)[0]
    if len(rows) == 0: return None
    # largest run of text rows
    runs, s = [], rows[0]
    for p, q in zip(rows, rows[1:]):
        if q != p + 1: runs.append((s, p)); s = q
    runs.append((s, rows[-1])); r0, r1 = max(runs, key=lambda r: (m[r[0]:r[1]+1].sum()))
    cols = np.where(m[r0:r1+1].sum(axis=0) > 0)[0]
    # glyph columns cluster with gaps of a few px (word spaces < 2 % of the width); other white things lie apart
    gap = max(8, int(0.02*w)); cl, s0 = [], cols[0]
    for p, q in zip(cols, cols[1:]):
        if q - p > gap: cl.append((s0, p)); s0 = q
    cl.append((s0, cols[-1])); c0, c1 = max(cl, key=lambda c: m[r0:r1+1, c[0]:c[1]+1].sum())
    return c0/w, c1/w, (int(h*y0)+r0)/h, (int(h*y0)+r1)/h
def head_dir(eye_sign, u, v):
    tx = -hw + u*2*hw; ty = hh - v*2*hh
    c = math.radians(cant*eye_sign)
    x, y, z = tx, ty, -1.0
    hx = x*math.cos(c) + z*math.sin(c); hz = -x*math.sin(c) + z*math.cos(c)
    return math.degrees(math.atan2(hx, -hz)), math.degrees(math.atan2(y, math.hypot(hx, hz)))
bl, br = text_box(L), text_box(R)
if not bl or not br: print('no text found', bl, br); sys.exit(1)
out = {}
for name, b, sgn in (('left', bl, 1), ('right', br, -1)):
    vm = (b[2]+b[3])/2
    out[name] = [head_dir(sgn, b[0], vm), head_dir(sgn, b[1], vm), head_dir(sgn, (b[0]+b[1])/2, vm)]
    print(f"{name}: box u {b[0]:.3f}-{b[1]:.3f} v {b[2]:.3f}-{b[3]:.3f}; ends yaw/pitch " + ', '.join(f"{y:+.2f}/{p:+.2f}" for y, p in out[name]))
dl = out['left'][0][0] - out['right'][0][0]; dr = out['left'][1][0] - out['right'][1][0]
print(f"horizontal disparity left end {dl:+.2f} deg, right end {dr:+.2f} deg (change along the line {abs(dl-dr):.2f}); "
      f"vertical disparity left end {out['left'][0][1]-out['right'][0][1]:+.2f}, right end {out['left'][1][1]-out['right'][1][1]:+.2f} deg; "
      f"line width {out['left'][1][0]-out['left'][0][0]:.1f} deg, centre pitch {out['left'][2][1]:+.1f} deg")
