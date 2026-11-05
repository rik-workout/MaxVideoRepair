#!/bin/sh
# Builds the reduced ffmpeg.exe that ships with Max Video Repair, from the official source tarball.
# Only what the program calls is enabled: reading common containers, decoding for the
# integrity check and thumbnails, and copying streams into MP4 or MKV. No GPL or non-free parts,
# so the result stays under LGPL 2.1 or later. dav1d (BSD 2-Clause) is linked in because FFmpeg's
# own AV1 decoder only works through a graphics card. Building it needs Python for Meson.
#
# Runs in Git Bash, locally and on GitHub Actions:
#   tools/build-ffmpeg.sh <work dir> <result dir>
# The work dir must not contain spaces: ffmpeg's build does not support them.
set -eu

FFMPEG_VERSION=8.1.3
FFMPEG_SHA256=7138d28c96d9d3e3af4ee3d8cad72741f8ffb40da90c1112235dea3ecd3178a3
DAV1D_VERSION=1.5.4
DAV1D_SHA256=686616b7c69eb88d44459391ab25cac13b6647a3b288835c5784e71c1514a5c5
MESON_VERSION=1.12.1
MESON_SHA256=ab0a6ca09f8ef70c564c8241fb5a23957886a0b53fb58412b5e07eaf07dba743

ROOT=$(cd "$(dirname "$0")/.." && pwd)
WORK=${1:?work dir}
RESULT=${2:?result dir}
case "$WORK" in *" "*) echo "work dir must not contain spaces: $WORK" >&2; exit 1 ;; esac

TOOLS=${MR_TOOLS:-$ROOT/.tools}
export PATH="$TOOLS/mingw/bin:$TOOLS/nasm:$TOOLS/ninja:$PATH"

mkdir -p "$WORK" "$RESULT"
WORK=$(cd "$WORK" && pwd)
RESULT=$(cd "$RESULT" && pwd)

# configure cannot use the Windows form of the temp path (C:\Users\...).
mkdir -p "$WORK/tmp"
export TMPDIR="$WORK/tmp" TEMP="$WORK/tmp" TMP="$WORK/tmp"

# fetch_source <url> <sha256> <file in result dir> <unpack dir>
fetch_source() {
    if [ ! -f "$RESULT/$3" ]; then
        curl -fsSL --retry 6 --retry-all-errors --retry-delay 10 --connect-timeout 30 -o "$RESULT/$3" "$1"
    fi
    echo "$2  $RESULT/$3" | sha256sum -c -
    rm -rf "$4"
    mkdir -p "$4"
    # The tar built into Windows reads .xz by itself; Git Bash may not have xz.
    "$(cygpath -u "$SYSTEMROOT")/System32/tar.exe" -xf "$(cygpath -w "$RESULT/$3")" -C "$(cygpath -w "$4")" --strip-components=1
}

fetch_source "https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VERSION.tar.xz" "$FFMPEG_SHA256" "ffmpeg-$FFMPEG_VERSION.tar.xz" "$WORK/src"
fetch_source "https://downloads.videolan.org/pub/videolan/dav1d/$DAV1D_VERSION/dav1d-$DAV1D_VERSION.tar.xz" "$DAV1D_SHA256" "dav1d-$DAV1D_VERSION.tar.xz" "$WORK/dav1d-src"
fetch_source "https://github.com/mesonbuild/meson/releases/download/$MESON_VERSION/meson-$MESON_VERSION.tar.gz" "$MESON_SHA256" "meson-$MESON_VERSION.tar.gz" "$WORK/meson"

