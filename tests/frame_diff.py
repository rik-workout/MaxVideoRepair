#!/usr/bin/env python
"""Compares the frames found by the program with the real boundaries from the index of the source file.
Usage: python tests/frame_diff.py <combination name from codec_matrix.py>
"""
import os, subprocess, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import codec_matrix as m
import truth_test as t

name = sys.argv[1]
n, v, a, ext = next(x for x in m.CASES if x[0] == name)
src = os.path.join(m.WORK, "_src", f"{v}_{a}_rec.{ext}")
ref = os.path.join(m.WORK, "_src", f"{v}_{a}_ref.{ext}")
d = os.path.join(m.WORK, "diag_" + n)
os.makedirs(d, exist_ok=True)
broken = os.path.join(d, "broken." + ext)
m.make_broken(src, broken)
dump = os.path.join(d, "dump.txt")
env = dict(os.environ, MR_DUMP=dump)
print(subprocess.run([m.CLI, "scan", broken, ref], capture_output=True, text=True, encoding="utf-8", errors="replace", env=env).stdout[:600])

T = t.tracks(src)
size = os.path.getsize(broken)
got = {"v": [], "a": []}
for line in open(dump):
    k, off, sz = line.split()
    got[k].append((int(off), int(sz)))
data = open(src, "rb").read()
for key, tr in (("v", "vide"), ("a", "soun")):
    if tr not in T:
        continue
    truth = [(p, s) for p, s in zip(T[tr]["pos"], T[tr]["sizes"]) if p + s <= size]
    ts, gs = set(truth), set(got[key])
    print(f"{tr}: real {len(truth)}, found {len(got[key])}, matched {len(ts & gs)}")
    if key == "a" and a.startswith("pcm"):
        # Uncompressed audio is split into packets differently: compares the occupied ranges of the file.
        def merge(items):
            res = []
            for p, s in sorted(items):
                if res and res[-1][1] == p:
                    res[-1][1] = p + s
                else:
                    res.append([p, p + s])
            return res
        mt, mg = merge(truth), merge(got[key])
        print(f"  audio ranges: real {len(mt)}, found {len(mg)}")
        for x, y in zip(mt, mg):
            if x != y:
                print("  first difference: real", x, "found", y, "bytes", data[min(x[0], y[0]):min(x[0], y[0]) + 16].hex())
                break
        continue
    missing = sorted(ts - gs)[:4]
    extra = sorted(gs - ts)[:4]
    print("  not found:", [(p, s, data[p:p + 10].hex()) for p, s in missing])
    print("  extra:", [(p, s, data[p:p + 10].hex()) for p, s in extra])
