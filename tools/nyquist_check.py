"""E063: is the submitted eye image 1:1 with the engine's render (no up-scaling on the way)? An image up-scaled by s has
almost no energy above 0.5/s cycles per pixel. Prints the share of spectral energy (luma, Hann window, DC removed) in
radial frequency bands of the simulator's raw centre crops; for 1:1 rendering the 0.40-0.50 band keeps a few per cent,
like the 0.30-0.40 band scaled down. Usage: python tools/nyquist_check.py <evidence> [tag]"""
import sys
from pathlib import Path
import numpy as np
sys.path.insert(0, str(Path(__file__).parent))
from flicker_metric import frames, luma  # noqa: E402

ev, tag = Path(sys.argv[1]), sys.argv[2] if len(sys.argv) > 2 else 'static'
seq = frames(ev / 'sim' / 'capture', tag, 'left')[:4]
acc = None
for _, f in seq:
    a = luma(f); a = a - a.mean()
    w = np.hanning(a.shape[0])[:, None] * np.hanning(a.shape[1])[None, :]
    p = np.abs(np.fft.fft2(a * w)) ** 2
    acc = p if acc is None else acc + p
fy = np.fft.fftfreq(acc.shape[0])[:, None]; fx = np.fft.fftfreq(acc.shape[1])[None, :]
r = np.sqrt(fx ** 2 + fy ** 2)
tot = acc[(r > 0.02) & (r <= 0.5)].sum()
for lo, hi in [(0.02, 0.1), (0.1, 0.2), (0.2, 0.3), (0.3, 0.4), (0.4, 0.5)]:
    print(f'{ev.name} {lo:.2f}-{hi:.2f} cyc/px: {acc[(r > lo) & (r <= hi)].sum() / tot * 100:6.2f} %')
