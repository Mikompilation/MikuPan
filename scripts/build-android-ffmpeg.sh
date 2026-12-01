#!/usr/bin/env bash
set -euo pipefail

ABI="${1:-arm64-v8a}"
ROOT="${GITHUB_WORKSPACE:-$(pwd)}"
NDK="${ANDROID_NDK_HOME:-}"
if [[ -z "$NDK" && -n "${ANDROID_HOME:-}" && -n "${NDK_VERSION:-}" ]]; then
  NDK="$ANDROID_HOME/ndk/$NDK_VERSION"
fi
OUT="$ROOT/artifacts/android-ffmpeg/$ABI"
WORK="$ROOT/.build/ffmpeg-src"

if [[ -z "$NDK" || ! -d "$NDK" ]]; then
  echo "Set ANDROID_NDK_HOME or ANDROID_HOME and NDK_VERSION to an installed Android NDK" >&2
  exit 1
fi

case "$ABI" in
  arm64-v8a)
    CPU=aarch64
    CLANG_TRIPLE=aarch64-linux-android21
    EXTRA_CFLAGS="-march=armv8-a"
    ;;
  *)
    echo "Unsupported ABI: $ABI (currently only arm64-v8a is configured)" >&2
    exit 1
    ;;
esac

HOST="$NDK/toolchains/llvm/prebuilt/linux-x86_64"
if [[ ! -d "$HOST" ]]; then
  HOST=$(find "$NDK/toolchains/llvm/prebuilt" -mindepth 1 -maxdepth 1 -type d | head -n1)
fi

rm -rf "$WORK" "$OUT"
mkdir -p "$WORK" "$OUT"
git clone --depth 1 --branch n8.1 https://github.com/FFmpeg/FFmpeg.git "$WORK"
cd "$WORK"

./configure \
  --prefix="$OUT" \
  --enable-cross-compile \
  --cross-prefix="$HOST/bin/llvm-" \
  --target-os=android \
  --arch="$CPU" \
  --cpu=armv8-a \
  --cc="$HOST/bin/$CLANG_TRIPLE-clang" \
  --cxx="$HOST/bin/$CLANG_TRIPLE-clang++" \
  --ar="$HOST/bin/llvm-ar" \
  --ranlib="$HOST/bin/llvm-ranlib" \
  --strip="$HOST/bin/llvm-strip" \
  --nm="$HOST/bin/llvm-nm" \
  --sysroot="$HOST/sysroot" \
  --enable-shared \
  --disable-static \
  --disable-programs \
  --disable-doc \
  --disable-htmlpages \
  --disable-manpages \
  --disable-podpages \
  --disable-txtpages \
  --disable-debug \
  --disable-autodetect \
  --disable-everything \
  --disable-avdevice \
  --disable-avfilter \
  --disable-postproc \
  --disable-network \
  --enable-avcodec \
  --enable-avformat \
  --enable-avutil \
  --enable-swscale \
  --enable-swresample \
  --enable-decoder=mpeg1video,mpeg2video \
  --enable-parser=mpegvideo \
  --enable-demuxer=mpegps,mpegvideo \
  --enable-protocol=file \
  --extra-cflags="-O2 -fPIC $EXTRA_CFLAGS" \
  --extra-ldflags="-Wl,-z,max-page-size=16384"

make -j"${FFMPEG_JOBS:-$(nproc)}"
make install

for library in avcodec avformat avutil swscale swresample; do
  test -s "$OUT/lib/lib${library}.so" || {
    echo "Expected FFmpeg shared library missing: $OUT/lib/lib${library}.so" >&2
    exit 1
  }
done
test -f "$OUT/include/libavcodec/avcodec.h"
echo "FFmpeg Android $ABI built at $OUT"
