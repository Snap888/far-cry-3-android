#!/bin/sh
# Build the Self-Build AOT Android APK for Far Cry 3 (with Lazy-JIT fallback for unharvested functions)
# from your own PC copy (folder or ZIP containing bin/farcry3.exe, FC3.dll, binkw32.dll, systemdetection.dll):
#   tools/build_all.sh <game folder | ZIP | farcry3.exe>
# Normally run through `./build.sh "/path/to/Far Cry 3"`.
# Everything derived from the game (work/, the AOT bundle, .so, APK) stays local (.gitignore).
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd); cd "$ROOT"
SRC=${1:?usage: tools/build_all.sh <game folder, ZIP, or farcry3.exe>}
SDK=${ANDROID_SDK:-/sdk}
NDK="$SDK/ndk/27.3.13750724"
CMAKE="$SDK/cmake/3.31.6/bin/cmake"
NINJA="$SDK/cmake/3.31.6/bin/ninja"
PY=${PY:-python3}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 8)}
step() { echo; echo "=== $(date +%H:%M:%S) $*"; }

step "1/6 locating Far Cry 3 PE32 binaries from $SRC"
mkdir -p work/aot-src work/aot out
BIN_DIR=$("$PY" - "$SRC" "$ROOT/work/aot-src" <<'PYEOF'
import os, shutil, sys, zipfile
src, dst = sys.argv[1], sys.argv[2]
want = {"farcry3.exe", "fc3.dll", "binkw32.dll", "systemdetection.dll"}
found = {}
if os.path.isfile(src) and src.lower().endswith(".exe"):
    parent = os.path.dirname(os.path.abspath(src))
    for f in os.listdir(parent):
        if f.lower() in want:
            found[f.lower()] = os.path.join(parent, f)
    for k, p in found.items():
        shutil.copyfile(p, os.path.join(dst, os.path.basename(p)))
elif os.path.isdir(src):
    for root, _, files in os.walk(src):
        if os.path.relpath(root, src).count(os.sep) > 3:
            continue
        for f in files:
            fl = f.lower()
            if fl in want and fl not in found:
                found[fl] = os.path.join(root, f)
    for k, p in found.items():
        shutil.copyfile(p, os.path.join(dst, os.path.basename(p)))
elif zipfile.is_zipfile(src):
    with zipfile.ZipFile(src) as z:
        for m in z.infolist():
            b = os.path.basename(m.filename.replace("\\", "/")).lower()
            if b in want and b not in found:
                found[b] = m.filename
                with z.open(m) as i, open(os.path.join(dst, os.path.basename(m.filename.replace("\\", "/"))), "wb") as o:
                    shutil.copyfileobj(i, o)
else:
    sys.exit(f"{src}: expected a game folder, ZIP archive, or farcry3.exe")
if "farcry3.exe" not in found:
    sys.exit(f"farcry3.exe not found in {src}")
print(dst)
PYEOF
)
ls -lh "$BIN_DIR"

step "2/6 third-party sources & DXVK (Direct3D 9 -> Vulkan)"
sh tools/fetch_deps.sh
if [ ! -f work/dxvk9-source/meson.build ] || [ ! -f work/dxvk9-source/d3d9_shaders.h ]; then
  $PY gfx/dxvk9/prepare.py third_party/dxvk-native work/dxvk9-source
  $PY gfx/dxvk9/shaders.py work/dxvk9-source
fi

step "3/6 building Cranelift ARM64 runtime library (libacjit.a) & host AOT compiler (fc2-aot)"
export CARGO_TARGET_DIR="$ROOT/work/jit-target"
export CC_aarch64_linux_android="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android29-clang"
export AR_aarch64_linux_android="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-ar"
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$CC_aarch64_linux_android"
(cd "$ROOT/jit" && cargo build --release --target aarch64-linux-android --lib)
(cd "$ROOT/jit" && cargo build --release --bin fc2-aot)
JIT_LIB="$CARGO_TARGET_DIR/aarch64-linux-android/release/libacjit.a"
AOT_BIN="$CARGO_TARGET_DIR/release/fc2-aot"

step "4/6 AOT cross-compiling PE32 modules -> ARM64 bundle ($JOBS threads)"
AOT_BUNDLE="$ROOT/work/aot/fc3_aot_arm64.bin"
"$AOT_BIN" "$BIN_DIR" "$AOT_BUNDLE" --target aarch64 --jobs "$JOBS"

step "5/6 compiling libfc3recomp.so (ARM64 AOT + Lazy-JIT fallback)"
BD="$ROOT/work/build-android-aot"
$CMAKE -S "$ROOT/android/native" -B "$BD" -G Ninja \
  -DCMAKE_MAKE_PROGRAM="$NINJA" \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-29 \
  -DANDROID_STL=c++_static \
  -DCMAKE_BUILD_TYPE=Release \
  -DAC_LAZY_JIT=ON \
  -DAC_JIT_LIB="$JIT_LIB" \
  -DAC_AOT_BUNDLE="$AOT_BUNDLE" \
  -DDXVK_SOURCE="$ROOT/work/dxvk9-source"
$NINJA -C "$BD" -j "$JOBS" fc3recomp
mkdir -p "$ROOT/android/app/src/main/jniLibs/arm64-v8a"
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-unneeded \
  -o "$ROOT/android/app/src/main/jniLibs/arm64-v8a/libfc3recomp.so" \
  "$BD/libfc3recomp.so"
if [ -d "$BD/adrenotools" ]; then
  $NINJA -C "$BD" -j "$JOBS" main_hook file_redirect_hook gsl_alloc_hook hook_impl
  for h in libmain_hook.so libfile_redirect_hook.so libgsl_alloc_hook.so libhook_impl.so; do
    HSRC=$(find "$BD/adrenotools" -name "$h" | head -n1)
    [ -n "$HSRC" ] && "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-unneeded \
      -o "$ROOT/android/app/src/main/jniLibs/arm64-v8a/$h" "$HSRC"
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
(cd android && sh ./gradlew --no-daemon -q assembleDebug)
VER=$(sed -n 's/.*versionName = "\(.*\)".*/\1/p' android/app/build.gradle.kts)
APK="out/FarCry3-Android-$VER-aot.apk"
cp android/app/build/outputs/apk/debug/app-debug.apk "$APK"
(cd out && sha256sum "$(basename "$APK")" > SHA256SUMS.txt)
ls -lh "$APK" out/SHA256SUMS.txt
cat out/SHA256SUMS.txt
