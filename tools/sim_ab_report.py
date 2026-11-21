"""E057 in-run A/B report (tools/sim-batch.ps1 4th field). The mod logs every CvarAb step with its tick
(`cvarab: name a -> b (requested v) tick=T`); the gpu-prof windows (10 s, end tick) lying fully inside a phase are
averaged per phase. Phase A = the game's value, B = the tested value. Also the 90 Hz flicker sequences abA / abB.
Usage: python tools/sim_ab_report.py test-output/matrix/<run> ... [--md]
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from flicker_metric import frames, static_metrics  # noqa: E402


def windows(log):
    out = []
    for line in log.splitlines():
        m = re.match(r'gpu-prof: tick=(\d+) frames=(\d+)', line)
        if not m or ' eye0=' not in line:
            continue
        gpu = line.split('| CPU')[0]
        v = {k: float(x) for k, x in re.findall(r' ([a-zA-Z0-9+]+)=([0-9.]+)/', gpu)}
        v['end'] = int(m.group(1)); v['frames'] = int(m.group(2))
        out.append(v)
    return out


def phases(log):
    """[(start_tick, state)] from the cvarab steps; consecutive steps within 3 s are one switch."""
    steps = []
    for m in re.finditer(r'cvarab: (\S+) ([-0-9.e]+) -> ([-0-9.e]+) \(requested (-?\d+)\)( NOT applied)? tick=(\d+)', log):
        steps.append((int(m.group(6)), m.group(1), m.group(3), m.group(5) is not None))
    switches = []
    for t, name, after, failed in steps:
        if switches and t - switches[-1][0] < 3000:
            switches[-1][2].append((name, after, failed))
        else:
            switches.append([t, None, [(name, after, failed)]])
    for i, s in enumerate(switches):
        s[1] = 'B' if i % 2 == 0 else 'A'   # script order: B, A, B, (flicker) A
    return switches


def analyse(ev):
    log = (ev / 'RaptureVR.log').read_text(errors='replace')
    ws = windows(log)
    sw = phases(log)
    if len(sw) < 3:
        return None
    # turbo phases: A before the first switch (from first switch - 20 s), then B / A / B, each 20 s
    t1 = sw[0][0]
    bounds = [(t1 - 20000, t1, 'A'), (t1, sw[1][0], 'B'), (sw[1][0], sw[2][0], 'A'), (sw[2][0], sw[2][0] + 20000, 'B')]
    acc = {'A': [], 'B': []}
    for w in ws:
        start = w['end'] - 10000
        for a, b, st in bounds:
            if start >= a + 500 and w['end'] <= b:
                acc[st].append(w)
    res = {'switch': sw[0][2], 'notApplied': any(f for s in sw for _, _, f in s[2])}
    for st in 'AB':
        ws_ = acc[st]
        if ws_:
            res[st] = {k: sum(x.get(k, 0) for x in ws_) / len(ws_) for k in ('gpuFrame', 'eye0', 'eye1+post', 'desk', 'frames')}
            res[st]['n'] = len(ws_)
    cap = ev / 'sim' / 'capture'
    for st in 'AB':
        for eye in ('left', 'right'):
            res[f'flick{st}{eye[0].upper()}'] = static_metrics(frames(cap, f'ab{st}', eye))
    return res


def main(argv):
    md = '--md' in argv
    argv = [a for a in argv if a != '--md']
    head = ['run', 'B value', 'nA', 'nB', 'gpuA', 'gpuB', 'dGPU', 'fpsA', 'fpsB', 'tdiffA L/R', 'tdiffB L/R', 'flick%A L/R', 'flick%B L/R']
    print(('| ' + ' | '.join(head) + ' |') if md else '  '.join(head))
    if md:
        print('|' + '---|' * len(head))
    for a in argv:
        ev = Path(a)
        r = analyse(ev)
        if not r or 'A' not in r or 'B' not in r:
            print(f'{ev.name}: no complete A/B'); continue
        val = ', '.join(f'{n}={v}' for n, v, _ in r['switch']) + (' (NOT applied)' if r['notApplied'] else '')

        def fl(st, key):
            L, R = r[f'flick{st}L'], r[f'flick{st}R']
            return f"{L[key]:.3f}/{R[key]:.3f}" if L and R else '-'
        cells = [ev.name, val, str(r['A']['n']), str(r['B']['n']), f"{r['A']['gpuFrame']:.2f}", f"{r['B']['gpuFrame']:.2f}",
                 f"{r['B']['gpuFrame'] - r['A']['gpuFrame']:+.2f}", f"{r['A']['frames'] / 10:.1f}", f"{r['B']['frames'] / 10:.1f}",
                 fl('A', 'tdiff'), fl('B', 'tdiff'), fl('A', 'flick%'), fl('B', 'flick%')]
        print(('| ' + ' | '.join(cells) + ' |') if md else '  '.join(cells))


if __name__ == '__main__':
    main(sys.argv[1:])
