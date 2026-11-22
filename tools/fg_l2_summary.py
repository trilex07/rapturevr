"""E068: one-line summary of a Quality frame-generation L2 run (RaptureVR.log): xr-fg counters, latency, gaps.
Usage: python tools/fg_l2_summary.py <RaptureVR.log> [...]"""
import re, sys
for path in sys.argv[1:]:
    t = open(path, encoding='utf-8', errors='replace').read()
    fg = re.findall(r'xr-fg: native=(\d+) synthesized=(\d+)(?: \(extrapolated=(\d+)\))? fallback=(\d+) \(noPair=(\d+) reset=(\d+) eyeMismatch=\d+ disabled=\d+ error=(\d+)\).*?copyFails=(\d+) gpuMs mean/max ([\d.]+)/([\d.]+) \(n=(\d+)\).*?ui rects frames=(\d+).*?poseRatio=([\d.]+)', t)
    lat = [(float(a), float(b), int(n)) for a, b, n in re.findall(r'present->display mean/max ([\d.]+)/([\d.]+) ms \(n=(\d+)\)', t) if int(n)]
    gaps = re.findall(r'display gaps 1=(\d+) 2=(\d+) 3=(\d+) 4\+=(\d+)', t)
    syn = sum(int(r[1]) for r in fg); ext = sum(int(r[2] or 0) for r in fg); fb = sum(int(r[3]) for r in fg)
    nopair = sum(int(r[4]) for r in fg); reset = sum(int(r[5]) for r in fg); err = sum(int(r[6]) for r in fg); cf = sum(int(r[7]) for r in fg)
    gn = sum(int(r[10]) for r in fg); gpu = sum(float(r[8]) * int(r[10]) for r in fg) / gn if gn else 0
    gmax = max((float(r[9]) for r in fg), default=0); ui = sum(int(r[11]) for r in fg)
    ratios = [float(r[12]) for r in fg if float(r[12]) > 0]
    ln = sum(n for _, _, n in lat); lm = sum(a * n for a, _, n in lat) / ln if ln else 0
    g = [sum(int(x[i]) for x in gaps) for i in range(4)]; gt = sum(g) or 1
    print(f"{path}\n  windows={len(fg)} synthesized={syn} extrapolated={ext} fallback={fb} (noPair={nopair} reset={reset} error={err}) copyFails={cf} "
          f"gpuMs mean={gpu:.2f} max={gmax:.2f} uiRectFrames={ui} poseRatio {min(ratios, default=0):.2f}-{max(ratios, default=0):.2f}\n"
          f"  present->display mean={lm:.1f} ms (windows {min((a for a,_,_ in lat), default=0):.1f}-{max((a for a,_,_ in lat), default=0):.1f}, n={ln})  "
          f"gaps 1/2/3/4+ = {g} ({100*g[1]/gt:.1f} % two periods)")
