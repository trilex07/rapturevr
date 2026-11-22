"""E059: stability report of a run at headset pacing (sim 'pace free' = 90 Hz, or a real headset log).

Sums the 10 s windows after the scene start (scene-tick.txt; or all windows with projected frames when absent):
  xr-timing  frames, intervals>12.5ms / >20ms (submit-to-submit: late / missed frames at 90 Hz)
  gpu-prof   gpuFrame mean, frames with gpuFrame > 10.0 / > 11.1 ms, sceneToScene > 11.1 ms
  readback-small forced waits (each one 8-12 ms on the render thread), xr-capture async pairs
Usage: python tools/sim_walk_report.py <run-dir-or-RaptureVR.log> [...] [--from S] [--to S]
"""
import re
import sys
from pathlib import Path


def report(path, t_from, t_to):
    p = Path(path)
    log = p / 'RaptureVR.log' if p.is_dir() else p
    tick0 = None
    st = (p / 'scene-tick.txt') if p.is_dir() else None
    if st and st.exists():
        tick0 = int(st.read_text().split()[0])
    rows = log.read_text(errors='replace').splitlines()
    acc = dict(win=0, frames=0, late12=0, late20=0, gpuN=0, gpuSum=0.0, over10=0, over11=0, s2s=0, s2sOver=0, forced=0, stale=0,
               fresh=0, pairs=0, gpuMax=0.0, waitMax=0.0)
    in_window = False
    last_tick = None
    for line in rows:
        m = re.match(r'gpu-prof: tick=(\d+) frames=(\d+)', line)
        if m:
            last_tick = int(m.group(1))
            in_window = tick0 is None or (t_from * 1000 <= last_tick - tick0 <= t_to * 1000)
            if not in_window:
                continue
            g = re.search(r'gpuFrame=([\d.]+)/([\d.]+)', line)
            if g:
                acc['gpuN'] += int(m.group(2)); acc['gpuSum'] += float(g.group(1)) * int(m.group(2)); acc['gpuMax'] = max(acc['gpuMax'], float(g.group(2)))
            o = re.search(r'gpuFrame>10.0=(\d+) >11.1=(\d+) sceneToScene>11.1=(\d+)/(\d+)', line)
            if o:
                acc['over10'] += int(o.group(1)); acc['over11'] += int(o.group(2)); acc['s2sOver'] += int(o.group(3)); acc['s2s'] += int(o.group(4))
            acc['win'] += 1
            continue
        if not in_window:
            continue
        m = re.match(r'xr-timing: frames=(\d+).*waitFrame=[\d.]+/([\d.]+).*?(?:intervals>12.5ms=(\d+) >20ms=(\d+))?$', line)
        if m:
            acc['frames'] += int(m.group(1))
            if m.group(3):
                acc['late12'] += int(m.group(3)); acc['late20'] += int(m.group(4))
            continue
        m = re.match(r'readback-small: fresh=(\d+) stale=(\d+) forced=(\d+)', line)
        if m:
            acc['fresh'] += int(m.group(1)); acc['stale'] += int(m.group(2)); acc['forced'] += int(m.group(3))
            continue
        m = re.match(r'xr-capture: async pairs started=(\d+)', line)
        if m:
            acc['pairs'] = int(m.group(1))
    f = max(1, acc['frames'])
    g = max(1, acc['gpuN'])
    print(f"{p.name}: windows {acc['win']}, frames {acc['frames']} ({acc['frames'] / max(1, acc['win']) / 10:.1f} fps); "
          f"late >12.5 ms {acc['late12']} ({acc['late12'] / f * 100:.2f} %), missed >20 ms {acc['late20']} ({acc['late20'] / f * 100:.2f} %); "
          f"GPU mean {acc['gpuSum'] / g:.2f} ms, >10.0 {acc['over10'] / g * 100:.2f} %, >11.1 {acc['over11'] / g * 100:.2f} % "
          f"(sceneToScene >11.1 {acc['s2sOver'] / max(1, acc['s2s']) * 100:.2f} %), GPU max {acc['gpuMax']:.1f}; "
          f"readback-small forced {acc['forced']} (fresh {acc['fresh']}, stale {acc['stale']}); async pairs {acc['pairs']}")


def main(argv):
    t_from, t_to = 0.0, 1e9
    paths = []
    i = 0
    while i < len(argv):
        if argv[i] == '--from':
            t_from = float(argv[i + 1]); i += 2; continue
        if argv[i] == '--to':
            t_to = float(argv[i + 1]); i += 2; continue
        paths.append(argv[i]); i += 1
    for p in paths:
        report(p, t_from, t_to)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
