#!/usr/bin/env python
"""A strict check of finished videos: the whole file is decoded, and the frame count and all decoder messages are compared.
Success means only this: ffmpeg exited without an error, the frame count equals the index, and there are no errors.
Usage: python tests/verify_results.py <folder with broken files>"""
import os, re, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FF = os.path.join(ROOT, ".tools", "ffmpeg", "ffmpeg.exe")
CLI = os.path.join(ROOT, "bin", "maxvideorepair-cli.exe")
broken = sys.argv[1]
outdir = os.path.join(broken, "Repaired")
results = []
awake = subprocess.Popen([CLI, "keepawake", "14000"])
try:
    for name in sorted(os.listdir(broken), key=lambda n: os.path.getsize(os.path.join(broken, n)) if os.path.isfile(os.path.join(broken, n)) else 0):
        src = os.path.join(broken, name)
        if not os.path.isfile(src):
            continue
        stem = os.path.splitext(name)[0]
        found = [f for f in os.listdir(outdir) if f.startswith(stem + "_repaired") and not f.endswith(".part")]
        if not found:
            print(f"NO RESULT | {name}", flush=True)
            results.append(False)
            continue
        out = os.path.join(outdir, found[0])
        p = subprocess.run([CLI, "probe", out], capture_output=True, text=True, encoding="utf-8", errors="replace").stdout
        m = re.search(r"video \S+ (\d+x\d+), frames (\d+), ([\d.]+) s", p)
        expected = int(m.group(2)) if m else -1
        t0 = time.time()
        r = subprocess.run([FF, "-hide_banner", "-nostdin", "-v", "error", "-progress", "pipe:1", "-threads", "4", "-i", out,
                            "-map", "0:v:0", "-map", "0:a?", "-fps_mode", "passthrough", "-f", "null", "-"],
                           capture_output=True, text=True, encoding="utf-8", errors="replace")
        frames = [int(x) for x in re.findall(r"^frame=\s*(\d+)", r.stdout, re.M)]
        decoded = frames[-1] if frames else 0
        errs = [l for l in r.stderr.splitlines() if l.strip() and not re.match(r"^\[(null|vost|aost|out#|vf#|af#)", l)]
        ok = r.returncode == 0 and decoded == expected and expected > 0 and not errs
        results.append(ok)
        secs = float(m.group(3)) if m else 0
        print(f"{'OK ' if ok else 'BAD'} | {name[:46]:46} | {m.group(1) if m else '?':9} | {secs / 60:7.1f} min | frames {decoded}/{expected} | messages {len(errs)} | code {r.returncode} | {time.time() - t0:.0f} s", flush=True)
        if errs:
            print("      ", errs[0][:150], flush=True)
finally:
    awake.terminate()
print(f"RESULT: passed {sum(results)} of {len(results)}", flush=True)
