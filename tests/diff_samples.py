#!/usr/bin/env python
"""Shows where the repair result first differs from the file's real index.
Usage: python tests/diff_samples.py <healthy original> <result>"""
import os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import truth_test as T

src, res = sys.argv[1], sys.argv[2]
A = T.tracks(src)
B = T.tracks(res)
with open(src, "rb") as f:
    for h in ("vide", "soun"):
        a, b = A[h], B[h]
        n = min(a["n"], b["n"])
        i = 0
        while i < n and a["sizes"][i] == b["sizes"][i]:
            i += 1
        print(h, "first difference at sample", i, "of", a["n"], "/", b["n"])
        if h == "vide" and i < n:
            for j in range(max(0, i - 2), min(a["n"], i + 3)):
                f.seek(a["pos"][j])
                d = f.read(min(a["sizes"][j], 6000))
                q, nals = 0, []
                while q + 5 <= len(d):
                    L = int.from_bytes(d[q : q + 4], "big")
                    nals.append(f"{d[q + 4]:02x}/{L}")
                    q += 4 + L
                print("  true", j, "@", a["pos"][j], "size", a["sizes"][j], nals[:10])
            for j in range(max(0, i - 2), min(b["n"], i + 3)):
                print("  got", j, "size", b["sizes"][j])
