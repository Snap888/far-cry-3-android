#!/bin/sh
# Build the 100% clean-room Far Cry 3 Lazy JIT Android APK (ZERO copyrighted game files required).
# Produces:
#   out/FarCry3-Android-<version>-lazy.apk
#   out/SHA256SUMS.txt
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd); cd "$ROOT"
PY=${PY:-python3}
SDK=${ANDROID_SDK:-/sdk}
NDK=${ANDROID_NDK:-$SDK/ndk/27.3.13750724}
CMAKE=${CMAKE:-$SDK/cmake/3.31.6/bin/cmake}
NINJA=${NINJA:-$SDK/cmake/3.31.6/bin/ninja}
JOBS=${JOBS:-$(nproc)}
step() { echo; echo "=== $(date +%H:%M:%S) $*"; }

mkdir -p work out
step "1/5 clean-tree audit & third-party sources (DXVK + pcrecomp runtime headers)"
$PY tools/audit_clean_tree.py
sh tools/fetch_deps.sh

step "2/6 DXVK Native 1.9.2b (existing fallback)"
$PY gfx/dxvk9/prepare.py third_party/dxvk-native work/dxvk9-source
$PY gfx/dxvk9/shaders.py work/dxvk9-source

step "3/6 official DXVK 2.6.2 Android WSI adaptation"
$PY tools/prepare_dxvk262.py third_party/dxvk-2.6.2 work/dxvk262-source
DXVK262_CROSS="$ROOT/work/dxvk262-android-aarch64.ini"
cat > "$DXVK262_CROSS" <<EOF
[binaries]
c = '$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android29-clang'
cpp = '$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android29-clang++'
ar = '$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-ar'
strip = '$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip'
pkgconfig = '/usr/bin/pkg-config'

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'

[built-in options]
c_args = ['-DVK_USE_PLATFORM_ANDROID_KHR']
cpp_args = ['-DVK_USE_PLATFORM_ANDROID_KHR']
EOF
DXVK262_BUILD="$ROOT/work/build-dxvk262-android"
rm -rf "$DXVK262_BUILD"
meson setup "$DXVK262_BUILD" "$ROOT/work/dxvk262-source" \
  --cross-file "$DXVK262_CROSS" --buildtype release \
  -Denable_dxgi=false -Denable_d3d8=false -Denable_d3d9=true \
  -Denable_d3d10=false -Denable_d3d11=false \
  -Dnative_sdl2=disabled -Dnative_sdl3=disabled -Dnative_glfw=disabled
meson compile -C "$DXVK262_BUILD" -j "$JOBS" dxvk262_d3d9
DXVK262_SO=$(find "$DXVK262_BUILD" -type f -name 'libdxvk262_d3d9.so' -print -quit)
test -n "$DXVK262_SO"
mkdir -p "$ROOT/android/app/src/main/jniLibs/arm64-v8a"
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-unneeded \
  -o "$ROOT/android/app/src/main/jniLibs/arm64-v8a/libdxvk262.so" "$DXVK262_SO"
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -h "$ROOT/android/app/src/main/jniLibs/arm64-v8a/libdxvk262.so" | grep -q 'AArch64'
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-nm" -D --defined-only "$ROOT/android/app/src/main/jniLibs/arm64-v8a/libdxvk262.so" | grep -q 'Direct3DCreate9'
for symbol in dxvkAndroidSetInstanceProcAddr dxvkAndroidGetInstanceProcAddr dxvkAndroidSetWindow dxvkAndroidGetWindowHandle dxvkAndroidSetRenderSize; do
  "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-nm" -D --defined-only \
    "$ROOT/android/app/src/main/jniLibs/arm64-v8a/libdxvk262.so" | grep -q "$symbol" || {
      echo "DXVK 2.6.2 shared Android WSI ABI is missing: $symbol" >&2
      exit 1
    }
done

step "4/6 Rust clean-room x86-32 -> ARM64 Cranelift Lazy JIT (libacjit.a)"
export CARGO_HOME="${CARGO_HOME:-$ROOT/work/cargo}"
export CARGO_TARGET_DIR="$ROOT/work/jit-target"
export CC_aarch64_linux_android="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android29-clang"
export AR_aarch64_linux_android="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-ar"
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$CC_aarch64_linux_android"
(cd "$ROOT/jit" && cargo build --release --target aarch64-linux-android --lib)
JIT_LIB="$CARGO_TARGET_DIR/aarch64-linux-android/release/libacjit.a"

