#!/usr/bin/env python
"""Makes artificial videos for checking the interface: a test pattern and a sine wave for audio.
Creates healthy files of three "recording programs" and their broken copies without an index.
Usage: python tests/make_samples.py <folder>"""
import os, shutil, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FF = os.path.join(ROOT, ".tools", "ffmpeg", "ffmpeg.exe")
out = sys.argv[1]
broken = os.path.join(out, "broken")
good = os.path.join(out, "good")
for d in (broken, good):
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)

KINDS = {
    "Camo Studio Recording 2026-09-0{} 10-00-0{}": ("1280x720", "30", "testsrc2", ["-c:v", "libopenh264", "-b:v", "4M"], "48000"),
    "2026-08-1{} 12-30-0{}": ("1920x1080", "60", "testsrc", ["-c:v", "libopenh264", "-b:v", "8M"], "48000"),
    "20260710{}1200{}": ("640x480", "25", "smptebars", ["-c:v", "libopenh264", "-b:v", "2M"], "44100"),
}


def make(path, size, fps, src, codec, rate, seconds):
    cmd = [FF, "-y", "-hide_banner", "-v", "error", "-f", "lavfi", "-i", f"{src}=size={size}:rate={fps}",
           "-f", "lavfi", "-i", f"sine=frequency=440:sample_rate={rate}", "-t", str(seconds), *codec,
           "-c:a", "aac", "-b:a", "128k", path]
    subprocess.run(cmd, check=True)


def strip_moov(src, dst):
    """A copy with a cut recording: no index, and the mdat length is zero."""
    data = open(src, "rb").read()
    p = 0
    mdat = None
    moov = None
    while p + 8 <= len(data):
        s = struct.unpack(">I", data[p : p + 4])[0]
        t = data[p + 4 : p + 8]
        if t == b"mdat":
            mdat = p
        if t == b"moov":
            moov = p
        if s < 8:
            break
        p += s
    end = moov if moov and moov > mdat else len(data)
    head = bytearray(data[:end])
    head[mdat : mdat + 4] = b"\0\0\0\0"
    open(dst, "wb").write(head)


for pattern, (size, fps, src, codec, rate) in KINDS.items():
    for i in range(3):
        name = pattern.format(i + 1, i) + ".mp4"
        path = os.path.join(good, name)
        make(path, size, fps, src, codec, rate, 4 + i)
    name = pattern.format(5, 5) + ".mp4"
    tmp = os.path.join(out, "_tmp.mp4")
    make(tmp, size, fps, src, codec, rate, 12)
    strip_moov(tmp, os.path.join(broken, name))
    os.remove(tmp)
print("Done:", out)
