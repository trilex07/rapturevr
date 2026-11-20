"""Decide whether a side-by-side capture holds two different eye views.

Reads a 32-bit BMP written by the proxy's F9 capture, splits it into left and
right halves and reports, for several horizontal bands, the shift that best
aligns the halves. Identical halves (duplicated mono) give zero difference at
zero shift everywhere. Real stereo gives a shift that changes with depth.
Halves that match at no shift are an ordinary mono frame.
A black or flat frame is reported as such rather than as "identical".

Usage: python tools/stereo_compare.py <capture.bmp> [more.bmp ...]
       python tools/stereo_compare.py --pair <left.bmp> <right.bmp>
"""
import struct
import argparse


def load(path):
    data = open(path, 'rb').read()
    offset = struct.unpack_from('<I', data, 10)[0]
    width, height = struct.unpack_from('<ii', data, 18)
    bits = struct.unpack_from('<H', data, 28)[0]
    if bits != 32:
        raise SystemExit(f'{path}: expected 32-bit BMP, got {bits}')
    top_down = height < 0
    height = abs(height)
    rows = []
    for y in range(height):
        row = y if top_down else height - 1 - y
        start = offset + row * width * 4
        line = data[start:start + width * 4]
        # luminance from BGRA, integer weights
        rows.append([(line[i] * 29 + line[i + 1] * 150 + line[i + 2] * 77) >> 8 for i in range(0, width * 4, 4)])
    return width, height, rows


def band_shift(left, right, max_shift):
    """Best horizontal shift of right relative to left, and the residual error."""
    best = None
    width = len(left[0])
    for shift in range(-max_shift, max_shift + 1):
        total = count = 0
        for row_l, row_r in zip(left, right):
            for x in range(max_shift, width - max_shift, 2):
                total += abs(row_l[x] - row_r[x + shift])
                count += 1
        error = total / count
        if best is None or error < best[1]:
            best = (shift, error)
    return best


def describe(path, width, height, rows):
    flat = [value for row in rows[::8] for value in row[::8]]
    mean = sum(flat) / len(flat)
    spread = (sum((v - mean) ** 2 for v in flat) / len(flat)) ** 0.5
    print(f'{path}: {width}x{height} mean luminance {mean:.1f} spread {spread:.1f}')
    return spread


def analyse(path):
    width, height, rows = load(path)
    spread = describe(path, width, height, rows)
    if spread < 2:
        print('  FLAT frame (black or uniform): no stereo judgement possible')
        return
    half = width // 2
    compare_views([row[:half] for row in rows], [row[half:half * 2] for row in rows])


def compare_views(left_rows, right_rows):
    height = len(left_rows)
    width = len(left_rows[0])
    if height < 6 or width < 4:
        raise SystemExit('Views must be at least 4x6 pixels for band comparison')
    step = 4   # horizontal subsample
    max_shift = min(12, (len(left_rows[0][::step]) - 1) // 2)
    bands = 6
    shifts = []
    errors = []
    for band in range(bands):
        y0 = height * band // bands
        y1 = height * (band + 1) // bands
        left = [left_rows[y][::step] for y in range(y0, y1, 6)]
        right = [right_rows[y][::step] for y in range(y0, y1, 6)]
        zero = band_shift(left, right, 0)[1]
        shift, error = band_shift(left, right, max_shift)
        shifts.append(shift * step)
        errors.append(error)
        print(f'  band {band}: error at zero shift {zero:.2f}, best shift {shift * step:+d}px error {error:.2f}')
    zero_everywhere = all(s == 0 for s in shifts)
    # Two views of one scene must line up closely at some shift. If they never do,
    # the halves are unrelated picture content: an ordinary full-width mono frame.
    if max(errors) > 12:
        print(f'  views do not match at the tested shifts (worst residual {max(errors):.1f}): '
              'stereo parallax not established')
    elif zero_everywhere:
        print('  views align at zero shift in every band: duplicated image or no measurable parallax')
    elif len(set(shifts)) > 1:
        print('  shift varies between bands: consistent with two eye views with depth-dependent parallax')
    else:
        print('  uniform non-zero shift: offset copies, parallax not shown')


def analyse_pair(left_path, right_path):
    lw, lh, left = load(left_path)
    rw, rh, right = load(right_path)
    if (lw, lh) != (rw, rh):
        raise SystemExit('Pair dimensions differ; comparison requires equal-sized targets')
    spreads = [describe(left_path, lw, lh, left), describe(right_path, rw, rh, right)]
    if min(spreads) < 2:
        print('  FLAT view (black or uniform): no stereo judgement possible')
        return
    compare_views(left, right)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pair', nargs=2, metavar=('LEFT', 'RIGHT'))
    parser.add_argument('captures', nargs='*')
    args = parser.parse_args()
    if args.pair:
        if args.captures:
            parser.error('--pair cannot be combined with side-by-side captures')
        analyse_pair(*args.pair)
    elif not args.captures:
        parser.error('provide captures or --pair LEFT RIGHT')
    for name in args.captures:
        analyse(name)
