#!/bin/sh
# Third-party sources at the exact revisions this port was built and tested with.
# usage: tools/fetch_deps.sh            (skips what is already there)
set -e
cd "$(dirname "$0")/.."
mkdir -p third_party
clone_tag() {   # dir url tag
  [ -d "third_party/$1/.git" ] && return 0
  echo "fetch $1 $3"
  git -c advice.detachedHead=false clone -q --depth 1 --branch "$3" "$2" "third_party/$1"
}
clone_tag dxvk-native      https://github.com/Joshua-Ashton/dxvk-native.git native-1.9.2b   # c8dc91fa, zlib
# Official DXVK 2.6.2 source is fetched side-by-side; do not replace the tested 1.9.2b tree.
clone_tag dxvk-2.6.2       https://github.com/doitsujin/dxvk.git v2.6.2             # 9d6f54a1, signed upstream tag
# Shared Android WSI/loader bridge: pin the exact reviewed DXVK-Android revision.
DXVK_ANDROID_PIN=8eb26bbec59ab48a1781df5c2200699664b38d00
if [ ! -d third_party/dxvk-android/.git ]; then
  git clone -q https://github.com/Snap888/DXVK-Android.git third_party/dxvk-android
fi
git -C third_party/dxvk-android fetch -q --depth 1 origin "$DXVK_ANDROID_PIN"
git -C third_party/dxvk-android checkout -q --detach "$DXVK_ANDROID_PIN"
test "$(git -C third_party/dxvk-android rev-parse HEAD)" = "$DXVK_ANDROID_PIN" \
  || { echo "DXVK-Android source revision mismatch" >&2; exit 1; }
# Official DXVK relies on pinned Vulkan-Headers, SPIRV-Headers and native DirectX headers submodules.
if [ -f third_party/dxvk-2.6.2/.gitmodules ]; then
  git -C third_party/dxvk-2.6.2 submodule update --init --depth 1
fi
# Custom Vulkan driver loader (BSD-2-Clause) + open-source Mesa Turnip (MIT) for Adreno 6xx/7xx.
if [ ! -d third_party/libadrenotools/.git ]; then
  echo "fetch libadrenotools"
  git clone -q --depth 1 --recursive https://github.com/bylaws/libadrenotools.git third_party/libadrenotools
fi
if [ ! -f third_party/turnip/libvulkan_turnip.so ]; then
  echo "fetch Mesa Turnip v25.3.0 R5 Auto (MIT open-source Adreno 6xx/7xx Vulkan driver)"
  mkdir -p third_party/turnip
  TMPZIP=$(mktemp /tmp/turnip.XXXXXX.zip)
  if curl -fsSL -o "$TMPZIP" "https://github.com/K11MCH1/AdrenoToolsDrivers/releases/download/v25.3.0-rc.05/Turnip_v25.3.0_R5_Auto.zip"; then
    python3 -c 'import zipfile, sys; z=zipfile.ZipFile(sys.argv[1]); n=[x for x in z.namelist() if x.endswith(".so")][0]; open(sys.argv[2],"wb").write(z.read(n))' "$TMPZIP" third_party/turnip/libvulkan_turnip.so
  else
    echo "warning: could not fetch Turnip ZIP; building without bundled Turnip"
  fi
  rm -f "$TMPZIP"
fi
# The lifter: upstream pcrecomp (MIT) at 35548b8 plus this port's changes (tools/patches/pcrecomp).
if [ ! -d third_party/pcrecomp/.git ]; then
  echo "fetch pcrecomp 35548b8 + $(ls tools/patches/pcrecomp/*.patch | wc -l) patches"
  git clone -q https://github.com/sp00nznet/pcrecomp third_party/pcrecomp
  git -C third_party/pcrecomp -c advice.detachedHead=false checkout -q 35548b8d0fd8aa853da67edcf7cd6134f6b9cdc7
  git -C third_party/pcrecomp -c user.name=build -c user.email=build@localhost am -q "$PWD"/tools/patches/pcrecomp/*.patch
  test "$(git -C third_party/pcrecomp rev-parse HEAD^{tree})" = "$(cat tools/patches/pcrecomp/TREE)" \
    || { echo "pcrecomp: patched tree differs from the tested one"; exit 1; }
fi
echo "third-party sources ready"
