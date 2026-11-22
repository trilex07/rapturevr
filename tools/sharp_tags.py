"""E063: mean |Laplacian| of the luma (fine detail) of the simulator's raw left-eye centre crops per tag, every 4th frame.
Same eye size and script only. Usage: python tools/sharp_tags.py <evidence> [...]"""
import sys
from pathlib import Path
import numpy as np
sys.path.insert(0, str(Path(__file__).parent))
from flicker_metric import frames, luma  # noqa: E402


def lap(a):
    return np.abs(4 * a[1:-1, 1:-1] - a[:-2, 1:-1] - a[2:, 1:-1] - a[1:-1, :-2] - a[1:-1, 2:]).mean()


tags = ['static', 'yaw', 'turn', 'walk']
print(f"{'evidence':22}" + ''.join(f'{t:>8}' for t in tags))
for ev in sys.argv[1:]:
    row = []
    for t in tags:
        seq = frames(Path(ev) / 'sim' / 'capture', t, 'left')
        row.append(f"{np.mean([lap(luma(f)) for _, f in seq[::4]]):8.2f}" if seq else f"{'-':>8}")
    print(f"{Path(ev).name:22}" + ''.join(row))
