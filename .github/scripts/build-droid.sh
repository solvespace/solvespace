#!/bin/sh -xe

ROOT=$(pwd)
BUILD_TOOL=$(dirname "$(find "$ROOT" -maxdepth 3 -type f -name aapt -print -quit)")
[ -n "$BUILD_TOOL" ] || { echo "aapt not found" >&2; exit 1; }

# Use absolute paths: CMake runs aapt/d8/zipalign/apksigner from the build directory.
cmake -Bbuild -S. \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/android-ndk-r27d/build/cmake/android.toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-21 \
    -DANDROID_JAR="$ROOT/android.jar" -DBUILD_TOOL="$BUILD_TOOL" \
    -DENABLE_OPENMP=ON -DENABLE_LTO=ON
cmake --build build -j$(nproc) --target gen_apk

cp build/bin/app.apk build/bin/solvespace_android_arm64-v8a.apk
