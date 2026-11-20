"""Summarise complete Present-timing windows inside the runner's unpaused interval."""
import argparse
import json
from pathlib import Path
import re


def report(folder):
    interval = json.loads((folder / 'timing-window.json').read_text(encoding='utf-8-sig'))
    windows = []
    for line in (folder / 'RaptureVR.log').read_text(errors='replace').splitlines():
        if not line.startswith('timing: '):
            continue
        values = dict(re.findall(r'(\w+)=([^\s]+)', line))
        for key in values:
            values[key] = int(values[key], 16) if values[key].startswith('0x') else float(values[key])
        if values['startTick'] >= interval['startTick'] and values['endTick'] <= interval['endTick']:
            windows.append(values)
    if not windows:
        raise SystemExit('No complete timing windows inside the stable-scene measurement interval')
    valid = [w for w in windows if w['nonSOk'] == 0 and w['unretained'] == 0]
    if len(valid) < 2:
        raise SystemExit('Insufficient valid timing windows: check Present results and sample retention')
    frames = sum(w['frames'] for w in valid)
    weighted = lambda key: sum(w[key] * w['frames'] for w in valid) / frames
    result = dict(stable_interval=interval, windows=windows, valid_windows=len(valid),
        frames=frames, present_fps=1000 / weighted('meanMs'), mean_frame_ms=weighted('meanMs'),
        worst_window_p95_ms=max(w['p95Ms'] for w in valid), worst_window_p99_ms=max(w['p99Ms'] for w in valid),
        mean_present_ms=weighted('presentMeanMs'), render_thread_cpu_ms_per_frame=weighted('threadCpuMsPerFrame'),
        all_process_cpu_ms_per_frame=weighted('processCpuMsPerFrame'),
        warning='Present calls and CPU deltas, not GPU busy, displayed FPS, OpenXR timing or headset acceptance.')
    (folder / 'timing-report.json').write_text(json.dumps(result, indent=2))
    print(json.dumps(result, indent=2))
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    report(parser.parse_args().folder)
