# Contributing to Max Video Repair

Thanks for helping! Reports about devices that do not work are as valuable as code.

## Reporting a problem

Use the **Report a problem** button in the program, or [open an issue](https://github.com/rik-workout/MaxVideoRepair/issues/new/choose).
Please say which device or program recorded the video. Do not attach private videos: issues are public.

## Building

You need Windows 10 or 11 and nothing installed except Git. The compiler and tools go into the `.tools` folder.

```
powershell -ExecutionPolicy Bypass -File tools\fetch-tools.ps1
build.cmd              :: Release, the program goes to bin
build.cmd debug        :: Debug, stays in build\debug
build.cmd test         :: Release with test hooks, stays in build\test
```

The program works without ffmpeg, but it then cannot check its results by decoding them. To add it, build the reduced
version (Git Bash, needs Python) or put any `ffmpeg.exe` into `.tools\ffmpeg`:

```
sh tools/build-ffmpeg.sh /tmp/mr-ffmpeg /tmp/mr-ffmpeg-out
mkdir -p .tools/ffmpeg && cp /tmp/mr-ffmpeg-out/ffmpeg.exe .tools/ffmpeg/
```

## Where things are

| Folder | What is there |
|---|---|
| `src/core` | Reading files, finding frames, choosing a sample, writing the result, updates |
| `src/app` | The window (Dear ImGui and Direct3D 11) |
| `src/cli` | The console version |
| `src/i18n` | Translations |
| `tests` | Checks against the truth, fuzzing, update and translation checks |
| `tools` | Fetching the tools, building ffmpeg, packaging a release |

## Tests

| Command | Needs | What it checks |
|---|---|---|
| `python tests/check_translations.py` | nothing | Every language has every string with the same placeholders |
| `python tests/update_test.py [--gui]` | `build.cmd test` | The update path, with all its refusals and the rollback |
| `python tests/codec_matrix.py [--hole]` | full ffmpeg with encoders in `.tools\ffmpeg` | 49 codec and audio combinations, compared with the original frame by frame |
| `python tests/container_matrix.py` | the same | MKV, TS, M2TS, MTS, FLV and AVI, whole, cut and damaged |
| `python tests/fuzz_robustness.py --samples <folder>` | `sh tests/build_sanitized.sh` | No crashes, hangs or memory errors on damaged files |
| `powershell -File tests\ui_shots.ps1 -OutDir <folder>` | `build.cmd test` | Pictures of every dialog in every language |
| `powershell -File tests\id_conflicts.ps1` | `build.cmd test` | No two interface items share an ID, in any dialog or language |
| `powershell -File tests\dll_planting_test.ps1` | `build.cmd test` | Files named like system libraries next to the program are ignored |

Changes to the repair code should pass `codec_matrix.py` (with and without `--hole`) and `container_matrix.py`. Tell
in the pull request if you could not run them because of missing encoders.

## Translating

Each language is one file in `src/i18n`, in UTF-8. English (`en.inc`) is the full list of strings, and a string missing
from a language shows in English.

1. To add a language, copy `en.inc` to `<code>.inc` and translate the text. Keep each `%` placeholder in the same order,
   and keep `\n`.
2. Add the file to `src/core/i18n.cpp` in the two lists there, and to the default list in `tests/ui_shots.ps1`.
3. Run `python tests/check_translations.py` and look at your language with `tests\ui_shots.ps1`.

## Style

- C++20, no exceptions across threads, and no new dependencies without a strong reason.
- Code, comments and commit messages are in English. Text for users goes through `tr()`, never directly into the code.
- A repair must never lose data silently: if something could not be recovered, the program has to say so.

## Licensing

By contributing, you agree that your contribution is licensed under the MIT License of this project. Only contribute
code you have the right to share.
