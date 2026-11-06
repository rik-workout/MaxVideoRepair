#!/usr/bin/env python
"""Check of recordings with timed metadata between the frames, the way iPhones and iPads write them.
Each frame gets its metadata items, written as a row after every portion of 15 frames, and a spare index (hoov) lies among the
frames. The index is removed, the recording is cut or damaged in the middle, and the stored frames of the result are compared
with the original by their checksums. Without knowing these rows the program loses the last frame of every portion, and without
knowing the spare index it reports damage and takes the codec settings inside it for frames.

Usage: python tests/metadata_tracks.py
"""
import hashlib
import os
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import truth_test as tt  # noqa: E402

FF = os.environ.get("MR_FFMPEG") or os.path.join(ROOT, ".tools", "ffmpeg", "ffmpeg.exe")
CLI = os.environ.get("MR_CLI") or os.path.join(ROOT, "build", "release", "maxvideorepair-cli.exe")
WORK = os.path.join(ROOT, "_work", "metadata")
PORTION = 15
HOLE = 64 * 1024
CODECS = {
    "h264": ["-c:v", "h264_mf", "-b:v", "4M", "-pix_fmt", "nv12"],
    "h265": ["-c:v", "libkvazaar", "-b:v", "3M", "-pix_fmt", "yuv420p", "-kvazaar-params", "preset=ultrafast", "-tag:v", "hvc1"],
}


def make(path, video, tone):
    subprocess.run([FF, "-y", "-hide_banner", "-v", "error", "-f", "lavfi", "-i", "testsrc2=s=640x360:r=30", "-f", "lavfi", "-i", f"sine={tone}:r=48000",
                    "-t", "20", *video, "-c:a", "aac", path], check=True)


def item(size, n):
    body = struct.pack(">I4s", size - 8, b"crec") + bytes((n * 37 + i) % 256 for i in range(size - 16))
    return struct.pack(">II", size, 1) + body


def with_metadata(src, dst):
    """Rewrites a recording without its index, adding the rows. Returns where each frame went."""
    tracks = tt.tracks(src)
    samples = sorted([(p, s, "v") for p, s in zip(tracks["vide"]["pos"], tracks["vide"]["sizes"])] +
                     [(p, s, "a") for p, s in zip(tracks["soun"]["pos"], tracks["soun"]["sizes"])])
    frames, count = [], 0
    with open(src, "rb") as f, open(dst, "wb") as o:
        atoms = tt.top(src)
        ftyp = next(a for a in atoms if a[0] == b"ftyp")
        f.seek(ftyp[1])
        o.write(f.read(ftyp[2]))
        moov = next(a for a in atoms if a[0] == b"moov")
        f.seek(moov[1] + moov[3])
        spare = f.read(moov[2] - moov[3])
        o.write(struct.pack(">I4s", 0, b"mdat"))
        for pos, size, kind in samples:
            f.seek(pos)
            at = o.tell()
            o.write(f.read(size))
            if kind == "v":
                frames.append((at, size))
                count += 1
                if count % PORTION == 0:
                    for n in range(PORTION):
                        o.write(item(100, count + n))
                    for n in range(PORTION):
                        o.write(item(176, count + n))
                if count == PORTION * 7:
                    o.write(struct.pack(">I4s", len(spare) + 8, b"hoov") + spare)
                    o.write(struct.pack(">I4s", 8, b"wide") + struct.pack(">I4s", 0, b"mdat"))
    return frames


def packets(path):
    r = subprocess.run([FF, "-hide_banner", "-nostdin", "-v", "error", "-i", path, "-map", "0:v:0", "-c", "copy", "-f", "framemd5", "-"],
                       capture_output=True, text=True)
    return [line.split(",")[-1].strip() for line in r.stdout.splitlines() if line and not line.startswith("#")]


