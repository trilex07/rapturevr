"""Summarise a stable-scene PresentMon CSV; keep application and display metrics separate."""
import argparse
import csv
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
import statistics


def numbers(rows, column):
    result = []
    for row in rows:
        try:
            value = float(row.get(column, ''))
        except (ValueError, TypeError):
            continue
        if math.isfinite(value) and value >= 0:
            result.append(value)
    return result


def percentile(values, fraction):
    ordered = sorted(values)
    point = (len(ordered) - 1) * fraction
    low = int(point)
    high = min(low + 1, len(ordered) - 1)
    return ordered[low] + (ordered[high] - ordered[low]) * (point - low)


def summarise(path):
    with path.open(encoding='utf-8-sig', newline='') as stream:
        rows = list(csv.DictReader(stream))
    if not rows:
        raise ValueError('Empty PresentMon CSV')
    groups = defaultdict(list)
    for row in rows:
        groups[row.get('SwapChainAddress', 'unknown')].append(row)
    reports = []
    for address, frames in sorted(groups.items(), key=lambda pair: len(pair[1]), reverse=True):
        # The first record can span capture startup; do not use it as a steady frame.
        sample = frames[1:]
        metrics = {}
        for column in ('CPUFrameTime', 'CPUBusy', 'CPUWait', 'GPUBusy', 'GPUTime', 'GPUWait',
                       'GPULatency', 'DisplayLatency', 'DisplayedTime', 'MsBetweenPresents',
                       'MsInPresentAPI', 'MsUntilRenderComplete', 'MsBetweenDisplayChange'):
            values = numbers(sample, column)
            if values:
                metrics[column] = dict(samples=len(values), mean_ms=statistics.mean(values),
                    p50_ms=percentile(values, .5), p95_ms=percentile(values, .95), p99_ms=percentile(values, .99))
        frame_column = next((c for c in ('CPUFrameTime', 'MsBetweenPresents') if c in metrics), None)
        application_fps = 1000 / metrics[frame_column]['mean_ms'] if frame_column and metrics[frame_column]['mean_ms'] else None
        frame_values = numbers(sample, frame_column) if frame_column else []
        reports.append(dict(swapchain=address, rows=len(frames), application_fps=application_fps,
            fraction_within_90fps_budget=(sum(v <= 1000 / 90 for v in frame_values) / len(frame_values)) if frame_values else None,
            metrics=metrics, sync_intervals=dict(Counter(r.get('SyncInterval', '?') for r in sample)),
            present_modes=dict(Counter(r.get('PresentMode', '?') for r in sample)),
            frame_types=dict(Counter(r.get('FrameType', '?') for r in sample))))
    result = dict(csv=str(path), warning='Application Present timings; not headset or engine CPU/GPU acceptance.', swapchains=reports)
    path.with_suffix('.report.json').write_text(json.dumps(result, indent=2))
    print(json.dumps(result, indent=2))
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('csv', type=Path)
    summarise(parser.parse_args().csv)
