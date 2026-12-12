#!/bin/sh
# Build libfc3recomp.so for arm64-v8a with the NDK and drop it into jniLibs.
#   tools/build_android_so.sh [GEN_DIR] [ninja-target...]
# env: ANDROID_SDK (default /sdk), GUEST_OPT (default -O1), JOBS (default 6),
#      RUST_VM=1 to opt into the Rust VirtualAlloc backend.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SDK=${ANDROID_SDK:-/sdk}
NDK=$SDK/ndk/27.3.13750724
CMAKE=$SDK/cmake/3.31.6/bin/cmake
GEN=${1:-$ROOT/gen}; [ $# -gt 0 ] && shift
BD=$ROOT/work/build-android
RUST_VM_CMAKE=OFF
if [ "${RUST_VM:-0}" = "1" ]; then
  RUST_LINKER="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android29-clang"
  if [ ! -x "$RUST_LINKER" ]; then
    echo "Android Rust linker not found: $RUST_LINKER" >&2
    exit 1
  fi
  rustup target add aarch64-linux-android\n  (cd "$ROOT" && CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$RUST_LINKER" cargo build --release --target aarch64-linux-android -p fc3-vm)
  RUST_VM_CMAKE=ON
fi
$CMAKE -S $ROOT/android/native -B $BD -G Ninja -DCMAKE_MAKE_PROGRAM=$SDK/cmake/3.31.6/bin/ninja \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
  -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release -DFC3_RUST_VM=$RUST_VM_CMAKE -DGUEST_OPT=${GUEST_OPT:--O1} "-DGUEST_HOT_OPT=${GUEST_HOT_OPT:--O2}" -DGEN_DIR=$GEN > $BD.cmake.log 2>&1 || { tail -30 $BD.cmake.log; exit 1; }
if [ $# -gt 0 ]; then $SDK/cmake/3.31.6/bin/ninja -C $BD -j${JOBS:-6} "$@"; exit $?; fi
$SDK/cmake/3.31.6/bin/ninja -C $BD -j${JOBS:-6}
mkdir -p $ROOT/android/app/src/main/jniLibs/arm64-v8a
$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip --strip-debug -o $ROOT/android/app/src/main/jniLibs/arm64-v8a/libfc3recomp.so $BD/libfc3recomp.so
ls -la $BD/libfc3recomp.so $ROOT/android/app/src/main/jniLibs/arm64-v8a/
