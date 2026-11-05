#!/usr/bin/env python
"""How real files tie a position in the data to time: edit lists, track starts and the audio offset.
Usage: python tests/av_layout.py <groups.json>"""
import json, os, statistics, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import truth_test as T


def edits(path):
    mv = [x for x in T.top(path) if x[0] == b"moov"][0]
    with open(path, "rb") as f:
        f.seek(mv[1])
        b = f.read(mv[2])
    res = {}
    for t, x, y in T.box(b, 8, len(b)):
        if t != b"trak":
            continue
        md = T.find(b, x, y, b"mdia")
        hd = T.find(b, *md, b"hdlr")
        h = b[hd[0] + 8 : hd[0] + 12].decode("latin1")
        el = T.find(b, x, y, b"edts", b"elst")
        items = []
        if el:
            v = b[el[0]]
            n = struct.unpack(">I", b[el[0] + 4 : el[0] + 8])[0]
            p = el[0] + 8
            for _ in range(n):
                if v == 1:
                    d, m = struct.unpack(">Qq", b[p : p + 16])
                    p += 20
                else:
                    d, m = struct.unpack(">Ii", b[p : p + 8])
                    p += 12
                items.append((d, m))
        res[h] = items
    return res


groups = json.load(open(sys.argv[1], encoding="utf-8"))
tests = [("x264_60", ["ftyp.free.mdat.moov", "67640033acb4"]), ("camo", ["mp42 ftyp.uuid.mdat.moov", "6764002aac2b403c", "ctts=False"]),
         ("phone", ["mp42 ftyp.mdat.moov", "2764001fac56"]), ("obs", ["iso4 ftyp.mdat.moov", "6764002aac2ca501"]),
         ("bframes", ["ftyp.free.mdat.moov", "67640028acd940780227e5c044"])]
for label, sub in tests:
    files = []
    for k, v in groups.items():
        if all(s in k for s in sub):
            files += v
    files = sorted(set(files), key=os.path.getsize)
    files = [p for p in files if os.path.getsize(p) > 80_000_000][:1] or files[-1:]
    for path in files:
        A = T.tracks(path)
        v, a = A["vide"], A["soun"]
        vt = [x / v["ts"] for x in v["dts"]]
        at = [x / a["ts"] for x in a["dts"]]
        i, before, diffs, runs = 0, [], [], []
        ap = a["pos"]
        for k in range(v["n"]):
            while i < a["n"] and ap[i] < v["pos"][k]:
                i += 1
            before.append(i)
            diffs.append(vt[k] - (at[i] if i < len(at) else at[-1]))
        lead = sum(1 for x in before if x == 0)
        run = 0
        longest = 0
        for k in range(1, len(before)):
            run = run + 1 if before[k] == before[k - 1] else 1
            if k > lead:
                longest = max(longest, run)
        print(f"== {label}: frames {v['n']}, audio {a['n']}, video length {vt[-1]:.1f} s, audio {at[-1]:.1f} s")
        print(f"   edits: {edits(path)}; timescales {v['ts']}/{a['ts']}")
        print(f"   frames before the first audio {lead} ({vt[min(lead, v['n'] - 1)]:.2f} s), longest run of frames {longest}")
        n = len(diffs)
        print(f"   video minus audio by position: start {diffs[min(lead + 1, n - 1)]:.3f}, 10% {statistics.median(diffs[n // 10 : n // 10 + 200]):.3f}, 50% {statistics.median(diffs[n // 2 : n // 2 + 200]):.3f}, 90% {statistics.median(diffs[9 * n // 10 : 9 * n // 10 + 200]):.3f}")
        gaps = sorted(((vt[k + 1] - vt[k], k) for k in range(n - 1)), reverse=True)[:3]
        print(f"   largest video steps: {[(round(g, 3), k) for g, k in gaps]}; audio: {sorted(set(round(at[k + 1] - at[k], 4) for k in range(min(5000, a['n'] - 1))))[-3:]}")
