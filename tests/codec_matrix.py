#!/usr/bin/env python
"""Check of codecs against the truth. For each combination of video and audio a real recording and a sample are created.
The index is removed from a copy of the recording, the program repairs it, and the result is compared with the original
by the checksums of each decoded frame.

Usage: python tests/codec_matrix.py [part of a combination name] [--keep] [--hole]
With --hole the recording is not cut but damaged in the middle.
"""
import os, shutil, struct, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FF = os.environ.get("MR_FFMPEG") or os.path.join(ROOT, ".tools", "ffmpeg", "ffmpeg.exe")
CLI = os.environ.get("MR_CLI") or os.path.join(ROOT, "build", "release", "maxvideorepair-cli.exe")
WORK = os.path.join(ROOT, "_work", "matrix")

SIZE = "1280x720"
FPS = 30
SECONDS = 20

VIDEO = {
    "h264_mf": ["-c:v", "h264_mf", "-b:v", "6M", "-pix_fmt", "nv12"],
    "h264_nvenc": ["-c:v", "h264_nvenc", "-b:v", "6M", "-bf", "2", "-pix_fmt", "yuv420p"],
    "hevc_nvenc": ["-c:v", "hevc_nvenc", "-b:v", "6M", "-pix_fmt", "yuv420p", "-tag:v", "hvc1"],
    "hevc_nvenc_bf": ["-c:v", "hevc_nvenc", "-b:v", "6M", "-bf", "3", "-b_ref_mode", "middle", "-pix_fmt", "yuv420p", "-tag:v", "hvc1"],
    "hevc_nvenc_10bit": ["-c:v", "hevc_nvenc", "-b:v", "6M", "-profile:v", "main10", "-pix_fmt", "p010le", "-tag:v", "hvc1"],
    "hevc_kvazaar": ["-c:v", "libkvazaar", "-b:v", "4M", "-pix_fmt", "yuv420p", "-kvazaar-params", "preset=ultrafast", "-tag:v", "hvc1"],
    "prores_hq": ["-c:v", "prores_ks", "-profile:v", "hq", "-pix_fmt", "yuv422p10le"],
    "prores_4444": ["-c:v", "prores_ks", "-profile:v", "4444", "-pix_fmt", "yuv444p10le"],
    "mjpeg": ["-c:v", "mjpeg", "-q:v", "4", "-pix_fmt", "yuvj420p"],
    "dnxhd": ["-c:v", "dnxhd", "-b:v", "90M", "-pix_fmt", "yuv422p"],
    "dnxhr": ["-c:v", "dnxhd", "-profile:v", "dnxhr_sq", "-pix_fmt", "yuv422p"],
    "av1_svt": ["-c:v", "libsvtav1", "-preset", "10", "-crf", "40", "-pix_fmt", "yuv420p"],
    "av1_aom": ["-c:v", "libaom-av1", "-cpu-used", "8", "-b:v", "2M", "-row-mt", "1", "-pix_fmt", "yuv420p", "-lag-in-frames", "0"],
    # The frame header and its parts are separate blocks: hardware encoders often write this way.
    "av1_tilegroups": ["-c:v", "libaom-av1", "-cpu-used", "8", "-b:v", "2M", "-row-mt", "1", "-pix_fmt", "yuv420p", "-lag-in-frames", "0",
                       "-tile-columns", "1", "-tile-rows", "1", "-aom-params", "num-tile-groups=2"],
    "vp9": ["-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8", "-b:v", "3M", "-pix_fmt", "yuv420p", "-lag-in-frames", "0"],
    "vp9_altref": ["-c:v", "libvpx-vp9", "-deadline", "good", "-cpu-used", "5", "-b:v", "3M", "-pix_fmt", "yuv420p", "-auto-alt-ref", "1", "-lag-in-frames", "16"],
}

