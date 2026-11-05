#!/usr/bin/env bash
# Repairs all files of a folder with the console version and fully decodes the results, counting errors.
# Files already checked are skipped, so after a computer failure the run can simply be started again.
# Usage: tests/repair_folder.sh <folder with broken files> <folder with samples> <file listing the checked ones>
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CLI="${MR_CLI:-$ROOT/build/release/maxvideorepair-cli.exe}"
FF="$ROOT/.tools/ffmpeg/ffmpeg.exe"
BROKEN="$1"
SOURCES="$2"
DONE_LIST="$3"
touch "$DONE_LIST"
find "$BROKEN" -maxdepth 1 -type f -printf '%s\t%f\n' | sort -n | cut -f2 | while IFS= read -r f; do
    if grep -qxF "$f" "$DONE_LIST"; then
        continue
    fi
    echo "=== $f"
    stem="${f%.*}"
    out="$(ls -t "$BROKEN/Repaired/$stem"_repaired* 2>/dev/null | head -1)"
    if [ -z "$out" ]; then
        "$CLI" repair "$BROKEN/$f" "$SOURCES" 2>&1 | grep -E 'Result|Sample:|Size:|Time:|Does not fit|end:|start:' | sed -E 's/^  [^:]*\.(mp4|mov|MOV): /  sample: /'
        out="$(ls -t "$BROKEN/Repaired/$stem"_repaired* 2>/dev/null | head -1)"
    else
        echo "the result already exists, only checking it"
    fi
    if [ -n "$out" ]; then
        # Four threads are enough, and the computer is not fully loaded: some machines fail under load.
        errs="$("$FF" -hide_banner -nostdin -v error -threads 4 -i "$out" -map 0:v:0 -map 0:a? -fps_mode passthrough -f null - 2>&1 | grep -cE '^\[(h264|hevc|aac|mov)')"
        echo "FULL CHECK: lines with decoder errors: $errs"
        [ "$errs" = "0" ] && printf '%s\n' "$f" >> "$DONE_LIST"
    else
        echo "NO RESULT"
    fi
done
echo "ALL DONE"
