"""E066: quality report of frame-generation captures (XrFrameGenCapture): fg-<pid>-<tick>-{P,S,N}-{left,right}.bmp.

P = engine frame N-1, S = synthesized frame (t = 0.5) shown in the period before N, N = newest engine frame.
There is no true intermediate frame at L2 (the game renders 45 fps), so the report gives:
  * PSNR(P,N)         - how much the picture changes between engine frames (the error a repeat makes, roughly x2)
  * PSNR(S,P), (S,N)  - S should sit between both: each clearly above PSNR(P,N) when there is motion
  * PSNR(S, (P+N)/2)  - distance from a plain blend (a high value = synthesis ~ blend, i.e. little motion)
  * stereo: mean |left - right| of S vs of N (S built from the same pair for both eyes -> similar disparity level),
    and the per-eye left/right luminance difference in UI rectangles if given (--rect x0,y0,x1,y1 in eye pixels).
Usage: python tools/fg_capture_report.py <captures-dir> [--rect x0,y0,x1,y1 ...]
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image


def load(p):
    return np.asarray(Image.open(p).convert('RGB'), dtype=np.float32)


def psnr(a, b, mask=None):
    d = (a - b) ** 2
    if mask is not None:
        d = d[mask]
    m = float(d.mean()) if d.size else 0.0
    return 99.0 if m <= 1e-9 else 10.0 * np.log10(255.0 ** 2 / m)


def main(argv):
    root = Path(argv[1])
    rects = []
    for i, a in enumerate(argv):
        if a == '--rect' and i + 1 < len(argv):
            rects.append(tuple(int(v) for v in argv[i + 1].split(',')))
    sets = sorted({p.name.rsplit('-', 2)[0] for p in root.glob('fg-*-S-left.bmp')})
    if not sets:
        print('no fg-*-S-left.bmp in', root)
        return 1
    print('set                         eye   P-N    S-P    S-N    S-blend  |L-R| S / N' + ('   rects S-N' if rects else ''))
    for s in sets:
        for eye in ('left', 'right'):
            files = {k: root / f'{s}-{k}-{eye}.bmp' for k in 'PSN'}
            if not files['S'].exists() or not files['N'].exists():
                continue
            S, N = load(files['S']), load(files['N'])
            P = load(files['P']) if files['P'].exists() else None
            line = f'{s:27s} {eye:5s}'
            if P is not None:
                line += f' {psnr(P, N):6.2f} {psnr(S, P):6.2f} {psnr(S, N):6.2f} {psnr(S, (P + N) / 2):7.2f}'
            else:
                line += f'   (no P)      {psnr(S, N):6.2f}        '
            other = 'right' if eye == 'left' else 'left'
            so, no = root / f'{s}-S-{other}.bmp', root / f'{s}-N-{other}.bmp'
            if eye == 'left' and so.exists() and no.exists():
                line += f'  {np.abs(S - load(so)).mean():6.2f} / {np.abs(N - load(no)).mean():6.2f}'
            if rects:
                m = np.zeros(S.shape[:2], bool)
                for x0, y0, x1, y1 in rects:
                    m[y0:y1, x0:x1] = True
                line += f'   {psnr(S, N, m):6.2f}'
            print(line)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
