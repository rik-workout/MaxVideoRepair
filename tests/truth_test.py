#!/usr/bin/env python
"""Check against the truth: the index is removed from a copy of a healthy file, the program restores it,
then the frame tables are compared with the real ones. The originals are only read.

Usage: python tests/truth_test.py <file_with_group_list.json> [how many MB to take]
"""
import json, os, shutil, statistics, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLI = os.path.join(ROOT, "build", "release", "maxvideorepair-cli.exe")
WORK = os.path.join(ROOT, "_work", "truth")


def box(b, p, e):
    while p + 8 <= e:
        s = struct.unpack(">I", b[p : p + 4])[0]
        t = b[p + 4 : p + 8]
        hs = 8
        if s == 1:
            s = struct.unpack(">Q", b[p + 8 : p + 16])[0]
            hs = 16
        elif s == 0:
            s = e - p
        if s < 8 or p + s > e:
            return
        yield t, p + hs, p + s
        p += s


def find(b, p, e, *path):
    for t, a, z in box(b, p, e):
        if t == path[0]:
            return (a, z) if len(path) == 1 else find(b, a, z, *path[1:])


def top(path):
    size = os.path.getsize(path)
    res = []
    with open(path, "rb") as f:
        p = 0
        while p + 8 <= size:
            f.seek(p)
            h = f.read(16)
            s = struct.unpack(">I", h[:4])[0]
            t = h[4:8]
            hs = 8
            if s == 1:
                s = struct.unpack(">Q", h[8:16])[0]
                hs = 16
            elif s == 0:
                s = size - p
            res.append((t, p, s, hs))
            if s < 8:
                break
            p += s
    return res


def tracks(path):
    mv = [x for x in top(path) if x[0] == b"moov"][0]
    with open(path, "rb") as f:
        f.seek(mv[1])
        b = f.read(mv[2])
    out = {}
    for t, x, y in box(b, 8, len(b)):
        if t != b"trak":
            continue
        md = find(b, x, y, b"mdia")
        st = find(b, *md, b"minf", b"stbl")
        hd = find(b, *md, b"hdlr")
        mh = find(b, *md, b"mdhd")
        h = b[hd[0] + 8 : hd[0] + 12].decode("latin1")
        if h not in ("vide", "soun"):
            continue
        v = b[mh[0]]
        ts = struct.unpack(">I", b[mh[0] + (20 if v else 12) : mh[0] + (24 if v else 16)])[0]
        z = find(b, *st, b"stsz")
        ss, n = struct.unpack(">II", b[z[0] + 4 : z[0] + 12])
        sizes = [ss] * n if ss else list(struct.unpack(f">{n}I", b[z[0] + 12 : z[0] + 12 + 4 * n]))
        c = find(b, *st, b"stco")
        if c:
            m = struct.unpack(">I", b[c[0] + 4 : c[0] + 8])[0]
            co = list(struct.unpack(f">{m}I", b[c[0] + 8 : c[0] + 8 + 4 * m]))
        else:
            c = find(b, *st, b"co64")
            m = struct.unpack(">I", b[c[0] + 4 : c[0] + 8])[0]
            co = list(struct.unpack(f">{m}Q", b[c[0] + 8 : c[0] + 8 + 8 * m]))
        sc = find(b, *st, b"stsc")
        k = struct.unpack(">I", b[sc[0] + 4 : sc[0] + 8])[0]
        stsc = [struct.unpack(">III", b[sc[0] + 8 + i * 12 : sc[0] + 20 + i * 12]) for i in range(k)]
        tt = find(b, *st, b"stts")
        k = struct.unpack(">I", b[tt[0] + 4 : tt[0] + 8])[0]
        dts = [0]
        for i in range(k):
            cnt, d = struct.unpack(">II", b[tt[0] + 8 + i * 8 : tt[0] + 16 + i * 8])
            for _ in range(cnt):
                dts.append(dts[-1] + d)
        cc = find(b, *st, b"ctts")
        ct = [0] * n
        if cc:
            k = struct.unpack(">I", b[cc[0] + 4 : cc[0] + 8])[0]
            i = 0
            for j in range(k):
                cnt, d = struct.unpack(">Ii", b[cc[0] + 8 + j * 8 : cc[0] + 16 + j * 8])
                for _ in range(cnt):
                    if i < n:
                        ct[i] = d
                        i += 1
        pos = []
        i = 0
        for ci, off in enumerate(co):
            spc = 1
            for fc, sp, _ in stsc:
                if ci + 1 >= fc:
                    spc = sp
            for _ in range(spc):
                if i < n:
                    pos.append(off)
                    off += sizes[i]
                    i += 1
        out[h] = dict(ts=ts, n=n, sizes=sizes, pos=pos, dts=dts, ct=ct)
    return out


