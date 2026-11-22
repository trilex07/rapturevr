# E068 save guard (lab runs that start a New Game autosave): backup / verify / restore of Saved Games\Rapture\SaveGames + Profiles with SHA-256 per file.
# usage: python tools/save_guard.py backup|verify|restore [backup-dir]
import hashlib, json, os, shutil, sys
SRC = r"C:\Users\Trilex\Saved Games\Rapture"
DIRS = ["SaveGames", "Profiles"]
DST = sys.argv[2] if len(sys.argv) > 2 else r"D:\projekty\rapturevr\test-output\save-backup"
def manifest(root):
    m = {}
    for d in DIRS:
        for base, _, files in os.walk(os.path.join(root, d)):
            for f in files:
                p = os.path.join(base, f); rel = os.path.relpath(p, root)
                m[rel] = hashlib.sha256(open(p, "rb").read()).hexdigest()
    return m
cmd = sys.argv[1]
if cmd == "backup":
    if os.path.exists(DST): sys.exit("backup exists, refusing to overwrite")
    for d in DIRS: shutil.copytree(os.path.join(SRC, d), os.path.join(DST, d))
    m = manifest(SRC); assert m == manifest(DST)
    json.dump(m, open(DST + ".sha256.json", "w"), indent=1); print(f"backup {len(m)} files OK")
elif cmd in ("verify", "restore"):
    ref = json.load(open(DST + ".sha256.json"))
    if cmd == "restore":
        for d in DIRS:
            shutil.rmtree(os.path.join(SRC, d)); shutil.copytree(os.path.join(DST, d), os.path.join(SRC, d))
    cur = manifest(SRC)
    diff = sorted(set(ref) ^ set(cur)) + sorted(k for k in ref if k in cur and ref[k] != cur[k])
    print(f"{cmd}: {len(cur)} files, reference {len(ref)}, differing {len(diff)}", *diff, sep="\n  ")
    sys.exit(1 if diff else 0)