AUDIO = {
    "none": [],
    "aac": ["-c:a", "aac", "-b:a", "192k"],
    "pcm16": ["-c:a", "pcm_s16le"],
    "pcm24": ["-c:a", "pcm_s24le"],
    "ac3": ["-c:a", "ac3", "-b:a", "384k"],
    "eac3": ["-c:a", "eac3", "-b:a", "384k"],
    "opus": ["-c:a", "libopus", "-b:a", "128k"],
    "opus_cbr": ["-c:a", "libopus", "-b:a", "128k", "-vbr", "off"],
    "alac": ["-c:a", "alac"],
    "flac": ["-c:a", "flac"],
}

# (name, video, audio, container)
CASES = []
for v in VIDEO:
    CASES.append((f"{v}+aac", v, "aac", "mov" if v.startswith(("prores", "dnx", "mjpeg")) else "mp4"))
for a in AUDIO:
    if a != "aac":
        CASES.append((f"hevc_nvenc+{a}", "hevc_nvenc", a, "mov" if a.startswith("pcm") else "mp4"))
for a in ("pcm16", "pcm24", "alac", "none"):
    CASES.append((f"prores_hq+{a}", "prores_hq", a, "mov"))
CASES.append(("h264_mf+pcm16", "h264_mf", "pcm16", "mov"))
CASES.append(("h264_nvenc+pcm16", "h264_nvenc", "pcm16", "mov"))
CASES.append(("h264_nvenc+ac3", "h264_nvenc", "ac3", "mp4"))
CASES.append(("h264_nvenc+flac", "h264_nvenc", "flac", "mp4"))
CASES.append(("h264_nvenc+opus", "h264_nvenc", "opus", "mp4"))
CASES.append(("h264_nvenc+alac", "h264_nvenc", "alac", "mp4"))
CASES.append(("mjpeg+pcm16", "mjpeg", "pcm16", "mov"))
CASES.append(("dnxhd+pcm16", "dnxhd", "pcm16", "mov"))
CASES.append(("dnxhr+pcm24", "dnxhr", "pcm24", "mov"))
CASES.append(("av1_svt+opus", "av1_svt", "opus", "mp4"))
CASES.append(("av1_svt+none", "av1_svt", "none", "mp4"))
CASES.append(("av1_aom+opus", "av1_aom", "opus", "mp4"))
CASES.append(("av1_tilegroups+opus", "av1_tilegroups", "opus", "mp4"))
CASES.append(("av1_svt+flac", "av1_svt", "flac", "mp4"))
CASES.append(("av1_svt+ac3", "av1_svt", "ac3", "mp4"))
CASES.append(("vp9+flac", "vp9", "flac", "mp4"))
CASES.append(("vp9+ac3", "vp9", "ac3", "mp4"))
CASES.append(("vp9+opus", "vp9", "opus", "mp4"))
CASES.append(("vp9+none", "vp9", "none", "mp4"))
CASES.append(("vp9_altref+none", "vp9_altref", "none", "mp4"))


def make(path, v, a, seed):
    """Creates a recording. Picture and sound have noise: this makes the data look real and keeps it from compressing to nothing."""
    if os.path.exists(path):
        return True
    cmd = [FF, "-hide_banner", "-nostdin", "-v", "error", "-y",
           "-f", "lavfi", "-i", f"testsrc2=s={SIZE}:r={FPS}:d={SECONDS},noise=alls=10:allf=t:all_seed={seed}"]
    if AUDIO[a]:
        cmd += ["-f", "lavfi", "-i", f"anoisesrc=d={SECONDS}:c=pink:r=48000:a=0.2:s={seed},aformat=channel_layouts=stereo"]
    cmd += VIDEO[v] + AUDIO[a] + ["-strict", "-2", "-shortest", path]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode != 0 or not os.path.exists(path):
        print("    could not create:", (r.stderr or "").strip()[-300:])
        if os.path.exists(path):
            os.remove(path)
        return False
    return True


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