# Python here is a Windows program, so paths go to it in Windows form.
WORK_WIN=$(cygpath -m "$WORK")
rm -rf "$WORK/dav1d-build" "$WORK/prefix"
CC=x86_64-w64-mingw32-clang AR=llvm-ar STRIP=llvm-strip "${PYTHON:-python}" -I "$WORK_WIN/meson/meson.py" setup \
    "$WORK_WIN/dav1d-build" "$WORK_WIN/dav1d-src" \
    --prefix="$WORK_WIN/prefix" --libdir=lib --buildtype=release --default-library=static \
    -Denable_tools=false -Denable_tests=false -Denable_examples=false
ninja -C "$WORK/dav1d-build" install

# Git Bash has no pkg-config, and FFmpeg only finds dav1d through it. dav1d is the one library it asks about.
mkdir -p "$WORK/bin"
cat > "$WORK/bin/pkg-config" <<EOF
#!/bin/sh
for arg in "\$@"; do
    case "\$arg" in
        --version) echo 0.29; exit 0 ;;
        --cflags) echo "-I$WORK_WIN/prefix/include"; exit 0 ;;
        --libs) echo "-L$WORK_WIN/prefix/lib -ldav1d"; exit 0 ;;
    esac
done
case "\$*" in
    *dav1d*) exit 0 ;;
    *) exit 1 ;;
esac
EOF
chmod +x "$WORK/bin/pkg-config"

cd "$WORK/src"

# The object list of libavcodec is longer than the command line limit of the Windows build of make:
# "echo list > file" gets cut, and the archive ends up incomplete or missing. make writes the file itself instead.
sed -i 's/\$(Q)echo \$^ > \$@\.objs/$(file >$@.objs,$^)/' ffbuild/library.mak
grep -q 'file >\$@.objs' ffbuild/library.mak

./configure \
    --prefix="$WORK/prefix" \
    --arch=x86_64 --target-os=mingw32 --enable-cross-compile \
    --cc=x86_64-w64-mingw32-clang --cxx=x86_64-w64-mingw32-clang++ \
    --ar=llvm-ar --ranlib=llvm-ranlib --nm=llvm-nm --strip=llvm-strip \
    --windres=x86_64-w64-mingw32-windres --x86asmexe=nasm \
    --pkg-config="$WORK/bin/pkg-config" \
    --extra-ldflags=-static \
    --enable-static --disable-shared \
    --disable-autodetect --disable-everything \
    --disable-doc --disable-debug --disable-ffplay --disable-ffprobe \
    --disable-network --disable-avdevice --disable-hwaccels \
    --enable-protocol=file,pipe \
    --enable-demuxer=mov,matroska,mpegts,flv,avi \
    --enable-muxer=mov,mp4,matroska,null,rawvideo \
    --enable-parsers --enable-bsfs \
    --enable-encoder=wrapped_avframe,pcm_s16le,rawvideo \
    --enable-filter=scale,pad,aresample \
    --enable-libdav1d \
    --enable-decoder=libdav1d,h264,hevc,mpeg1video,mpeg2video,mpeg4,h263,msmpeg4v1,msmpeg4v2,msmpeg4v3,flv,mjpeg,vp8,vp9,prores,dnxhd,wmv1,wmv2,wmv3,vc1 \
    --enable-decoder=aac,aac_latm,ac3,eac3,mp1,mp2,mp3,mp1float,mp2float,mp3float,opus,vorbis,flac,alac,dca,truehd,wmav1,wmav2 \
    --enable-decoder='pcm_*'

"${MAKE:-mingw32-make}" -j"${NUMBER_OF_PROCESSORS:-4}" ffmpeg.exe
llvm-strip ffmpeg.exe

cp ffmpeg.exe "$RESULT/ffmpeg.exe"
cp COPYING.LGPLv2.1 "$RESULT/ffmpeg-LICENSE.txt"
cp "$WORK/dav1d-src/COPYING" "$RESULT/dav1d-LICENSE.txt"
"$RESULT/ffmpeg.exe" -hide_banner -version | head -n 1
"$RESULT/ffmpeg.exe" -hide_banner -L | head -n 3
ls -l "$RESULT/ffmpeg.exe"
