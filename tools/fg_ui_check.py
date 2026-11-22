"""E068: HUD/subtitle protection in frame-generation captures. For each set (fg-<pid>-<tick>-{N,S,N1}-{eye}.bmp) and a
UI rectangle x0,y0,x1,y1 (eye pixels, from the `xr-fg: capture` log line): share of pixels where S equals N exactly and
PSNR(S,N) inside the rectangle vs outside, plus a text-crop strip N/S/N1 (left eye) for a visual check.
Usage: python tools/fg_ui_check.py <dir> x0,y0,x1,y1 [out.png]"""
import sys
from pathlib import Path
import numpy as np
from PIL import Image
def load(p): return np.asarray(Image.open(p).convert('RGB'), dtype=np.float32)
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m <= 1e-9 else 10 * np.log10(255 ** 2 / m)
root = Path(sys.argv[1]); x0, y0, x1, y1 = (int(v) for v in sys.argv[2].split(','))
sets = sorted({p.name.rsplit('-', 2)[0] for p in root.glob('fg-*-S-left.bmp')})
strips = []
print('set                      eye    rect: S==N %  PSNR(S,N)   outside: S==N %  PSNR(S,N)')
for s in sets:
    for eye in ('left', 'right'):
        S, N = load(root / f'{s}-S-{eye}.bmp'), load(root / f'{s}-N-{eye}.bmp')
        m = np.zeros(S.shape[:2], bool); m[y0:y1, x0:x1] = True
        eq = np.all(S == N, axis=2)
        print(f'{s:24s} {eye:5s}  {100 * eq[m].mean():10.1f}  {psnr(S[m], N[m]):9.2f}   {100 * eq[~m].mean():13.1f}  {psnr(S[~m], N[~m]):9.2f}')
    if len(sys.argv) > 3:
        row = [Image.open(root / f'{s}-{k}-left.bmp').convert('RGB').crop((x0, y0, x1, y1)) for k in ('N', 'S', 'N1') if (root / f'{s}-{k}-left.bmp').exists()]
        strips += row
if strips:
    W = Image.new('RGB', (strips[0].size[0], sum(r.size[1] for r in strips[:6])))
    y = 0
    for r in strips[:6]: W.paste(r, (0, y)); y += r.size[1]
    W.resize((W.size[0] // 2, W.size[1] // 2)).save(sys.argv[3])
