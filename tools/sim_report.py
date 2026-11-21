"""E057: one table row per sim run (tools/sim-run.ps1 + tools/sim-std-script.txt).

Performance: gpu-prof windows whose end tick lies 15-38.5 s after the scene start (scene-tick.txt), i.e. inside the
run's own pace (turbo = no frame cap). Columns: fps (frames per window / 10 s), GPU ms per phase (mean of window
means), CPU eye0+eye1 (render-thread submission time between the marks).
Flicker: tools/flicker_metric.py on the 90 Hz sequences recorded after 40 s.
Usage: python tools/sim_report.py test-output/matrix/<run> ... [--md]
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import flicker_metric  # noqa: E402

PH = ['eye0', 'eye1+post+desk', 'eye1+post', 'desk', 'copy', 'fxaa', 'mirror', 'gpuFrame', 'sceneToScene']


def perf(ev):
    log = ev / 'RaptureVR.log'
    tick_file = ev / 'scene-tick.txt'
    if not log.exists():
        return None
    text = tick_file.read_text().strip() if tick_file.exists() else ''
    t0 = int(text) if text.isdigit() else None
    lines = [l for l in log.read_text(errors='replace').splitlines() if l.startswith('gpu-prof: tick=')]
    if t0 is None:
        # Runs before the tick fix: the scene windows are the ones with eye marks; skip the first (partial), take the
        # next two (about 10-30 s after the scene start, before the 40 s switch to 90 Hz pacing).
        lines = [l for l in lines if ' eye0=' in l][1:3]
    rows = []
    for line in lines:
        m = re.match(r'gpu-prof: tick=(\d+) frames=(\d+)', line)
        if t0 is not None and not (15000 <= int(m.group(1)) - t0 <= 38500):
            continue
        gpu, cpu = line.split('| CPU')
        vals = {k: float(v) for k, v in re.findall(r' ([a-zA-Z0-9+]+)=([0-9.]+)/', gpu)}
        cvals = {k: float(v) for k, v in re.findall(r' ([a-zA-Z0-9+]+)=([0-9.]+)/', cpu)}
        vals['frames'] = int(m.group(2))
        if 'eye1+post' in vals:   # series 2+: desktop compositor split off
            vals['eye1+post+desk'] = vals['eye1+post'] + vals.get('desk', 0)
        vals['cpuEyes'] = cvals.get('eye0', 0) + cvals.get('eye1+post+desk', cvals.get('eye1+post', 0) + cvals.get('desk', 0))
        rows.append(vals)
    if not rows:
        return None
    out = {k: sum(r.get(k, 0) for r in rows) / len(rows) for k in PH + ['cpuEyes']}
    out['fps'] = sum(r['frames'] for r in rows) / len(rows) / 10.0
    out['windows'] = len(rows)
    size = re.findall(r'eye images resized to (\d+x\d+)', log.read_text(errors='replace'))
    out['eyes'] = size[-1] if size else '?'
    return out


def main(argv):
    md = '--md' in argv
    argv = [a for a in argv if a != '--md']
    head = ['run', 'eyes', 'win', 'fps', 'gpuFrame', 'eye0', 'eye1+p+d', 'desk', 'fxaa', 'copy', 'mirror', 'cpuEyes',
            'tdiffL', 'tdiffR', 'flick%L', 'flick%R', 'hfL', 'hfR', 'yawresL', 'yawresR', 'ynormL', 'ynormR']
    print(('| ' + ' | '.join(head) + ' |') if md else ' '.join(f'{h:>9}' for h in head))
    if md:
        print('|' + '---|' * len(head))
    for a in argv:
        ev = Path(a)
        p = perf(ev)
        f = flicker_metric.analyse(ev)

        def fm(eye, kind, key):
            d = f[eye][kind]
            return f'{d[key]:.3f}' if d else '-'
        cells = [ev.name]
        if p:
            cells += [p['eyes'], str(p['windows']), f"{p['fps']:.1f}", f"{p['gpuFrame']:.2f}", f"{p['eye0']:.2f}",
                      f"{p['eye1+post+desk']:.2f}", f"{p['desk']:.2f}" if p['desk'] else '-', f"{p['fxaa']:.3f}", f"{p['copy']:.3f}", f"{p['mirror']:.3f}", f"{p['cpuEyes']:.2f}"]
        else:
            cells += ['-'] * 11
        cells += [fm('left', 'static', 'tdiff'), fm('right', 'static', 'tdiff'), fm('left', 'static', 'flick%'),
                  fm('right', 'static', 'flick%'), fm('left', 'static', 'hfdiff'), fm('right', 'static', 'hfdiff'),
                  fm('left', 'yaw', 'yawres'), fm('right', 'yaw', 'yawres'), fm('left', 'yaw', 'yawnorm'), fm('right', 'yaw', 'yawnorm')]
        print(('| ' + ' | '.join(cells) + ' |') if md else ' '.join(f'{c:>9}' for c in cells))


if __name__ == '__main__':
    main(sys.argv[1:])
