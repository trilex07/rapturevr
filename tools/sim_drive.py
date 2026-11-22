# E068 closed-loop lab driving (xrsim). usage: python tools/sim_drive.py <run> "<cmd>[;wait_s;<cmd>...]" [shotname]  - writes xrsim commands to sim/command.txt, then a shot,
# and builds a small left-eye preview (sim/capture/preview.png). The run must be a tools/sim-run.ps1 cycle with a long
# -SceneSeconds and a script without the steps you drive (e.g. test-output/e68/drive.txt). Never reads RaptureVR.log.
import sys, time, os
from PIL import Image
run, seq = sys.argv[1], sys.argv[2]
shot = sys.argv[3] if len(sys.argv) > 3 else None
d = rf"D:\projekty\rapturevr\test-output\matrix\{run}\sim"
def send(c):
    with open(os.path.join(d, 'command.txt'), 'w', newline='') as f: f.write(c + '\r\n')
    time.sleep(0.15)
for part in seq.split(';'):
    part = part.strip()
    if not part: continue
    try: time.sleep(float(part))
    except ValueError: send(part)
if shot:
    time.sleep(0.4); send('shot ' + shot); time.sleep(2.5)
    p = os.path.join(d, 'capture', shot + '_left.png')
    for _ in range(20):
        if os.path.exists(p): break
        time.sleep(0.5)
    im = Image.open(p).convert('RGB'); im = im.resize((480, int(480 * im.size[1] / im.size[0])))
    im.save(os.path.join(d, 'capture', 'preview.png'))
    print('ok', p)