def make_broken(src, dst, limit):
    """A copy of the start of a file without an index: as if the recording was cut."""
    mdat = [x for x in top(src) if x[0] == b"mdat"][0]
    end = min(mdat[1] + mdat[2], mdat[1] + mdat[3] + limit)
    with open(src, "rb") as f, open(dst, "wb") as o:
        remain = end
        while remain > 0:
            d = f.read(min(remain, 8 << 20))
            if not d:
                break
            o.write(d)
            remain -= len(d)
        o.seek(mdat[1])
        o.write(struct.pack(">I", 0))
    return end


def run(src, ref, limit, label):
    d = os.path.join(WORK, label)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    dst = os.path.join(d, "b_" + label + ".mp4")
    end = make_broken(src, dst, limit)
    out = os.path.join(d, "out")
    r = subprocess.run([CLI, "repair", dst, "-o", out, ref], capture_output=True, text=True, encoding="utf-8", errors="replace")
    print(f"--- {label}: {os.path.getsize(dst) / 1e6:.0f} MB")
    print("\n".join(l for l in r.stdout.splitlines() if l.startswith(("Result", "Size", "Time", "  Check", "  Video frames"))))
    res = [os.path.join(out, x) for x in os.listdir(out)] if os.path.isdir(out) else []
    if not res:
        print("NO RESULT")
        print(r.stdout[-1500:])
        os.remove(dst)
        return False
    A = tracks(src)
    B = tracks(res[0])
    ok = True
    for h in ("vide", "soun"):
        if h not in A:
            continue
        if h not in B:
            print("no track", h)
            ok = False
            continue
        a = A[h]
        b = B[h]
        true_idx = [i for i in range(a["n"]) if a["pos"][i] + a["sizes"][i] <= end]
        ts_ = [a["sizes"][i] for i in true_idx]
        got = b["sizes"]
        same = sum(1 for x, y in zip(ts_, got) if x == y)
        print(f"{h}: true {len(ts_)} got {len(got)} sizes matched {same}")
        if abs(len(ts_) - len(got)) > 3 or same < 0.995 * len(ts_):
            ok = False
        if h == "soun" and len(got) > 2:
            ta = [a["dts"][i] / a["ts"] for i in true_idx]
            tb = [x / b["ts"] for x in b["dts"][: len(got)]]
            m = min(len(ta), len(tb))
            err = [abs((ta[i] - ta[0]) - tb[i]) for i in range(m)]
            print(f"  audio time error: mean {statistics.mean(err) * 1000:.1f} ms, max {max(err) * 1000:.1f} ms")
        if h == "vide" and len(got) > 2:
            ta = [a["dts"][i] / a["ts"] for i in true_idx]
            tb = [x / b["ts"] for x in b["dts"][: len(got)]]
            m = min(len(ta), len(tb))
            base0 = ta[0]
            err = [abs((ta[i] - base0) - tb[i]) for i in range(m)]
            print(f"  frame time error: mean {statistics.mean(err) * 1000:.1f} ms, max {max(err) * 1000:.1f} ms; length {ta[m - 1] - base0:.1f} s vs {tb[m - 1]:.1f} s")
            pa = [a["dts"][i] + a["ct"][i] for i in true_idx[:m]]
            pb = [b["dts"][i] + b["ct"][i] for i in range(m)]
            oa = sorted(range(m), key=lambda i: pa[i])
            ob = sorted(range(m), key=lambda i: pb[i])
            print("  display order matched:", sum(1 for x, y in zip(oa, ob) if x == y), "of", m)
    print("RESULT:", "OK" if ok else "DIFFERENCES FOUND")
    os.remove(dst)
    return ok


if __name__ == "__main__":
    groups = json.load(open(sys.argv[1], encoding="utf-8"))
    limit = int(sys.argv[2]) * 1000000 if len(sys.argv) > 2 else 300000000
    tests = [
        ("x264_60fps", ["ftyp.free.mdat.moov", "67640033acb4"]),
        ("mf_vfr", ["mp42 ftyp.uuid.mdat.moov", "6764002aac2b403c", "ctts=False"]),
        ("mf_ctts", ["mp42 ftyp.uuid.mdat.moov", "6764002aac2b403c", "ctts=True"]),
        ("phone", ["mp42 ftyp.mdat.moov", "2764001fac56"]),
        ("main_prof", ["mp42 ftyp.uuid.mdat.moov", "674d402895a01e", "ctts=False"]),
        ("obs", ["iso4 ftyp.mdat.moov", "6764002aac2ca501"]),
        ("x264_bframes", ["ftyp.free.mdat.moov", "67640028acd940780227e5c044"]),
    ]
    results = []
    for label, sub in tests:
        files = []
        for k, v in groups.items():
            if all(s in k for s in sub):
                files += v
        files = sorted(set(files), key=os.path.getsize, reverse=True)
        if len(files) < 2:
            print("--- no pair for", label, len(files))
            continue
        results.append((label, run(files[0], files[1], limit, label)))
    print("\nSUMMARY:", results)
