#!/usr/bin/env bash
# Builds the AV1 and VP9 encoders for the headset into encoders/. Needs git, CMake, Ninja, make, perl and the Android NDK (qpm ndk resolve, or ANDROID_NDK_HOME).
set -euo pipefail
cd "$(dirname "$0")/.."
aom=v3.15.3 vpx=v1.17.0

out=$PWD/encoders
if [ "$(cat "$out/versions" 2> /dev/null)" = "$aom $vpx" ]; then echo "The encoders are there already"; exit; fi
if [ -f ndkpath.txt ]; then ANDROID_NDK_HOME=$(cat ndkpath.txt); fi
: "${ANDROID_NDK_HOME:?Set it to the folder of the Android NDK, or run: qpm ndk resolve -d}"
tools=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin)

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
git clone -q --depth 1 -b $aom https://aomedia.googlesource.com/aom "$work/aom" 2> /dev/null
git clone -q --depth 1 -b $vpx https://chromium.googlesource.com/webm/libvpx "$work/vpx" 2> /dev/null

cmake -G Ninja -S "$work/aom" -B "$work/aom-build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$out" \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DBUILD_SHARED_LIBS=0 -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DENABLE_DOCS=0 -DENABLE_TESTS=0 -DENABLE_TOOLS=0 -DENABLE_EXAMPLES=0 \
    -DCONFIG_AV1_DECODER=0 -DCONFIG_AV1_HIGHBITDEPTH=0 > /dev/null
ninja -C "$work/aom-build" install > /dev/null

mkdir "$work/vpx-build"
(
    cd "$work/vpx-build"
    export CC="$tools/aarch64-linux-android29-clang" CXX="$tools/aarch64-linux-android29-clang++" LD="$tools/aarch64-linux-android29-clang++"
    export AS=$CC AR="$tools/llvm-ar" NM="$tools/llvm-nm" STRIP="$tools/llvm-strip"
    ../vpx/configure --target=arm64-android-gcc --prefix="$out" --enable-pic --enable-runtime-cpu-detect --disable-vp8 --disable-vp9-decoder \
        --disable-examples --disable-tools --disable-docs --disable-unit-tests --disable-webm-io --disable-libyuv > /dev/null
    make -j"$(nproc)" install > /dev/null
)
cp "$work/aom/LICENSE" "$out/libaom-LICENSE.txt"
cp "$work/aom/PATENTS" "$out/libaom-PATENTS.txt"
cp "$work/vpx/LICENSE" "$out/libvpx-LICENSE.txt"
echo "$aom $vpx" > "$out/versions"
echo "Built $out"