def make_broken(src, dst, keep=0.8, hole=False):
    """A copy of the start of a file without an index: as if the recording was cut at 80%.
    With hole=True the recording is complete, but 64 KB in the middle of the data are wiped."""
    atoms = top(src)
    mdat = [x for x in atoms if x[0] == b"mdat"][0]
    end = mdat[1] + mdat[3] + int((mdat[2] - mdat[3]) * (1.0 if hole else keep))
    with open(src, "rb") as f, open(dst, "wb") as o:
        o.write(f.read(end))
        o.seek(mdat[1])
        o.write(struct.pack(">I", 0))
        if hole:
            o.seek(mdat[1] + mdat[3] + (mdat[2] - mdat[3]) // 2)
            o.write(bytes(64 * 1024))


def hashes(path, stream):
    """Frame checksums of one track: video after decoding, audio as is, by packets."""
    cmd = [FF, "-hide_banner", "-nostdin", "-v", "error", "-i", path, "-map", f"0:{stream}:0"]
    if stream == "a":
        cmd += ["-c", "copy"]
    cmd += ["-f", "framemd5", "-"]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode != 0:
        return None, r.stderr.strip()[-200:]
    return [l.rsplit(",", 1)[1].strip() for l in r.stdout.splitlines() if l and not l.startswith("#")], r.stderr.strip()[:200]


def pcm_bytes(path):
    """Uncompressed audio is split into packets differently, so the bytes themselves are compared."""
    cmd = [FF, "-hide_banner", "-nostdin", "-v", "error", "-i", path, "-map", "0:a:0", "-c", "copy", "-f", "data", "-"]
    r = subprocess.run(cmd, capture_output=True)
    return r.stdout if r.returncode == 0 else None


def prefix_match(a, b):
    """What share of the result's frames matches the original, going in a row from the start."""
    n = 0
    for x, y in zip(a, b):
        if x != y:
            break
        n += 1
    same = sum(1 for x, y in zip(a, b) if x == y)
    return n, same


def key_gap(path):
    """The largest distance between keyframes. Only video has an stss table."""
    moov = [x for x in top(path) if x[0] == b"moov"][0]
    with open(path, "rb") as f:
        f.seek(moov[1])
        b = f.read(moov[2])
    at = b.find(b"stss")
    if at < 0:
        return 1
    n = struct.unpack(">I", b[at + 8:at + 12])[0]
    keys = struct.unpack(f">{n}I", b[at + 12:at + 12 + 4 * n])
    total = sum(1 for _ in hashes(path, "v")[0])
    return max(y - x for x, y in zip(keys + (total + 1,), keys[1:] + (total + 1,))) if n > 1 else total


def run_hole(name, v, a, ext):
    """Damage in the middle of a file. Frames from it to the next keyframe cannot be recovered, the rest must match."""
    d = os.path.join(WORK, name + "_hole")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    os.makedirs(os.path.join(WORK, "_src"), exist_ok=True)
    src = os.path.join(WORK, "_src", f"{v}_{a}_rec.{ext}")
    ref = os.path.join(WORK, "_src", f"{v}_{a}_ref.{ext}")
    if not make(src, v, a, 1) or not make(ref, v, a, 2):
        return "NOT CREATED", ""
    broken = os.path.join(d, f"broken.{ext}")
    make_broken(src, broken, hole=True)
    out = os.path.join(d, "out")
    r = subprocess.run([CLI, "repair", broken, "-o", out, ref], capture_output=True, text=True, encoding="utf-8", errors="replace")
    itog = next((l for l in r.stdout.splitlines() if l.startswith("Result")), "no result line")
    res = [os.path.join(out, x) for x in os.listdir(out)] if os.path.isdir(out) else []
    if not res:
        return "NOT REPAIRED", itog[:110]
    A, _ = hashes(src, "v")
    B, err = hashes(res[0], "v")
    if B is None:
        shutil.rmtree(d, ignore_errors=True)
        return "ERROR", f"the video cannot be read: {err}"
    good = len(set(A) & set(B))
    wrong = len(set(B) - set(A))
    info = f"correct frames {good} of {len(A)}, distorted {wrong} | {itog[:80]}"
    shutil.rmtree(d, ignore_errors=True)
    # A margin of 20 frames: the damage itself takes several frames and lands on their boundary.
    if good < len(A) - 5 and "Result [2]" in itog:
        return "NO WARNING", info  # frames were lost, but the program said that all is well
    return ("OK" if good >= len(A) - key_gap(src) - 20 else "DIFFERENT"), info


def run(name, v, a, ext, keep_files):
    d = os.path.join(WORK, name)
    os.makedirs(d, exist_ok=True)
    os.makedirs(os.path.join(WORK, "_src"), exist_ok=True)
    src = os.path.join(WORK, "_src", f"{v}_{a}_rec.{ext}")
    ref = os.path.join(WORK, "_src", f"{v}_{a}_ref.{ext}")
    if not make(src, v, a, 1) or not make(ref, v, a, 2):
        return "NOT CREATED", ""
    broken = os.path.join(d, f"broken.{ext}")
    make_broken(src, broken)
    out = os.path.join(d, "out")
    shutil.rmtree(out, ignore_errors=True)
    t0 = time.time()
    r = subprocess.run([CLI, "repair", broken, "-o", out, ref], capture_output=True, text=True, encoding="utf-8", errors="replace")
    dt = time.time() - t0
    itog = next((l for l in r.stdout.splitlines() if l.startswith("Result")), "no result line")
    res = [os.path.join(out, x) for x in os.listdir(out)] if os.path.isdir(out) else []
    if not res:
        reason = [l.strip() for l in r.stdout.splitlines() if "Does not fit" in l or "not found" in l or "recognized" in l][:2]
        return "NOT REPAIRED", f"{itog} | {' | '.join(reason)}"
    A, _ = hashes(src, "v")
    B, err = hashes(res[0], "v")
    if B is None:
        return "ERROR", f"the video cannot be read: {err}"
    vp, vs = prefix_match(A, B)
    video_ok = len(B) >= 3 and vp >= len(B) - 2 and len(B) >= 0.7 * len(A)
    info = f"frames {vp}/{len(B)} of {len(A)}"
    audio_ok = True
    if v.startswith("vp9") and a in ("opus", "opus_cbr", "pcm16", "pcm24"):
        # Audio without boundaries cannot be separated from frames without a length: the program must warn about it.
        audio_ok = "this audio format cannot be separated" in itog
        info += " | audio is not recoverable, the warning is there" if audio_ok else " | no audio warning"
    elif a.startswith("pcm"):
        pa, pb = pcm_bytes(src), pcm_bytes(res[0])
        if not pa or not pb:
            audio_ok = False
            info += " | no audio"
        else:
            n = min(len(pa), len(pb))
            same = sum(1 for i in range(0, n, 4096) if pa[i:i + 4096] == pb[i:i + 4096])
            total = (n + 4095) // 4096
            audio_ok = same >= 0.98 * total and len(pb) >= 0.7 * len(pa)
            info += f" | audio blocks {same}/{total}, bytes {len(pb)} of {len(pa)}"
    elif AUDIO[a]:
        Aa, _ = hashes(src, "a")
        Ba, err = hashes(res[0], "a")
        if Ba is None or not Ba:
            audio_ok = False
            info += " | no audio"
        else:
            # Counts how many packets of the result are in the original: one wrong boundary must not shift the whole count.
            asame = len(set(Aa) & set(Ba))
            share = asame / max(1, len(Ba))
            audio_ok = share >= 0.98 and len(Ba) >= 0.7 * len(Aa)
            info += f" | audio {asame}/{len(Ba)} of {len(Aa)}"
    info += f" | {dt:.1f} s | {itog}"
    if not keep_files:
        shutil.rmtree(d, ignore_errors=True)
    return ("OK" if video_ok and audio_ok else "DIFFERENT"), info


if __name__ == "__main__":
    args = [x for x in sys.argv[1:] if not x.startswith("--")]
    keep_files = "--keep" in sys.argv
    hole = "--hole" in sys.argv
    wanted = args[0] if args else ""
    summary = {}
    for name, v, a, ext in CASES:
        if wanted and wanted not in name:
            continue
        status, info = run_hole(name, v, a, ext) if hole else run(name, v, a, ext, keep_files)
        summary[status] = summary.get(status, 0) + 1
        print(f"{status:12} {name:24} {info}", flush=True)
    print("TOTAL:", summary)
