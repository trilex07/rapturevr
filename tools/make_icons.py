"""Generate the RaptureVR interaction-icon SVGs (Phase 5 narrative interactions).

Procedural so the hand-drawn wobble is reproducible (fixed seeds).
Usage: python tools/make_icons.py OUT_DIR [design ...]
Designs: firefly, inkring, umbel, woodcut. Each writes <design>-idle.svg and
<design>-active.svg on a 128x128 canvas, centred, transparent background.
"""
import math
import os
import random
import sys

PAPER = "#F4EEE2"
INK = "#2E271F"
GOLD = "#F3C870"
EMBER = "#E39A5C"
CORE = "#FFF7E4"


def wobble_circle(cx, cy, r, amp, seed, n=48, start=0.0, end=2 * math.pi, closed=True):
    rnd = random.Random(seed)
    # low-frequency wobble: sum of a few random sines, like a pen hand
    k = [(rnd.uniform(-1, 1) * amp, rnd.randint(2, 5), rnd.uniform(0, 6.28)) for _ in range(3)]
    pts = []
    steps = n
    for i in range(steps + 1):
        t = start + (end - start) * i / steps
        rr = r + sum(a * math.sin(f * t + p) for a, f, p in k)
        pts.append((cx + rr * math.cos(t), cy + rr * math.sin(t)))
    d = "M %.2f %.2f " % pts[0]
    # Catmull-Rom -> cubic Bezier for smooth ink
    for i in range(len(pts) - 1):
        p0 = pts[i - 1] if i > 0 else pts[i]
        p1, p2 = pts[i], pts[i + 1]
        p3 = pts[i + 2] if i + 2 < len(pts) else p2
        c1 = (p1[0] + (p2[0] - p0[0]) / 6, p1[1] + (p2[1] - p0[1]) / 6)
        c2 = (p2[0] - (p3[0] - p1[0]) / 6, p2[1] - (p3[1] - p1[1]) / 6)
        d += "C %.2f %.2f %.2f %.2f %.2f %.2f " % (c1 + c2 + p2)
    if closed:
        d += "Z"
    return d


def stroke(d, w, color=INK, op=1.0, under=True):
    s = ""
    if under:  # paper halo keeps the ink readable on dark grass and bright sky alike
        s += f'<path d="{d}" fill="none" stroke="{PAPER}" stroke-opacity="0.85" stroke-width="{w + 3.2:.1f}" stroke-linecap="round" stroke-linejoin="round"/>'
    s += f'<path d="{d}" fill="none" stroke="{color}" stroke-opacity="{op}" stroke-width="{w:.1f}" stroke-linecap="round" stroke-linejoin="round"/>'
    return s


def dot(r, fill=CORE, ink_w=1.6):
    return (f'<circle cx="64" cy="64" r="{r + ink_w / 2 + 1.4:.1f}" fill="{PAPER}" fill-opacity="0.85"/>'
            f'<circle cx="64" cy="64" r="{r}" fill="{fill}" stroke="{INK}" stroke-width="{ink_w}"/>')


def glow(rid, r, inner, outer, strength):
    return (f'<radialGradient id="{rid}"><stop offset="0" stop-color="{CORE}" stop-opacity="{strength}"/>'
            f'<stop offset="0.3" stop-color="{inner}" stop-opacity="{0.8 * strength:.2f}"/>'
            f'<stop offset="0.65" stop-color="{outer}" stop-opacity="{0.28 * strength:.2f}"/>'
            f'<stop offset="1" stop-color="{outer}" stop-opacity="0"/></radialGradient>',
            f'<circle cx="64" cy="64" r="{r}" fill="url(#{rid})"/>')


def svg(defs, body):
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 128 128" width="128" height="128">'
            f"<defs>{defs}</defs>{body}</svg>\n")


# --- A: firefly / light mote (the game's own motif: drifting golden light) ---
def firefly(active):
    if not active:
        g = glow("g", 34, GOLD, EMBER, 0.85)
        return svg(g[0], g[1] + dot(7.5))
    g = glow("g", 54, GOLD, EMBER, 1.0)
    arcs = ""
    for i, (a0, a1) in enumerate([(0.15, 1.85), (2.25, 3.95), (4.35, 6.05)]):
        arcs += stroke(wobble_circle(64, 64, 27, 0.9, 10 + i, n=18, start=a0, end=a1, closed=False), 2.0)
    motes = ""
    rnd = random.Random(7)
    for i in range(5):
        t = i * 2 * math.pi / 5 + rnd.uniform(-0.3, 0.3)
        rr = rnd.uniform(36, 44)
        motes += f'<circle cx="{64 + rr * math.cos(t):.1f}" cy="{64 + rr * math.sin(t):.1f}" r="{rnd.uniform(1.6, 2.6):.1f}" fill="{CORE}" stroke="{EMBER}" stroke-width="0.8"/>'
    return svg(g[0], g[1] + arcs + motes + dot(9.5))


