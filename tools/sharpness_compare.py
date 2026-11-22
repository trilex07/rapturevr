"""E059: sharpness of the eye image at different render sizes, from the simulator's raw centre crops (768x768 pixels of
the submitted eye image, no resampling: <run>/sim/capture/static_f*_raw_left.png).

The crops of different eye sizes cover different angles (768 px of a 2272-px eye span more degrees than 768 px of a
2672-px eye), so every crop is cut to the angular window of the largest eye size and resampled (bicubic, like a
compositor) to the same 768 px. Metric: mean |Laplacian| of the luma (higher = more fine detail reaches the panel), averaged
over the static frames. Output: a mosaic of 2x zoomed centre patches, one column per run.
Usage: python tools/sharpness_compare.py <out.png> <run> [<run> ...]
"""
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image


def eye_width(run):
    log = Path(run) / 'RaptureVR.log'
    m = re.search(r'eye-size: real eye images (\d+)x(\d+)', log.read_text(errors='replace')) if log.exists() else None
    if m:
        return int(m.group(1))
    m = re.search(r'swapchain 0 created (\d+)x(\d+)', (Path(run) / 'sim' / 'xrsim.log').read_text(errors='replace'))
    return int(m.group(1))


def lap(a):
    return np.abs(4 * a[1:-1, 1:-1] - a[:-2, 1:-1] - a[2:, 1:-1] - a[1:-1, :-2] - a[1:-1, 2:]).mean()


def main(argv):
    out, runs = argv[0], argv[1:]
    widths = {r: eye_width(r) for r in runs}
    wmax = max(widths.values())
    patches, rows = [], []
    for r in runs:
        files = sorted((Path(r) / 'sim' / 'capture').glob('static_f*_raw_left.png'))[:12]
        w = widths[r]
        side = round(768 * w / wmax)            # pixels of this eye spanning the largest eye's 768-px window
        vals = []
        first = None
        for f in files:
            img = Image.open(f).convert('L')
            c = (img.width - side) // 2
            crop = img.crop((c, c, c + side, c + side)).resize((768, 768), Image.BICUBIC)
            a = np.asarray(crop, dtype=np.float32)
            vals.append(lap(a))
            if first is None:
                first = crop
        rows.append((Path(r).name, w, float(np.mean(vals)) if vals else float('nan'), len(vals)))
        if first is not None:
            z = first.crop((256, 256, 512, 512)).resize((512, 512), Image.NEAREST)
            patches.append(z)
    for name, w, v, n in rows:
        print(f"{name}: eye width {w} ({w / 2672 * 100:.0f} % of SteamVR 100 %), mean |Laplacian| {v:.3f} over {n} frames")
    if patches:
        mosaic = Image.new('L', (512 * len(patches), 512))
        for i, p in enumerate(patches):
            mosaic.paste(p, (512 * i, 0))
        mosaic.save(out)
        print('mosaic', out)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
