"""E057: per-pixel flicker map (share of frame pairs with |dL| > 12) for one evidence/tag/eye, saved as PNG next to a
frame of the sequence: <evidence>/flicker-<tag>-<eye>.png (left: frame, right: map, red = flickers in >= 25 % pairs)."""
import sys
from pathlib import Path
import numpy as np
from PIL import Image
sys.path.insert(0, str(Path(__file__).parent))
from flicker_metric import frames, pairs, luma

ev, tag = Path(sys.argv[1]), sys.argv[2] if len(sys.argv) > 2 else 'static'
for eye in ('left', 'right'):
    seq = frames(ev / 'sim' / 'capture', tag, eye)
    ps = pairs(seq)
    if not ps:
        continue
    acc = None
    for a, b in ps:
        o = (np.abs(luma(b[1]) - luma(a[1])) > 12).astype(np.float32)
        acc = o if acc is None else acc + o
    share = acc / len(ps)
    img = np.asarray(Image.open(seq[0][1]).convert('RGB')).copy()
    heat = np.zeros_like(img)
    heat[..., 0] = np.clip(share * 4 * 255, 0, 255).astype(np.uint8)
    heat[..., 1] = np.clip(share * 255, 0, 255).astype(np.uint8)
    Image.fromarray(np.concatenate([img, heat], axis=1)).save(ev / f'flicker-{tag}-{eye}.png')
    print(eye, 'pixels >=25%:', round(float((share >= 0.25).mean() * 100), 3), '%')
