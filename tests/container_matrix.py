#!/usr/bin/env python
"""Check of the MKV, TS, M2TS, MTS, FLV and AVI containers. A real recording is created, then it is cut
or damaged in the middle, the program repairs it, and the frames of the result are compared with the original.

Usage: python tests/container_matrix.py [part of a name]
"""
import os, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FF = os.environ.get("MR_FFMPEG") or os.path.join(ROOT, ".tools", "ffmpeg", "ffmpeg.exe")
CLI = os.environ.get("MR_CLI") or os.path.join(ROOT, "build", "release", "maxvideorepair-cli.exe")
WORK = os.path.join(ROOT, "_work", "containers")

GOP = 250  # the default of ffmpeg and encoders
H264 = ["-c:v", "h264_nvenc", "-b:v", "6M", "-pix_fmt", "yuv420p"]
HEVC = ["-c:v", "hevc_nvenc", "-b:v", "6M", "-pix_fmt", "yuv420p"]
CASES = [
    ("mkv_h264_aac", ".mkv", H264 + ["-c:a", "aac"], []),
    ("mkv_hevc_opus", ".mkv", HEVC + ["-c:a", "libopus", "-b:a", "128k"], []),
    ("mkv_vp9_opus", ".webm", ["-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8", "-b:v", "3M", "-c:a", "libopus"], []),
    ("mkv_av1_flac", ".mkv", ["-c:v", "libsvtav1", "-preset", "10", "-crf", "40", "-c:a", "flac"], []),
    ("mkv_mjpeg_pcm", ".mkv", ["-c:v", "mjpeg", "-q:v", "4", "-pix_fmt", "yuvj420p", "-c:a", "pcm_s16le"], []),
    ("ts_h264_aac", ".ts", H264 + ["-c:a", "aac"], []),
    ("ts_hevc_ac3", ".ts", HEVC + ["-c:a", "ac3"], []),
    ("ts_mpeg2_mp2", ".ts", ["-c:v", "mpeg2video", "-b:v", "8M", "-c:a", "mp2"], []),
    ("m2ts_h264_ac3", ".m2ts", H264 + ["-c:a", "ac3"], ["-mpegts_m2ts_mode", "1"]),
    ("mts_avchd", ".MTS", H264 + ["-c:a", "ac3"], ["-mpegts_m2ts_mode", "1", "-f", "mpegts"]),
    ("flv_h264_aac", ".flv", H264 + ["-c:a", "aac"], []),
    ("flv_flv1_mp3", ".flv", ["-c:v", "flv", "-b:v", "4M", "-c:a", "libmp3lame"], []),
    ("avi_mjpeg_pcm", ".avi", ["-c:v", "mjpeg", "-q:v", "4", "-pix_fmt", "yuvj420p", "-c:a", "pcm_s16le"], []),
    ("avi_mpeg4_mp3", ".avi", ["-c:v", "mpeg4", "-b:v", "6M", "-c:a", "libmp3lame"], []),
    ("avi_h264_pcm", ".avi", H264 + ["-c:a", "pcm_s16le"], []),
]


def make(path, enc, mux):
    if os.path.exists(path):
        return True
    cmd = [FF, "-hide_banner", "-nostdin", "-v", "error", "-y",
           "-f", "lavfi", "-i", "testsrc2=s=1280x720:r=30:d=20,noise=alls=10:allf=t:all_seed=1",
           "-f", "lavfi", "-i", "anoisesrc=d=20:c=pink:r=48000:a=0.2:s=1,aformat=channel_layouts=stereo"]
    cmd += enc + mux + ["-shortest", path]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode != 0 or not os.path.exists(path):
        print("    could not create:", (r.stderr or "").strip()[-250:])
        return False
    return True


def video_hashes(path):
    cmd = [FF, "-hide_banner", "-nostdin", "-v", "quiet", "-i", path, "-map", "0:v:0", "-f", "framemd5", "-"]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return [l.rsplit(",", 1)[1].strip() for l in r.stdout.splitlines() if l and not l.startswith("#")]


def has_audio(path):
    cmd = [FF, "-hide_banner", "-nostdin", "-v", "quiet", "-i", path, "-map", "0:a:0", "-c", "copy", "-f", "null", "-"]
    return subprocess.run(cmd, capture_output=True).returncode == 0


def run_one(label, src, damage):
    d = os.path.join(WORK, "run")
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    broken = os.path.join(d, "broken" + os.path.splitext(src)[1])
    data = open(src, "rb").read()
    if damage == "cut":
        data = data[: int(len(data) * 0.8)]
    elif damage == "hole":
        at = int(len(data) * 0.5)
        data = data[:at] + bytes(64 * 1024) + data[at + 64 * 1024 :]
    open(broken, "wb").write(data)
    out = os.path.join(d, "out")
    r = subprocess.run([CLI, "repair", broken, "-o", out], capture_output=True, text=True, encoding="utf-8", errors="replace")
    itog = next((l for l in r.stdout.splitlines() if l.startswith("Result")), "no result line")
    res = [os.path.join(out, x) for x in os.listdir(out)] if os.path.isdir(out) else []
    if not res:
        return False, f"{damage}: NOT REPAIRED | {itog} {r.stdout[-200:]!r}"
    A = video_hashes(src)
    B = video_hashes(res[0])
    common = len(set(A) & set(B))
    if damage == "hole":
        # Frames from the damage to the next keyframe cannot be recovered: they refer to the damaged data.
        # The H.264 decoder shows them distorted and H.265 drops them, so only correct frames are counted.
        # In these recordings a keyframe comes at least once every GOP frames.
        ok = common >= len(A) - GOP - 10 and has_audio(res[0])
    else:
        expected = 0.75 if damage != "none" else 0.99
        ok = len(B) >= expected * len(A) and common >= expected * len(A) * 0.8 and has_audio(res[0])
    return ok, f"{damage}: frames {len(B)} of {len(A)}, matched {common}, {os.path.splitext(res[0])[1]}, audio {'yes' if has_audio(res[0]) else 'NO'} | {itog[:70]}"


if __name__ == "__main__":
    wanted = sys.argv[1] if len(sys.argv) > 1 else ""
    os.makedirs(WORK, exist_ok=True)
    total = {True: 0, False: 0}
    for name, ext, enc, mux in CASES:
        if wanted and wanted not in name:
            continue
        src = os.path.join(WORK, name + ext)
        if not make(src, enc, mux):
            print(f"NOT CREATED  {name}")
            continue
        for damage in ("none", "cut", "hole"):
            ok, info = run_one(name, src, damage)
            total[ok] += 1
            print(f"{'OK' if ok else 'PROBLEM':10} {name:16} {info}", flush=True)
    print("TOTAL: passed", total[True], "problems", total[False])
