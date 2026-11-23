"""E071: apply the own TAA sharpening pass (src/eye_aa.cpp `pssharp`) offline to raw simulator captures taken WITHOUT
sharpening, so several sharpening amounts/overshoots can be compared from one lab run.

Exact because the sharpening pass is a pure post-process: the TAA history is written unsharpened and the pass reads
only the history (4-neighbour cross) -> r = c + a * (4c - n - s - w - e) / 4, clamped to [min - o*(max-min),
max + o*(max-min)] of the cross, per RGB channel on the UNORM values (same encoding as the submitted 8-bit image).
Differences to the GPU: 8-bit input instead of the 10-bit history, crop borders replicate (1 px), and in Quality with
frame generation the synthesized frames are sharpened after synthesis here (on the GPU before) - validate the chosen
variant with one real run.

Writes <out>/<run>-a<amount x100>-o<overshoot %>/sim/capture/<same names>.png and copies RaptureVR.log, so
tools/sharpness_compare.py and tools/flicker_motion.py read the variants like runs.
Usage: python tools/sharpen_variants.py <out-dir> <run> <amount>:<overshoot%>[:<knee>] [...]  (knee 0..1 = contrast-adaptive)
"""
import shutil
import sys
from pathlib import Path

import numpy as np
from PIL import Image


def sharpen(img, a, o, k=0.0):
    x = img.astype(np.float32) / 255.0
    p = np.pad(x, ((1, 1), (1, 1), (0, 0)), mode='edge')
    c, n, s, w, e = p[1:-1, 1:-1], p[:-2, 1:-1], p[2:, 1:-1], p[1:-1, :-2], p[1:-1, 2:]
    mn = np.minimum(c, np.minimum(np.minimum(n, s), np.minimum(w, e)))
    mx = np.maximum(c, np.maximum(np.maximum(n, s), np.maximum(w, e)))
    rng = mx - mn
    if k > 0:   # contrast-adaptive: full amount on low-contrast detail, none where the cross range reaches k
        a = a * np.clip(1.0 - rng.max(axis=2, keepdims=True) / k, 0.0, 1.0)
    r = c + a * (4 * c - n - s - w - e) * 0.25
    g = rng * o
    r = np.clip(r, mn - g, mx + g)
    return np.clip(np.rint(r * 255.0), 0, 255).astype(np.uint8)


def main(argv):
    out, run, specs = Path(argv[0]), Path(argv[1]), argv[2:]
    files = sorted((run / 'sim' / 'capture').glob('*_raw_*.png'))
    for spec in specs:
        v = [float(x) for x in spec.split(':')]
        a, o, k = v[0], v[1], (v[2] if len(v) > 2 else 0.0)
        dst = out / (f"{run.name}-a{round(a * 100)}-o{round(o)}" + (f"-k{round(k * 100)}" if k else ''))
        cap = dst / 'sim' / 'capture'
        cap.mkdir(parents=True, exist_ok=True)
        shutil.copy(run / 'RaptureVR.log', dst / 'RaptureVR.log')
        for f in files:
            img = np.asarray(Image.open(f).convert('RGB'))
            Image.fromarray(img if a <= 0 else sharpen(img, a, o / 100.0, k)).save(cap / f.name)
        print(dst, len(files), 'frames')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
