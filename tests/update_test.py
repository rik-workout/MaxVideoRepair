#!/usr/bin/env python
"""Checks the whole update path against a local server that stands in for GitHub.

Build first: build.cmd test. The hooks that redirect the update to this server exist only in that build.

Covers the check, a good install, and every refusal: wrong checksum, a different version inside the archive, an
archive without the program, a download from a foreign address, bad answers from the server, and a rollback when a
file of the program cannot be replaced. Each refusal must leave the installed files exactly as they were.
With --gui it also runs the window version through check, install and restart.

Usage: python tests/update_test.py [--gui]
"""
import hashlib
import http.server
import io
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build", "test")
TOOLS = os.environ.get("MR_TOOLS") or os.path.join(ROOT, ".tools")
CLANG = os.path.join(TOOLS, "mingw", "bin", "x86_64-w64-mingw32-clang++.exe")
WINDRES = os.path.join(TOOLS, "mingw", "bin", "x86_64-w64-mingw32-windres.exe")

STUB = r"""
#include <windows.h>
#include <stdio.h>
int wmain() {
    wchar_t path[1024];
    DWORD n = GetModuleFileNameW(nullptr, path, 1024);
    while (n > 0 && path[n - 1] != L'\\') --n;
    wcscpy(path + n, L"started.txt");
    if (FILE* f = _wfopen(path, L"w")) { fputs(VERSION_TEXT, f); fclose(f); }
    return 0;
}
"""


def build_stub(work, version):
    """A tiny program with a real version resource: what the update reads to compare versions."""
    d = os.path.join(work, "stub_" + version)
    os.makedirs(d)
    major, minor, patch = version.split(".")
    with open(os.path.join(d, "version.h"), "w") as f:
        f.write(
            f'#define MR_VERSION_MAJOR {major}\n#define MR_VERSION_MINOR {minor}\n#define MR_VERSION_PATCH {patch}\n'
            f'#define MR_VERSION_STRING "{version}"\n#define MR_AUTHOR "test"\n#define MR_COPYRIGHT "test"\n'
        )
    shutil.copy(os.path.join(ROOT, "src", "version.rc"), d)
    with open(os.path.join(d, "stub.cpp"), "w") as f:
        f.write(STUB)
    subprocess.run([WINDRES, "-I", d, "version.rc", "-o", "version.o"], cwd=d, check=True)
    subprocess.run([CLANG, "-std=c++20", "-municode", "-static", f'-DVERSION_TEXT="{version}"', "stub.cpp", "version.o", "-o", "stub.exe"], cwd=d, check=True)
    return os.path.join(d, "stub.exe")


def make_zip(files):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, data)
    return buf.getvalue()


class Release:
    """What the server answers. Each test sets the parts it needs."""

    def __init__(self):
        self.status = 200
        self.body = None
        self.files = {}
        self.delay = 0.0


class Handler(http.server.BaseHTTPRequestHandler):
    release = Release()

    def log_message(self, *args):
        pass

    def do_GET(self):
        r = Handler.release
        if self.path == "/api":
            body = r.body if isinstance(r.body, bytes) else json.dumps(r.body).encode()
            self.send_response(r.status)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        data = r.files.get(self.path)
        if data is None:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


def publish(base, version, archive, sums=None, asset_host=None):
    """Prepares a release with the given archive, the way GitHub would list it."""
    name = f"MaxVideoRepair-{version}-win64.zip"
    digest = sums if sums is not None else hashlib.sha256(archive).hexdigest()
    host = asset_host or base
    r = Release()
    r.files = {f"/files/v{version}/{name}": archive, f"/files/v{version}/SHA256SUMS.txt": f"{digest}  {name}\n".encode()}
    r.body = {
        "tag_name": f"v{version}",
        "html_url": f"{base}/page",
        "body": "What changed",
        "assets": [
            {"name": name, "browser_download_url": f"{host}/files/v{version}/{name}", "size": len(archive)},
            {"name": "SHA256SUMS.txt", "browser_download_url": f"{host}/files/v{version}/SHA256SUMS.txt", "size": 80},
        ],
    }
    return r


def snapshot(folder):
    out = {}
    for name in sorted(os.listdir(folder)):
        p = os.path.join(folder, name)
        if os.path.isfile(p):
            out[name] = hashlib.sha256(open(p, "rb").read()).hexdigest()
        else:
            out[name] = "<folder>"
    return out


