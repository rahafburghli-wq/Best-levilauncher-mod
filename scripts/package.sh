#!/usr/bin/env bash
set -euo pipefail

ABI="${1:-arm64-v8a}"
if [[ "$ABI" != "arm64-v8a" ]]; then
  echo "This UltraFramGen build currently supports arm64-v8a only." >&2
  exit 2
fi

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SDK_ROOT="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
if [[ -z "$SDK_ROOT" ]]; then
  echo "ANDROID_HOME or ANDROID_SDK_ROOT is required." >&2
  exit 2
fi

NDK_HOME="${ANDROID_NDK_HOME:-$SDK_ROOT/ndk/28.2.13676358}"
TOOLCHAIN="$NDK_HOME/build/cmake/android.toolchain.cmake"
if [[ ! -f "$TOOLCHAIN" ]]; then
  echo "Android NDK not found at $NDK_HOME" >&2
  exit 2
fi
export ANDROID_NDK_HOME="$NDK_HOME"

CONFIG_BUILD="$ROOT/build-config"
ANDROID_BUILD="$ROOT/build-$ABI"

cmake -S "$ROOT" -B "$CONFIG_BUILD" -G Ninja
cmake --build "$CONFIG_BUILD" --target ultraframgen_generate_config --parallel 2

cmake -S "$ROOT" -B "$ANDROID_BUILD" -G Ninja \
  "-DCMAKE_TOOLCHAIN_FILE=$TOOLCHAIN" \
  "-DANDROID_ABI=$ABI" \
  "-DANDROID_PLATFORM=android-29" \
  "-DANDROID_STL=c++_shared" \
  "-DLEVI_PACKAGE_CONFIG_DIR=$CONFIG_BUILD/generated-config"

cmake --build "$ANDROID_BUILD" --target ultraframgen_package --parallel 2
