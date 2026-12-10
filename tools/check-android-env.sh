#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/env-android.sh"
missing=0
for file in \
    "$JAVA_HOME/bin/java" \
    "$ANDROID_SDK_ROOT/cmdline-tools/12.0/bin/sdkmanager" \
    "$ANDROID_SDK_ROOT/platform-tools/adb" \
    "$ANDROID_SDK_ROOT/platforms/android-35/android.jar" \
    "$ANDROID_SDK_ROOT/build-tools/35.0.0/aapt2" \
    "$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake" \
    "$QT_HOST_PATH/bin/qt-cmake" \
    "$QT_ANDROID_ROOT/bin/qt-cmake" \
    "$OBP_TOOLCHAIN_ROOT/Qt/6.8.3/android_armv7/bin/qt-cmake"; do
    if [[ ! -f "$file" ]]; then
        echo "MISSING: $file"
        missing=1
    fi
done
if [[ "$missing" != 0 ]]; then exit 1; fi
cmake --version | head -1
ninja --version
java -version
"$QT_HOST_PATH/bin/qmake" -query QT_VERSION
"$QT_HOST_PATH/libexec/moc" -v
"$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/darwin-x86_64/bin/clang" --version | head -1
sdkmanager --version