class Run:
    def __init__(self, work, api):
        self.install = os.path.join(work, "install dir ÄЯ")  # the path has a space and non-Latin letters
        self.work = work
        self.api = api
        self.failures = 0

    def reset(self):
        shutil.rmtree(self.install, ignore_errors=True)
        os.makedirs(self.install)
        shutil.copy(os.path.join(BUILD, "maxvideorepair-cli.exe"), self.install)
        shutil.copy(build_old, os.path.join(self.install, "MaxVideoRepair.exe"))
        with open(os.path.join(self.install, "LICENSE"), "w") as f:
            f.write("old license")

    def cli(self, *args):
        env = dict(os.environ, MAXVIDEOREPAIR_TEST_UPDATE_API=self.api, MAXVIDEOREPAIR_LANG="en")
        return subprocess.run([os.path.join(self.install, "maxvideorepair-cli.exe"), *args], capture_output=True, text=True, encoding="utf-8", errors="replace", env=env, timeout=120)

    def check(self, name, ok, detail=""):
        print(f"{'OK     ' if ok else 'FAILED '} {name}" + (f"  [{detail}]" if detail and not ok else ""), flush=True)
        if not ok:
            self.failures += 1

    def refused(self, name, release, expected_text):
        self.reset()
        before = snapshot(self.install)
        Handler.release = release
        r = self.cli("update")
        after = snapshot(self.install)
        self.check(name, r.returncode == 1 and expected_text in r.stdout and before == after, f"code {r.returncode}, output {r.stdout.strip()!r}, changed {before != after}")


def gui_test(run, base, new_exe, archive):
    """The window version: check, install and restart, without a person pressing the buttons."""
    run.reset()
    exe = os.path.join(run.install, "MaxVideoRepair.exe")
    shutil.copy(os.path.join(BUILD, "MaxVideoRepair.exe"), exe)
    settings = os.path.join(run.work, "settings")
    shutil.rmtree(settings, ignore_errors=True)
    os.makedirs(settings)
    env = dict(os.environ, MAXVIDEOREPAIR_TEST_UPDATE_API=run.api, MAXVIDEOREPAIR_SETTINGS_DIR=settings)
    Handler.release = publish(base, "9.9.9", archive)
    p = subprocess.Popen([exe, "--test-update"], env=env)
    started = os.path.join(run.install, "started.txt")
    deadline = time.time() + 60
    while time.time() < deadline and not os.path.exists(started):
        time.sleep(0.2)
    run.check("window: the new version started after the update", os.path.exists(started))
    try:
        p.wait(timeout=30)
        run.check("window: the old version closed by itself", True)
    except subprocess.TimeoutExpired:
        p.kill()
        run.check("window: the old version closed by itself", False)
    run.check("window: the old program was set aside", os.path.exists(exe + ".mr-old"))

    # The next normal start removes what is left over.
    shutil.copy(os.path.join(BUILD, "MaxVideoRepair.exe"), exe)
    p = subprocess.Popen([exe], env=env)
    deadline = time.time() + 20
    while time.time() < deadline and os.path.exists(exe + ".mr-old"):
        time.sleep(0.2)
    run.check("window: leftovers were removed on the next start", not os.path.exists(exe + ".mr-old"))
    p.terminate()
    p.wait(timeout=10)


