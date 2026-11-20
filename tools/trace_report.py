"""Summarise E011 pass dependencies and preview captured resources; infer no eye labels.

Usage: python tools/trace_report.py <run-directory>
Writes trace-report.json and trace-eN-preview.png next to the raw log/captures.
"""
import argparse
import json
from pathlib import Path
import re


def parse(text):
    events = []
    event = None
    for line in text.splitlines():
        if match := re.search(r'trace: BEGIN event=(\d+) nextPresent=(\d+) tick=(\d+)', line):
            event = dict(event=int(match[1]), present=int(match[2]), tick=int(match[3]),
                         resources={}, passes={}, copies=[], snapshots=[], finish=None, parse_warnings=[])
            events.append(event)
        elif event is not None:
            if event['finish'] and re.search(r'trace: begin pass=1 ', line):
                event = dict(event=event['event'] + 1, present=None, tick=None, resources={}, passes={},
                             copies=[], snapshots=[], finish=None,
                             parse_warnings=['Missing BEGIN record; inferred following event, log incomplete'])
                events.append(event)
            if match := re.search(r'trace: resource r(\d+) tex=(\w+) (\d+)x(\d+) fmt=(\d+) mips=(\d+) array=(\d+) samples=(\d+) bind=(\w+) name=\[(.*)\]', line):
                event['resources'][match[1]] = dict(pointer=match[2], width=int(match[3]), height=int(match[4]),
                    format=int(match[5]), mips=int(match[6]), array=int(match[7]), samples=int(match[8]),
                    bind=match[9], name=match[10])
            elif match := re.search(r'trace: begin pass=(\d+) shader=(\w+) vp=(.*)', line):
                event['passes'][match[1]] = dict(shader=match[2], viewport=match[3], inputs=[], outputs=[])
            elif match := re.search(r'trace: (input|output) pass=(\d+) slot=(\d+) r(-?\d+) viewDimension=(\d+) format=(\d+)', line):
                if match[2] not in event['passes']:
                    event['parse_warnings'].append(f'Pass {match[2]} has no begin record; log incomplete')
                    event['passes'][match[2]] = dict(shader=None, viewport=None, inputs=[], outputs=[], missing_begin=True)
                event['passes'][match[2]][match[1] + 's'].append(dict(slot=int(match[3]),
                    resource=int(match[4]), dimension=int(match[5]), format=int(match[6])))
            elif match := re.search(r'trace: end pass=(\d+) draws=(\d+) geometry=(\d+) reason=(.*)', line):
                if match[1] not in event['passes']:
                    event['parse_warnings'].append(f'Pass {match[1]} has no begin record; log incomplete')
                    event['passes'][match[1]] = dict(shader=None, viewport=None, inputs=[], outputs=[], missing_begin=True)
                event['passes'][match[1]].update(draws=int(match[2]), geometry=bool(int(match[3])), reason=match[4])
            elif match := re.search(r'trace: snapshot event=\d+ pass=(\d+) r(\d+) (\S+) (\S+) file=(.*)', line):
                event['snapshots'].append(dict(pass_id=int(match[1]), resource=int(match[2]),
                    phase=match[3], saved=match[4] == 'saved', file=match[5]))
            elif 'trace: copy' in line:
                event['copies'].append(line)
            elif 'trace: FINISH' in line:
                event['finish'] = line
    return events


def report(folder, log=None, captures=None):
    log = log or folder / 'RaptureVR.log'
    captures = captures or folder
    folder.mkdir(parents=True, exist_ok=True)
    events = parse(log.read_text(encoding='utf-8', errors='replace'))
    (folder / 'trace-report.json').write_text(json.dumps(events, indent=2), encoding='utf-8')
    from PIL import Image, ImageDraw
    for event in events:
        snapshots = [s for s in event['snapshots'] if s['saved'] and s['phase'] == 'end-frame']
        if snapshots:
            cols = 4
            preview = Image.new('RGB', (cols * 320, ((len(snapshots) + cols - 1) // cols) * 204))
            draw = ImageDraw.Draw(preview)
            for i, snapshot in enumerate(snapshots):
                im = Image.open(captures / snapshot['file']).convert('RGB')
                im.thumbnail((320, 180))
                x, y = i % cols * 320, i // cols * 204
                preview.paste(im, (x, y + 24))
                rid = str(snapshot['resource'])
                resource = event['resources'][rid]
                draw.text((x + 2, y + 2), f'r{rid} fmt{resource["format"]} {resource["name"][:25]}', fill='white')
            preview.save(folder / f'trace-e{event["event"]}-preview.png')
        print(f'event {event["event"]} present={event["present"]} passes={len(event["passes"])} '
              f'resources={len(event["resources"])} snapshots={len(event["snapshots"])} finished={bool(event["finish"])}')
        for warning in event['parse_warnings']:
            print('  WARNING:', warning)
        for pid, render_pass in list(event['passes'].items())[-12:]:
            inputs = ','.join(f'{i["slot"]}:r{i["resource"]}' for i in render_pass['inputs'])
            outputs = ','.join(f'{i["slot"]}:r{i["resource"]}' for i in render_pass['outputs'])
            print(f'  pass {pid}: inputs [{inputs}] -> [{outputs}] vp={render_pass["viewport"]} draws={render_pass.get("draws")}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    parser.add_argument('--log', type=Path)
    parser.add_argument('--captures', type=Path)
    args = parser.parse_args()
    report(args.folder, args.log, args.captures)
