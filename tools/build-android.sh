#!/usr/bin/env bash
set -euo pipefail
APP_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
if [[ -f "$APP_ROOT/tools/env-android.sh" && -z "${QT_ANDROID_ROOT:-}" ]]; then
    source "$APP_ROOT/tools/env-android.sh"
fi
: "${QT_ANDROID_ROOT:?Set QT_ANDROID_ROOT to Qt 6.8.3 android_arm64_v8a directory}"
: "${ANDROID_SDK_ROOT:?Set ANDROID_SDK_ROOT}"
: "${ANDROID_NDK_ROOT:?Set ANDROID_NDK_ROOT to NDK 27.3.13750724}"
: "${QT_HOST_PATH:?Set QT_HOST_PATH to matching desktop Qt installation}"
command -v cmake >/dev/null || { echo 'CMake >= 3.22 is required' >&2; exit 1; }
command -v ninja >/dev/null || { echo 'Ninja is required' >&2; exit 1; }
"$QT_ANDROID_ROOT/bin/qt-cmake" -S "$APP_ROOT/KoggerApp-master" -B "$APP_ROOT/build/android" -G Ninja \
    -DCMAKE_BUILD_TYPE=Debug -DANDROID_SDK_ROOT="$ANDROID_SDK_ROOT" \
    -DANDROID_NDK_ROOT="$ANDROID_NDK_ROOT" -DQT_HOST_PATH="$QT_HOST_PATH"
cmake --build "$APP_ROOT/build/android" --target apk --parallel
