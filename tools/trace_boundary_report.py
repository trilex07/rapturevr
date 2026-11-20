"""Compare matching resources at two full-size copy boundaries, without eye inference."""
import argparse
import json
from pathlib import Path
import struct

from PIL import Image, ImageChops, ImageDraw, ImageStat

from trace_report import parse


def report(folder):
    event = parse((folder / 'RaptureVR.log').read_text(errors='replace'))[-1]
    groups = {}
    for shot in event['snapshots']:
        if shot['saved'] and shot['phase'].startswith('copy-dst'):
            groups.setdefault(shot['phase'], {})[shot['resource']] = shot
    if len(groups) != 2:
        raise SystemExit(f'Expected exactly two comparable boundaries, found {list(groups)}')
    names = list(groups)
    common = sorted(groups[names[0]].keys() & groups[names[1]].keys())
    result = dict(boundaries=names, resources=[], constants=[])
    sheet = Image.new('RGB', (800, len(common) * 250))
    draw = ImageDraw.Draw(sheet)
    for row, rid in enumerate(common):
        pair = [Image.open(folder / groups[name][rid]['file']).convert('RGB') for name in names]
        delta = ImageChops.difference(*pair)
        result['resources'].append(dict(resource=rid, mean_absolute_rgb=ImageStat.Stat(delta).mean,
                                       identical=delta.getbbox() is None))
        for col, im in enumerate(pair):
            im.thumbnail((400, 225))
            sheet.paste(im, (col * 400, row * 250 + 25))
            draw.text((col * 400 + 2, row * 250 + 3), f'r{rid} {names[col]}', fill='white')
    sheet.save(folder / 'copy-boundaries-preview.png')
    for first in sorted(folder.glob('constants-*-e2-*-main1-*.bin')):
        suffix = first.name.split('-main1-')[1]
        matches = list(folder.glob(f'constants-*-e2-*-main2-{suffix}'))
        if len(matches) != 1:
            continue
        a, b = first.read_bytes(), matches[0].read_bytes()
        if len(a) != len(b):
            continue
        diffs = []
        for offset in range(0, len(a), 4):
            if a[offset:offset + 4] != b[offset:offset + 4]:
                diffs.append(dict(byte_offset=offset, left=struct.unpack_from('<f', a, offset)[0],
                                  right=struct.unpack_from('<f', b, offset)[0]))
        result['constants'].append(dict(slot=suffix, first=first.name, second=matches[0].name,
                                        differing_float_words=len(diffs), differences=diffs))
    (folder / 'copy-boundaries-report.json').write_text(json.dumps(result, indent=2))
    print(json.dumps({**result, 'constants': [{k: v for k, v in c.items() if k != 'differences'}
                                           for c in result['constants']]}, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    report(parser.parse_args().folder)
