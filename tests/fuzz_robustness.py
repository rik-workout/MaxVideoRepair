#!/usr/bin/env python
"""Feeds damaged files to the program and looks for crashes, hangs and memory errors.

Use it with the sanitized build from tests/build_sanitized.sh. Every run is repeatable: the
seed decides every mutation. The files that break the program are kept in <work>/crashes.

    python tests/fuzz_robustness.py --samples <folder with .mp4/.mov> [--rounds 300] [--seed 1]

Environment: MR_CLI is the program to test, MR_FUZZ_WORK is the work folder.
"""
import argparse
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLI = os.environ.get("MR_CLI") or os.path.join(ROOT, "_work", "asan", "maxvideorepair-cli-asan.exe")
WORK = os.environ.get("MR_FUZZ_WORK") or os.path.join(ROOT, "_work", "fuzz")
LIMIT = 90  # seconds per run: longer means the program hung

CONTAINER_ATOMS = {b"moov", b"trak", b"mdia", b"minf", b"stbl", b"edts", b"udta", b"dinf", b"meta"}
SANITIZER = re.compile(r"AddressSanitizer|runtime error:|UndefinedBehaviorSanitizer|SUMMARY:|Assertion failed|terminate called", re.I)


def atoms(data, start=0, end=None, depth=0):
    """Offsets of all boxes in the moov tree, walking only through known containers."""
    end = len(data) if end is None else end
    found = []
    pos = start
    while pos + 8 <= end:
        size = struct.unpack(">I", data[pos:pos + 4])[0]
        kind = data[pos + 4:pos + 8]
        header = 8
        if size == 1 and pos + 16 <= end:
            size = struct.unpack(">Q", data[pos + 8:pos + 16])[0]
            header = 16
        elif size == 0:
            size = end - pos
        if size < header or pos + size > end:
            break
        found.append((kind, pos, size, header))
        if depth < 8 and kind in CONTAINER_ATOMS:
            found += atoms(data, pos + header, pos + size, depth + 1)
        pos += size
    return found


def interesting(rng):
    return rng.choice([0, 1, 2, 7, 8, 16, 0x7F, 0x80, 0xFF, 0x100, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, rng.getrandbits(32)])