# --- B: ink ring, a pen circle drawn twice like a sketchbook mark ---
def inkring(active):
    if not active:
        body = stroke(wobble_circle(64, 64, 22, 0.6, 3, start=-1.2, end=-1.2 + 2 * math.pi * 0.93, closed=False), 2.4)
        body += stroke(wobble_circle(64, 64, 21, 0.6, 4, start=1.0, end=1.0 + 2 * math.pi * 0.55, closed=False), 1.2, op=0.7, under=False)
        return svg("", body + dot(3.2, fill=INK, ink_w=0.8))
    g = glow("g", 40, GOLD, EMBER, 0.75)
    body = g[1]
    body += stroke(wobble_circle(64, 64, 24, 0.6, 5), 3.0)
    body += stroke(wobble_circle(64, 64, 22.5, 0.9, 6, start=0.5, end=0.5 + 2 * math.pi * 0.8, closed=False), 1.2, op=0.7, under=False)
    return svg(g[0], body + dot(7, fill=GOLD, ink_w=1.4))


# --- C: cow-parsley umbel, the white hedgerow flower of the engraved menus ---
def umbel(active):
    rnd = random.Random(21 if active else 20)
    n = 7
    spread = 30 if active else 21
    body = ""
    defs = ""
    if active:
        defs, gl = glow("g", 50, GOLD, EMBER, 0.7)
        body += gl
    heads = []
    for i in range(n):
        t = -math.pi / 2 + (i - (n - 1) / 2) * (2 * math.pi / n) + rnd.uniform(-0.12, 0.12)
        rr = spread * rnd.uniform(0.9, 1.05)
        hx, hy = 64 + rr * math.cos(t), 64 + rr * math.sin(t)
        mx, my = 64 + rr * 0.5 * math.cos(t + 0.06), 64 + rr * 0.5 * math.sin(t + 0.06)
        body += stroke(f"M 64 64 Q {mx:.1f} {my:.1f} {hx:.1f} {hy:.1f}", 1.4)
        heads.append((hx, hy))
    for hx, hy in heads:
        r = 5.2 if active else 4.0
        body += f'<circle cx="{hx:.1f}" cy="{hy:.1f}" r="{r + 2:.1f}" fill="{PAPER}" fill-opacity="0.85"/>'
        for j in range(5):
            a = j * 2 * math.pi / 5 + rnd.uniform(0, 1)
            fr = r * 0.55
            body += f'<circle cx="{hx + fr * math.cos(a):.1f}" cy="{hy + fr * math.sin(a):.1f}" r="{r * 0.5:.1f}" fill="{CORE}" stroke="{INK}" stroke-width="0.9"/>'
    return svg(defs, body + dot(3.4 if not active else 5, fill=INK if not active else GOLD, ink_w=1.0))


# --- D: woodcut sun, the engraver's radiant: dot with hatched rays ---
def woodcut(active):
    rnd = random.Random(31)
    n = 16
    body = ""
    defs = ""
    if active:
        defs, gl = glow("g", 52, GOLD, EMBER, 0.85)
        body += gl
    r0 = 12 if active else 11
    for i in range(n):
        t = i * 2 * math.pi / n + rnd.uniform(-0.04, 0.04)
        long_ray = i % 2 == 0
        L = (30 if active else 21) if long_ray else (21 if active else 15.5)
        L *= rnd.uniform(0.94, 1.06)
        x0, y0 = 64 + r0 * math.cos(t), 64 + r0 * math.sin(t)
        x1, y1 = 64 + L * math.cos(t), 64 + L * math.sin(t)
        body += stroke(f"M {x0:.1f} {y0:.1f} L {x1:.1f} {y1:.1f}", 2.0 if long_ray else 1.3)
    body += f'<circle cx="64" cy="64" r="{r0 - 1.5}" fill="{PAPER}" fill-opacity="0.85"/>'
    body += f'<path d="{wobble_circle(64, 64, r0 - 3.5, 0.25, 33)}" fill="{GOLD if active else CORE}" stroke="{INK}" stroke-width="1.6"/>'
    return svg(defs, body)