step "5/6 compiling clean-room libfc3recomp.so (AC_LAZY_JIT=ON, zero generated C)"
BD="$ROOT/work/build-android-lazy"
$CMAKE -S "$ROOT/android/native" -B "$BD" -G Ninja \
  -DCMAKE_MAKE_PROGRAM="$NINJA" \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-29 \
  -DANDROID_STL=c++_static \
  -DCMAKE_BUILD_TYPE=Release \
  -DAC_LAZY_JIT=ON \
  -DAC_JIT_LIB="$JIT_LIB" \
  -DAC_AOT_BUNDLE="" \
  -DDXVK_SOURCE="$ROOT/work/dxvk9-source"
$NINJA -C "$BD" -j "$JOBS" fc3recomp
mkdir -p "$ROOT/android/app/src/main/jniLibs/arm64-v8a"
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-unneeded \
  -o "$ROOT/android/app/src/main/jniLibs/arm64-v8a/libfc3recomp.so" \
  "$BD/libfc3recomp.so"
if [ -d "$BD/adrenotools" ]; then
  $NINJA -C "$BD" -j "$JOBS" main_hook file_redirect_hook gsl_alloc_hook hook_impl
  for h in libmain_hook.so libfile_redirect_hook.so libgsl_alloc_hook.so libhook_impl.so; do
    SRC=$(find "$BD/adrenotools" -name "$h" | head -n1)
    [ -n "$SRC" ] && "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-unneeded \
      -o "$ROOT/android/app/src/main/jniLibs/arm64-v8a/$h" "$SRC"
  done
fi
if [ -f "$ROOT/third_party/turnip/libvulkan_turnip.so" ]; then
  cp "$ROOT/third_party/turnip/libvulkan_turnip.so" \
    "$ROOT/android/app/src/main/jniLibs/arm64-v8a/libvulkan_turnip.so"
fi
ls -lh "$ROOT/android/app/src/main/jniLibs/arm64-v8a/"

step "6/6 APK + SHA-256"
echo "sdk.dir=$SDK" > android/local.properties
export GRADLE_USER_HOME="$ROOT/work/gradle" ANDROID_USER_HOME="$ROOT/work/android-user"
rm -rf android/app/build/outputs/apk android/app/build/intermediates/apk android/app/build/intermediates/incremental/packageDebug
# Retry transient repository throttling/outages without hiding the original Gradle error.
GRADLE_ATTEMPT=1
while :; do
  if (cd android && sh ./gradlew --no-daemon --refresh-dependencies -q assembleDebug); then
    break
  fi
  if [ "$GRADLE_ATTEMPT" -ge 3 ]; then
    echo "Gradle APK build failed after $GRADLE_ATTEMPT attempts" >&2
    exit 1
  fi
  WAIT=$((GRADLE_ATTEMPT * 20))
  echo "Gradle dependency/build attempt $GRADLE_ATTEMPT failed; retrying in ${WAIT}s..." >&2
  sleep "$WAIT"
  GRADLE_ATTEMPT=$((GRADLE_ATTEMPT + 1))
done
VER=$(sed -n 's/.*versionName = "\(.*\)".*/\1/p' android/app/build.gradle.kts)
APK="out/FarCry3-Android-$VER-lazy.apk"
cp android/app/build/outputs/apk/debug/app-debug.apk "$APK"
KS="$ROOT/work/android-user/debug.keystore"
[ -f "$KS" ] || KS="$ROOT/work/android-user/.android/debug.keystore"
if [ -f "$KS" ]; then
  "$SDK/build-tools/35.0.0/apksigner" sign \
    --ks "$KS" \
    --ks-pass pass:android \
    --ks-key-alias androiddebugkey \
    --key-pass pass:android \
    --min-sdk-version 24 \
    --v1-signing-enabled false \
    --v2-signing-enabled true \
    --v3-signing-enabled true \
    --v4-signing-enabled false \
    "$APK"
fi
"$SDK/build-tools/35.0.0/zipalign" -c -P 16 4 "$APK"
unzip -Z1 "$APK" | grep -Fxq 'lib/arm64-v8a/libdxvk262.so' || {
  echo "APK is missing the isolated DXVK 2.6.2 ARM64 backend" >&2
  exit 1
}
unzip -Z1 "$APK" | grep -Fxq 'lib/arm64-v8a/libfc3recomp.so' || {
  echo "APK is missing the FC3 runtime ARM64 library" >&2
  exit 1
}
(cd out && sha256sum "$(basename "$APK")" > SHA256SUMS.txt)
ls -lh "$APK" out/SHA256SUMS.txt
cat out/SHA256SUMS.txt