def mutate_moov(data, rng):
    """Damages the index tables of a healthy file: this is the reader's riskiest input."""
    out = bytearray(data)
    boxes = [b for b in atoms(data) if b[0] != b"mdat"]
    if not boxes:
        return out
    for _ in range(rng.randint(1, 6)):
        kind, pos, size, header = rng.choice(boxes)
        action = rng.randint(0, 4)
        if action == 0:   # box size
            out[pos:pos + 4] = struct.pack(">I", interesting(rng))
        elif action == 1 and size >= header + 4:  # a number inside the box
            at = pos + header + rng.randrange(0, max(1, (size - header - 3) // 4)) * 4
            out[at:at + 4] = struct.pack(">I", interesting(rng))
        elif action == 2 and size > header:  # random bytes
            at = pos + rng.randrange(header, size)
            for i in range(rng.randint(1, 16)):
                if at + i < len(out):
                    out[at + i] = rng.getrandbits(8)
        elif action == 3 and size >= header + 8:  # table entry count
            at = pos + header + 4
            out[at:at + 4] = struct.pack(">I", interesting(rng))
        else:  # box name
            out[pos + 4:pos + 8] = rng.choice([b"moov", b"trak", b"stsd", b"avcC", b"hvcC", b"mdat", b"free", b"\0\0\0\0"])
    return out


def strip_moov(data):
    """Turns a healthy file into a broken one: no index, as after a cut recording."""
    top = atoms(data, depth=8)
    mdat = next((b for b in top if b[0] == b"mdat"), None)
    if mdat is None:
        return bytearray(data)
    out = bytearray(data[:mdat[1] + mdat[2]])
    out[mdat[1]:mdat[1] + 4] = b"\0\0\0\0"
    return out


def mutate_media(data, rng):
    """Damages the frames themselves, the way a bad disk or a bad card would."""
    out = strip_moov(data)
    for _ in range(rng.randint(1, 40)):
        action = rng.randint(0, 3)
        at = rng.randrange(0, max(1, len(out)))
        if action == 0:
            out[at] = rng.getrandbits(8)
        elif action == 1:
            n = min(rng.choice([4, 64, 4096, 65536]), len(out) - at)
            out[at:at + n] = bytes(n)
        elif action == 2:
            n = min(rng.choice([4, 64, 4096]), len(out) - at)
            out[at:at + n] = rng.randbytes(n)
        else:  # NAL length of a frame set to something huge
            if at + 4 <= len(out):
                out[at:at + 4] = struct.pack(">I", interesting(rng))
    if rng.random() < 0.5:
        del out[rng.randrange(len(out) // 2, len(out)):]
    return out


def garbage(rng):
    size = rng.choice([0, 1, 4, 7, 8, 15, 16, 32, 1024, 70000])
    prefix = rng.choice([b"", b"\0\0\0\x18ftypisom", b"\x1a\x45\xdf\xa3", b"\x47", b"FLV\x01", b"RIFF\0\0\0\0AVI ", b"\0\0\0\x08mdat", b"\0\0\0\x01mdat" + b"\xff" * 8])
    return prefix + rng.randbytes(size)


def run(args):
    start = time.time()
    try:
        r = subprocess.run([CLI] + args, capture_output=True, timeout=LIMIT)
    except subprocess.TimeoutExpired:
        return "HANG", "", time.time() - start
    text = (r.stdout + r.stderr).decode("utf-8", "replace")
    if SANITIZER.search(text):
        return "SANITIZER", text, time.time() - start
    # 0 and 1 are normal answers. Anything else, for example 0xC0000005, is a crash.
    if r.returncode not in (0, 1, 2):
        return f"CRASH {r.returncode & 0xFFFFFFFF:#x}", text, time.time() - start
    return "ok", text, time.time() - start


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--samples", required=True)
    ap.add_argument("--rounds", type=int, default=300)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()

    names = sorted(x for x in os.listdir(a.samples) if x.lower().endswith((".mp4", ".mov")) and os.path.getsize(os.path.join(a.samples, x)) < 40_000_000)
    if not names:
        sys.exit("no samples")
    tmp = os.path.join(WORK, "tmp")
    keep = os.path.join(WORK, "crashes")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    os.makedirs(keep, exist_ok=True)
    rng = random.Random(a.seed)
    bad = {}
    slowest = 0.0

    for i in range(a.rounds):
        name = rng.choice(names)
        ext = os.path.splitext(name)[1]
        with open(os.path.join(a.samples, name), "rb") as f:
            data = f.read()
        case = rng.choice(["moov_probe", "moov_probe", "moov_ref", "media", "media_cut", "garbage"])
        target = os.path.join(tmp, f"t{ext}")
        ref = os.path.join(tmp, f"r{ext}")
        out = os.path.join(tmp, "out")
        shutil.rmtree(out, ignore_errors=True)
        if case == "moov_probe":
            payload = mutate_moov(data, rng)
            with open(target, "wb") as f:
                f.write(payload)
            cmd = ["probe", target]
        elif case == "moov_ref":
            # A damaged sample against an intact broken file: settings from the sample drive the whole scan.
            with open(target, "wb") as f:
                f.write(strip_moov(data))
            with open(ref, "wb") as f:
                f.write(mutate_moov(data, rng))
            cmd = ["repair", target, "-o", out, ref]
        elif case in ("media", "media_cut"):
            with open(target, "wb") as f:
                f.write(mutate_media(data, rng))
            with open(ref, "wb") as f:
                f.write(data)
            cmd = ["repair", target, "-o", out, ref]
        else:
            target = os.path.join(tmp, "t" + rng.choice([".mp4", ".mov", ".mkv", ".ts", ".flv", ".avi"]))
            with open(target, "wb") as f:
                f.write(garbage(rng))
            cmd = ["probe", target]

        status, text, seconds = run(cmd)
        slowest = max(slowest, seconds)
        if status != "ok":
            bad[status] = bad.get(status, 0) + 1
            where = os.path.join(keep, f"seed{a.seed}_{i}")
            os.makedirs(where, exist_ok=True)
            shutil.copy(target, where)
            if os.path.exists(ref) and case != "moov_probe" and case != "garbage":
                shutil.copy(ref, where)
            with open(os.path.join(where, "report.txt"), "w", encoding="utf-8") as f:
                f.write(f"{status}\nsample: {name}\ncase: {case}\ncommand: {cmd}\n\n{text}")
            summary = next((l for l in text.splitlines() if "SUMMARY" in l or "runtime error" in l), "")
            print(f"[{i}] {status} {case} {name}: {summary[:160]}", flush=True)
        if i % 25 == 24:
            print(f"... {i + 1}/{a.rounds}, problems: {sum(bad.values())}, slowest run: {slowest:.0f} s", flush=True)

    print(f"TOTAL: {a.rounds} runs, problems: {bad or 'none'}, slowest run: {slowest:.0f} s", flush=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
