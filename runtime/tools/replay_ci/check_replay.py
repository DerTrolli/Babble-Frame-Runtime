"""End-to-end check of eye_kit_replay on the three golden pairs of the fork (real eye pictures, tests/data).
Builds an 800x400 frame the way the recorder stores it (left = view 0, right = view 1 UPSIDE DOWN), runs the tool and
compares lid and mm with eye_kit_golden.json (tolerances as in test_eye_kit.cpp: lid 0.01, mm 0.15).
Also runs a made-up picture (gradient + noise) and checks the output has the right rows and finite numbers.
usage: check_replay.py <eye_kit_replay> <models dir> <tests/data dir>"""
import json, math, os, random, subprocess, sys

def pgm(path):
    with open(path, "rb") as f:
        assert f.readline().strip() == b"P5"
        w, h = map(int, f.readline().split()); assert int(f.readline()) == 255
        return w, h, f.read(w * h)

def frame(v0, v1, w, h):
    rows = []
    for y in range(h):
        right = v1[(h - 1 - y) * w:(h - y) * w]   # upside down
        rows.append(v0[y * w:(y + 1) * w] + right)
    return b"".join(rows)

def run(tool, models, data, nbytes):
    return subprocess.run([tool, os.path.join(models, "eye_kit_stage1_fp16.pte"), os.path.join(models, "eye_kit_stage2_fp16.pte")],
                          input=nbytes, capture_output=True, check=True)

tool, models, data = sys.argv[1:4]
gold = json.load(open(os.path.join(data, "eye_kit_golden.json")))["pairs"]
bad = 0
for k, g in enumerate(gold):
    w, h, v0 = pgm(os.path.join(data, f"eyekit_pair{k}_v0.pgm")); _, _, v1 = pgm(os.path.join(data, f"eyekit_pair{k}_v1.pgm"))
    p = run(tool, models, data, frame(v0, v1, w, h) * 2)   # two identical frames
    lines = p.stdout.decode().strip().splitlines(); head = lines[0].split(",")
    assert len(lines) == 3, lines
    for line in lines[1:]:
        r = dict(zip(head, line.split(",")))
        for e in (0, 1):
            dl = abs(float(r[f"e{e}_lid"]) - g["lid"][e]); dm = abs(float(r[f"e{e}_mm"]) - g["mm"][e])
            ok = dl <= 0.01 and dm <= 0.15
            print(f"pair {k} eye {e}: lid {r[f'e{e}_lid']} (gold {g['lid'][e]:.4f}) mm {r[f'e{e}_mm']} (gold {g['mm'][e]:.4f})", "ok" if ok else "MISMATCH")
            bad += not ok
# made-up picture, 5 frames
random.seed(3); w = h = 400
fr = bytes(min(255, (x * 255 // 800 + random.randrange(40))) for y in range(h) for x in range(2 * w))
p = run(tool, models, data, fr * 5); lines = p.stdout.decode().strip().splitlines()
assert len(lines) == 6, len(lines)
for line in lines[1:]:
    for v in line.split(",")[2:]:
        assert math.isfinite(float(v)), line
print("made-up picture: 5 rows, all finite")
sys.exit(1 if bad else 0)
