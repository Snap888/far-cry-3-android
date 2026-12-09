#!/bin/sh
# Builds the Far Cry 3 Android APK in Docker (Dual-Mode):
#   Clean-Room Lazy JIT APK (zero game files needed at build time):
#     ./build.sh --lazy
#   Self-Build AOT APK (precompiled ARM64 AOT + Lazy-JIT fallback from your own PC copy):
#     ./build.sh "/path/to/Far Cry 3"
#     ./build.sh "/path/to/FarCry3.zip"
# Result: out/FarCry3-Android-<version>-lazy.apk or out/FarCry3-Android-<version>-aot.apk
set -e
cd "$(dirname "$0")"
ARG1=${1:---lazy}
IMAGE=${IMAGE:-fc3-build}
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
  docker build --platform linux/amd64 -t "$IMAGE" build
fi
mkdir -p work/home
if [ "$ARG1" = "--lazy" ]; then
  docker run --rm --platform linux/amd64 -u "$(id -u):$(id -g)" -e HOME=/w/work/home \
    ${JOBS:+-e JOBS=$JOBS} \
    -v "$PWD:/w" "$IMAGE" sh /w/tools/build_lazy_all.sh
  exit 0
fi
GAME=$ARG1
[ -e "$GAME" ] || { echo "$GAME does not exist"; exit 2; }
if [ -d "$GAME" ]; then
  GAME_MOUNT=$(cd "$GAME" && pwd)
  GAME_ARG=/game
else
  GAME_MOUNT=$(cd "$(dirname "$GAME")" && pwd)
  GAME_ARG="/game/$(basename "$GAME")"
fi
docker run --rm --platform linux/amd64 -u "$(id -u):$(id -g)" -e HOME=/w/work/home \
  ${JOBS:+-e JOBS=$JOBS} \
  -v "$PWD:/w" -v "$GAME_MOUNT:/game:ro" "$IMAGE" sh /w/tools/build_all.sh "$GAME_ARG"