# --- E: small hand. Capsules unioned by the halo/ink/fill layer trick, then a faint
# turbulence wobble so the outline reads as pen-drawn rather than vector-perfect.
WOBBLE = ('<filter id="wob" x="-10%" y="-10%" width="120%" height="120%">'
          '<feTurbulence type="fractalNoise" baseFrequency="0.06" numOctaves="2" seed="4"/>'
          '<feDisplacementMap in="SourceGraphic" scale="1.6"/></filter>')


def _hand_shapes(pose):
    """Return (capsules, palm, creases). Capsule = (x0, y0, x1, y1, width)."""
    palm = (47, 58, 34, 34, 12)  # x, y, w, h, rx
    if pose == "open":
        caps = [(52, 62, 50, 31, 9.5), (61, 62, 61, 26, 10), (70, 62, 71.5, 29, 9.5),
                (78.5, 66, 82, 38, 8.5), (51, 82, 36, 64, 10.5)]
        creases = ["M 50 60 L 50.5 57", "M 61 59 L 61 56", "M 71 59 L 71 56"]
    else:  # pointing: index up, the rest curled over the palm, thumb tucked
        caps = [(52, 62, 51, 24, 10), (60, 64, 63, 58, 10), (68.5, 64, 71.5, 58.5, 9.5),
                (77, 66, 79.5, 61, 8.5), (50, 82, 44, 70, 10.5), (46, 72, 58, 72, 10)]
        creases = ["M 57 61 Q 64 64.5 74 62", "M 52 70 L 58 70.5"]
    return caps, palm, creases


def _hand_body(pose, fill, ink_w=2.2):
    caps, (px, py, pw, ph, prx), creases = _hand_shapes(pose)
    out = ""
    for color, extra, op in ((PAPER, 2 * ink_w + 3.4, 0.9), (INK, 2 * ink_w, 1.0), (fill, 0, 1.0)):
        for x0, y0, x1, y1, w in caps:
            out += (f'<path d="M {x0} {y0} L {x1} {y1}" stroke="{color}" stroke-opacity="{op}" '
                    f'stroke-width="{w + extra:.1f}" stroke-linecap="round" fill="none"/>')
        if extra:
            out += (f'<rect x="{px}" y="{py}" width="{pw}" height="{ph}" rx="{prx}" fill="{color}" fill-opacity="{op}" '
                    f'stroke="{color}" stroke-opacity="{op}" stroke-width="{extra:.1f}" stroke-linejoin="round"/>')
        else:
            out += f'<rect x="{px}" y="{py}" width="{pw}" height="{ph}" rx="{prx}" fill="{color}"/>'
    for d in creases:
        out += f'<path d="{d}" stroke="{INK}" stroke-opacity="0.55" stroke-width="1.3" stroke-linecap="round" fill="none"/>'
    return f'<g filter="url(#wob)">{out}</g>'


def _hand(idle_pose, active_pose, active, dy):
    if not active:
        return svg(WOBBLE, f'<g transform="translate(0 {dy})">{_hand_body(idle_pose, CORE)}</g>')
    defs, gl = glow("g", 56, GOLD, EMBER, 0.95)
    motes = ""
    rnd = random.Random(9)
    for i in range(4):
        t = -math.pi / 2 + (i - 1.5) * 0.75 + rnd.uniform(-0.15, 0.15)
        rr = rnd.uniform(40, 46)
        motes += (f'<circle cx="{64 + rr * math.cos(t):.1f}" cy="{64 + rr * math.sin(t):.1f}" r="{rnd.uniform(1.6, 2.4):.1f}" '
                  f'fill="{CORE}" stroke="{EMBER}" stroke-width="0.8"/>')
    return svg(defs + WOBBLE, gl + motes + f'<g transform="translate(0 {dy})">{_hand_body(active_pose, "#FBE3B0")}</g>')


def hand(active):        # idle: open hand, active: pointing ("touch")
    return _hand("open", "point", active, 4)


def handpoint(active):   # pointing hand in both states, active adds light
    return _hand("point", "point", active, 5)


DESIGNS = {"firefly": firefly, "inkring": inkring, "umbel": umbel, "woodcut": woodcut,
           "hand": hand, "handpoint": handpoint}

if __name__ == "__main__":
    out = sys.argv[1]
    names = sys.argv[2:] or list(DESIGNS)
    os.makedirs(out, exist_ok=True)
    for name in names:
        for state, active in (("idle", False), ("active", True)):
            with open(os.path.join(out, f"{name}-{state}.svg"), "w", encoding="utf-8") as f:
                f.write(DESIGNS[name](active))
    print("wrote", len(names) * 2, "svg to", out)