def main():
    global build_old
    if not os.path.exists(os.path.join(BUILD, "maxvideorepair-cli.exe")):
        print("Build it first: build.cmd test")
        return 2
    work = tempfile.mkdtemp(prefix="mr_update_test_")
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{server.server_address[1]}"
    try:
        build_old = build_stub(work, "1.0.0")
        new_exe = build_stub(work, "9.9.9")
        other_exe = build_stub(work, "9.9.8")
        new_bytes = open(new_exe, "rb").read()
        new_files = {"MaxVideoRepair.exe": new_bytes, "maxvideorepair-cli.exe": new_bytes, "LICENSE": b"new license", "added.txt": b"a new file"}
        good = make_zip(new_files)
        run = Run(work, base + "/api")

        # The check itself
        run.reset()
        before = snapshot(run.install)
        Handler.release = publish(base, "1.0.0", good)
        r = run.cli("update", "--check")
        run.check("same version: up to date", r.returncode == 0 and "latest version" in r.stdout.lower(), r.stdout)
        Handler.release = publish(base, "0.9.9", good)
        r = run.cli("update")
        run.check("older release: nothing is installed", r.returncode == 0 and snapshot(run.install) == before, r.stdout)
        Handler.release = publish(base, "1.10.0", good)
        r = run.cli("update", "--check")
        run.check("--check reports a new version and changes nothing", r.returncode == 0 and "latest: 1.10.0" in r.stdout and snapshot(run.install) == before, r.stdout)

        # Bad answers
        no_release = Release()
        no_release.status = 404
        no_release.body = {"message": "Not Found"}
        run.refused("no releases yet", no_release, "No releases")
        limit = Release()
        limit.status = 403
        limit.body = {"message": "rate limit"}
        run.refused("the server refuses", limit, "403")
        garbage = Release()
        garbage.body = b"<html>not json"
        run.refused("the answer is not JSON", garbage, "unexpected")
        truncated = Release()
        truncated.body = b'{"tag_name": "v9.9.9", "assets": ['
        run.refused("the answer is cut off", truncated, "unexpected")
        no_asset = publish(base, "9.9.9", good)
        no_asset.body["assets"] = no_asset.body["assets"][1:]
        run.refused("the release has no archive", no_asset, "no download")

        # Protection
        run.refused("wrong checksum", publish(base, "9.9.9", good, sums="0" * 64), "checksum")
        no_sum = publish(base, "9.9.9", good)
        no_sum.files[f"/files/v9.9.9/SHA256SUMS.txt"] = b"nothing useful\n"
        run.refused("the archive is not in the checksum list", no_sum, "checksum")
        run.refused("a different version inside the archive", publish(base, "9.9.9", make_zip(dict(new_files, **{"MaxVideoRepair.exe": open(other_exe, "rb").read()}))), "version")
        run.refused("the archive has no program", publish(base, "9.9.9", make_zip({"LICENSE": b"x"})), "unpack")
        run.refused("the archive is not an archive", publish(base, "9.9.9", b"this is not a zip file"), "unpack")
        run.refused("a download from a foreign address", publish(base, "9.9.9", good, asset_host="http://127.0.0.2:1"), "no download")
        missing = publish(base, "9.9.9", good)
        del missing.files[f"/files/v9.9.9/MaxVideoRepair-9.9.9-win64.zip"]
        run.refused("the archive is gone from the server", missing, "404")

        # Rollback: one file of the program cannot be replaced.
        run.reset()
        before = snapshot(run.install)
        Handler.release = publish(base, "9.9.9", good)
        held = open(os.path.join(run.install, "LICENSE"), "rb")
        r = run.cli("update")
        held.close()
        leftovers = [n for n in os.listdir(run.install) if n not in before]
        run.check("a busy file: everything is put back", r.returncode == 1 and snapshot(run.install) == before, f"code {r.returncode}, {r.stdout.strip()!r}, extra {leftovers}")

        # A good install
        run.reset()
        Handler.release = publish(base, "9.9.9", good)
        r = run.cli("update")
        files = snapshot(run.install)
        run.check("install: finished", r.returncode == 0, r.stdout)
        run.check("install: the program was replaced", files.get("MaxVideoRepair.exe") == hashlib.sha256(new_bytes).hexdigest())
        run.check("install: the running program was replaced too", files.get("maxvideorepair-cli.exe") == hashlib.sha256(new_bytes).hexdigest())
        run.check("install: other files were replaced", open(os.path.join(run.install, "LICENSE")).read() == "new license")
        run.check("install: new files were added", os.path.exists(os.path.join(run.install, "added.txt")))
        run.check("install: the temporary folder is gone", not [n for n in files if n.startswith(".mr-update-")], str(list(files)))

        # Damaged answers: the program may refuse them in any way, but it must not crash or hang.
        run.reset()
        before = snapshot(run.install)
        source = json.dumps(publish(base, "9.9.9", good).body).encode()
        rng = random.Random(1)
        crashes = 0
        for _ in range(150):
            data = bytearray(source)
            for _ in range(rng.randint(1, 8)):
                at = rng.randrange(len(data))
                kind = rng.randrange(4)
                if kind == 0:
                    data[at] = rng.randrange(256)
                elif kind == 1:
                    del data[at:at + rng.randint(1, 40)]
                elif kind == 2:
                    data[at:at] = rng.choice([b'"', b"\\", b"\\u", b"\\ud83d", b"[" * 200, b"{" * 200, b"1e999", b"-"])
                else:
                    data = data[:at]
                if not data:
                    data = bytearray(b"{")
            answer = Release()
            answer.body = bytes(data)
            Handler.release = answer
            if run.cli("update", "--check").returncode not in (0, 1):
                crashes += 1
        run.check("damaged answers: no crashes", crashes == 0, f"{crashes} crashes")
        run.check("damaged answers: nothing changed", snapshot(run.install) == before)

        if "--gui" in sys.argv:
            gui_test(run, base, new_exe, good)

        print("RESULT:", "OK" if run.failures == 0 else f"{run.failures} failed")
        return 1 if run.failures else 0
    finally:
        server.shutdown()
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