def check(name, src, ref, mode):
    case = os.path.join(WORK, f"{name}_{mode}")
    shutil.rmtree(case, ignore_errors=True)
    os.makedirs(case)
    broken = os.path.join(case, "broken.mov")
    frames = with_metadata(src, broken)
    size = os.path.getsize(broken)
    if mode == "cut":
        end, hole = int(size * 0.8), None
        with open(broken, "r+b") as f:
            f.truncate(end)
    else:
        end, hole = size, (size // 2, size // 2 + HOLE)
        with open(broken, "r+b") as f:
            f.seek(hole[0])
            f.write(bytes(HOLE))
    with open(src, "rb") as f:
        whole = []
        tracks = tt.tracks(src)["vide"]
        for pos, length in zip(tracks["pos"], tracks["sizes"]):
            f.seek(pos)
            whole.append(hashlib.md5(f.read(length)).hexdigest())
    expected = [h for h, (at, length) in zip(whole, frames)
                if at + length <= end and not (hole and at < hole[1] and at + length > hole[0])]
    out = os.path.join(case, "out")
    r = subprocess.run([CLI, "repair", broken, "-o", out, ref], capture_output=True, text=True, encoding="utf-8", errors="replace", stdin=subprocess.DEVNULL)
    results = os.listdir(out) if os.path.isdir(out) else []
    if not results:
        print(f"FAIL {name} {mode}: no result, code {r.returncode}")
        return False
    stored = packets(os.path.join(out, results[0]))
    got = set(stored)
    missing = sum(1 for h in expected if h not in got)
    false_frames = sum(1 for h in stored if h not in set(whole))
    # The frame the cut or the hole runs into may be lost or kept with a piece missing, the others may not.
    ok = missing <= 1 and false_frames <= 1
    print(f"{'ok  ' if ok else 'FAIL'} {name} {mode}: {len(expected) - missing} of {len(expected)} frames, false frames {false_frames}")
    shutil.rmtree(case, ignore_errors=True)
    return ok


def long_first_audio_interval(src, dst):
    """A copy of a sample whose first audio interval is longer than the others, the way Android phones write it."""
    data = bytearray(open(src, "rb").read())
    moov = next(a for a in tt.top(src) if a[0] == b"moov")

    def children(start, end):
        p = start
        while p + 8 <= end:
            size = struct.unpack(">I", data[p:p + 4])[0]
            yield bytes(data[p + 4:p + 8]), p, size
            p += size

    def child(start, end, kind):
        return next(c for c in children(start, end) if c[0] == kind)

    for kind, trak, trak_size in children(moov[1] + 8, moov[1] + moov[2]):
        if kind != b"trak":
            continue
        mdia = child(trak + 8, trak + trak_size, b"mdia")
        hdlr = child(mdia[1] + 8, mdia[1] + mdia[2], b"hdlr")
        if data[hdlr[1] + 16:hdlr[1] + 20] != b"soun":
            continue
        minf = child(mdia[1] + 8, mdia[1] + mdia[2], b"minf")
        stbl = child(minf[1] + 8, minf[1] + minf[2], b"stbl")
        stts = child(stbl[1] + 8, stbl[1] + stbl[2], b"stts")
        entries = struct.unpack(">I", data[stts[1] + 12:stts[1] + 16])[0]
        count, delta = struct.unpack(">II", data[stts[1] + 16:stts[1] + 24])
        data[stts[1] + 12:stts[1] + 24] = struct.pack(">IIIII", entries + 1, 1, 1274, count - 1, delta)
        for at, size in ((moov[1], moov[2]), (trak, trak_size), (mdia[1], mdia[2]), (minf[1], minf[2]), (stbl[1], stbl[2]), (stts[1], stts[2])):
            data[at:at + 4] = struct.pack(">I", size + 8)
        break
    open(dst, "wb").write(data)


def check_audio_step(name, src, ref):
    """The sound must keep its speed whatever the first interval of the sample says."""
    case = os.path.join(WORK, f"{name}_step")
    shutil.rmtree(case, ignore_errors=True)
    os.makedirs(case)
    broken, sample, out = os.path.join(case, "broken.mov"), os.path.join(case, "sample.mov"), os.path.join(case, "out")
    long_first_audio_interval(ref, sample)
    with_metadata(src, broken)
    subprocess.run([CLI, "repair", broken, "-o", out, sample], capture_output=True, stdin=subprocess.DEVNULL)
    results = os.listdir(out) if os.path.isdir(out) else []
    if not results:
        print(f"FAIL {name} audio speed: no result")
        return False
    made = tt.tracks(os.path.join(out, results[0]))
    audio = made["soun"]
    seconds = audio["dts"][-1] / audio["ts"]
    expected = audio["n"] * 1024 / 48000
    video = made["vide"]["dts"][-1] / made["vide"]["ts"]
    ok = abs(seconds - expected) < 0.1 and abs(seconds - video) < 0.3
    print(f"{'ok  ' if ok else 'FAIL'} {name} audio speed: sound {seconds:.2f} s, expected {expected:.2f} s, picture {video:.2f} s")
    shutil.rmtree(case, ignore_errors=True)
    return ok


if __name__ == "__main__":
    os.makedirs(WORK, exist_ok=True)
    passed = True
    for name, video in CODECS.items():
        src, ref = os.path.join(WORK, f"{name}_rec.mov"), os.path.join(WORK, f"{name}_ref.mov")
        make(src, video, 440)
        make(ref, video, 660)
        for mode in ("cut", "hole"):
            passed = check(name, src, ref, mode) and passed
        passed = check_audio_step(name, src, ref) and passed
    sys.exit(0 if passed else 1)
