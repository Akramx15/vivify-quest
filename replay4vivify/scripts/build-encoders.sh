#!/usr/bin/env bash
# Builds the AV1 (SVT-AV1) and VP9 (libvpx) encoders for the headset into encoders/. Needs git, CMake, Ninja, make, perl and the Android NDK (qpm ndk resolve, or ANDROID_NDK_HOME).
set -euo pipefail
cd "$(dirname "$0")/.."
svt=v4.3.0 vpx=v1.17.0

out=$PWD/encoders
if [ "$(cat "$out/versions" 2> /dev/null)" = "$svt $vpx" ]; then echo "The encoders are there already"; exit; fi
if [ -f ndkpath.txt ]; then ANDROID_NDK_HOME=$(cat ndkpath.txt); fi
: "${ANDROID_NDK_HOME:?Set it to the folder of the Android NDK, or run: qpm ndk resolve -d}"
tools=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin)

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# quiet, unless a step fails: then its output is shown
quiet() { "$@" > "$work/step.log" 2>&1 || { tail -n 60 "$work/step.log"; return 1; }; }
git clone -q --depth 1 -b $svt https://gitlab.com/AOMediaCodec/SVT-AV1.git "$work/svt" 2> /dev/null
git clone -q --depth 1 -b $vpx https://chromium.googlesource.com/webm/libvpx "$work/vpx" 2> /dev/null

# MOBILE_BUILD leaves out what phones don't use (10 bit, the slow presets). No LTO, as the mod is linked with another compiler setup.
# SVT-AV1 finds the NDK's llvm-ar and llvm-ranlib but runs them by bare name, so the NDK's tools go first on the PATH
PATH="$tools:$PATH" quiet cmake -G Ninja -S "$work/svt" -B "$work/svt-build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$out" \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DBUILD_SHARED_LIBS=0 -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_APPS=0 -DBUILD_TESTING=0 -DMOBILE_BUILD=1 -DSVT_AV1_LTO=0
PATH="$tools:$PATH" quiet ninja -C "$work/svt-build" install

mkdir "$work/vpx-build"
(
    cd "$work/vpx-build"
    export CC="$tools/aarch64-linux-android29-clang" CXX="$tools/aarch64-linux-android29-clang++" LD="$tools/aarch64-linux-android29-clang++"
    export AS=$CC AR="$tools/llvm-ar" NM="$tools/llvm-nm" STRIP="$tools/llvm-strip"
    ../vpx/configure --target=arm64-android-gcc --prefix="$out" --enable-pic --enable-runtime-cpu-detect --disable-vp8 --disable-vp9-decoder \
        --disable-examples --disable-tools --disable-docs --disable-unit-tests --disable-webm-io --disable-libyuv > /dev/null
    make -j"$(nproc)" install > /dev/null
)
cp "$work/svt/LICENSE.md" "$out/svt-av1-LICENSE.md"
cp "$work/svt/PATENTS.md" "$out/svt-av1-PATENTS.md"
cp "$work/vpx/LICENSE" "$out/libvpx-LICENSE.txt"
echo "$svt $vpx" > "$out/versions"
echo "Built $out"
