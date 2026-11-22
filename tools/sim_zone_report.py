"""E057 foveation-zones A/B report (tools/sim-batch.ps1 4th field 'zones=<list>'). The mod logs each switch
(`fovea: A/B zones -> A|B tick=T`, A = the INI zones, B = the list); gpu-prof windows (10 s, end tick) fully inside a
phase are averaged. The two 90 Hz flicker sequences (tags zab1, zab2) are assigned to the phase in force at the tick
of their `capture next` command (runner output); sequences within 1 s of a switch are left out.
Usage: python tools/sim_zone_report.py test-output/matrix/<run> ... [--md]
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from flicker_metric import frames, static_metrics  # noqa: E402
from sim_ab_report import windows  # noqa: E402


def analyse(ev):
    log = (ev / 'RaptureVR.log').read_text(errors='replace')
    sw = [(int(t), st) for st, t in re.findall(r'fovea: A/B zones -> ([AB]) tick=(\d+)', log)]
    zones = re.findall(r'fovea: (fixed|A/B alternative \(B\)) zones (.+?) \(NV', log)
    if len(sw) < 3:
        return None
    acc = {'A': [], 'B': []}
    for w in windows(log):
        start = w['end'] - 10000
        for i, (t, st) in enumerate(sw):
            nxt = sw[i + 1][0] if i + 1 < len(sw) else t + 20000
            if start >= t + 500 and w['end'] <= nxt:
                acc[st].append(w)
    res = {'zones': dict(zones)}
    for st in 'AB':
        if acc[st]:
            res[st] = {k: sum(x.get(k, 0) for x in acc[st]) / len(acc[st]) for k in ('gpuFrame', 'eye0', 'eye1+post', 'frames')}
            res[st]['n'] = len(acc[st])
    runner = ev.parent / f'{ev.name}.runner.txt'
    text = runner.read_text(errors='replace') if runner.exists() else ''
    for tag in ('zab1', 'zab2'):
        m = None
        lines = text.splitlines()
        for i, l in enumerate(lines):
            if f'capture tag {tag}' in l and i + 1 < len(lines):
                m = re.search(r'tick=(\d+) capture next', lines[i + 1])
        if not m:
            continue
        t = int(m.group(1))
        state = None
        for i, (st_t, st) in enumerate(sw):
            nxt = sw[i + 1][0] if i + 1 < len(sw) else st_t + 20000
            if st_t + 1000 <= t <= nxt - 1000:
                state = st
        if state:
            cap = ev / 'sim' / 'capture'
            res[f'flick{state}'] = (static_metrics(frames(cap, tag, 'left')), static_metrics(frames(cap, tag, 'right')))
    return res


def main(argv):
    md = '--md' in argv
    argv = [a for a in argv if a != '--md']
    head = ['run', 'B zones', 'nA', 'nB', 'gpuA', 'gpuB', 'dGPU', 'tdiffA L/R', 'tdiffB L/R', 'flick%A L/R', 'flick%B L/R']
    print(('| ' + ' | '.join(head) + ' |') if md else '  '.join(head))
    if md:
        print('|' + '---|' * len(head))
    for a in argv:
        ev = Path(a)
        r = analyse(ev)
        if not r or 'A' not in r or 'B' not in r:
            print(f'{ev.name}: no complete A/B'); continue

        def fl(st, key):
            v = r.get(f'flick{st}')
            return f"{v[0][key]:.3f}/{v[1][key]:.3f}" if v and v[0] and v[1] else '-'
        cells = [ev.name, r['zones'].get('A/B alternative (B)', '?'), str(r['A']['n']), str(r['B']['n']),
                 f"{r['A']['gpuFrame']:.2f}", f"{r['B']['gpuFrame']:.2f}", f"{r['B']['gpuFrame'] - r['A']['gpuFrame']:+.2f}",
                 fl('A', 'tdiff'), fl('B', 'tdiff'), fl('A', 'flick%'), fl('B', 'flick%')]
        print(('| ' + ' | '.join(cells) + ' |') if md else '  '.join(cells))


if __name__ == '__main__':
    main(sys.argv[1:])
