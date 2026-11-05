# Third-party software

Max Video Repair is released under the MIT License (see `LICENSE`), except for the parts listed below, which keep their own licenses.

## AAC code tables

`src/core/aac_tables.h` contains numeric AAC tables from the ISO/IEC 14496-3 standard, generated from FFmpeg's libavcodec.

- License: GNU Lesser General Public License, version 2.1 or later. The full text is in `ffmpeg-LICENSE.txt`.
- This file is compiled into `MaxVideoRepair.exe` and `maxvideorepair-cli.exe`. The complete source and build scripts are in this repository, so anyone can change the file and rebuild the programs.

## FFmpeg

The release archive includes `ffmpeg.exe`, an unmodified build of [FFmpeg](https://ffmpeg.org) 8.1.3, run as a separate program.

- License: GNU Lesser General Public License, version 2.1 or later. The full text is in `ffmpeg-LICENSE.txt`.
- Source code: the exact `ffmpeg-8.1.3.tar.xz` used for the build is attached to every GitHub release of Max Video Repair.
- Build recipe: `tools/build-ffmpeg.sh` in this repository lists every build option. No GPL or non-free components are enabled.

FFmpeg is a trademark of Fabrice Bellard, originator of the FFmpeg project.

## dav1d

`ffmpeg.exe` includes [dav1d](https://code.videolan.org/videolan/dav1d) 1.5.4, the AV1 decoder from VideoLAN, so that AV1 videos can be checked.

- License: BSD 2-Clause, full text in `dav1d-LICENSE.txt`.
- Copyright (c) 2018-2025, VideoLAN and dav1d authors

## Dear ImGui

The user interface is built with [Dear ImGui](https://github.com/ocornut/imgui) (`third_party/imgui`).

- License: MIT, full text in `third_party/imgui/LICENSE.txt`.
- Copyright (c) 2014-2026 Omar Cornut

## Compiler runtime

The programs are built with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) and statically include small parts of its runtime libraries:

- [LLVM libc++, libunwind and compiler-rt](https://llvm.org): Apache License 2.0 with LLVM Exceptions.
- [mingw-w64 runtime](https://www.mingw-w64.org): permissive licenses listed in its `COPYING` files.

## Patents and trademarks

Some video and audio formats, such as H.264 and H.265, may be covered by software patents in some countries. Max Video Repair does not encode video and does not include a license for those patents. If this matters for your use, for example in a commercial product, please check the rules that apply to you.

All product names mentioned in this project belong to their owners and are used only to describe compatibility. This project is not affiliated with or endorsed by any of them.
