#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-${ANDROID_SDK:-/usr/local/lib/android/sdk}}}"
if [[ -z "$SDK" ]]; then
  echo "ANDROID_HOME/ANDROID_SDK_ROOT is required for the Rust VM link probe" >&2
  exit 1
fi
NDK="${ANDROID_NDK_HOME:-$SDK/ndk/27.3.13750724}"
TOOLCHAIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
CXX="$TOOLCHAIN/aarch64-linux-android29-clang++"
ARCHIVE="$ROOT/target/aarch64-linux-android/release/libfc3_vm.a"
if [[ ! -x "$CXX" || ! -f "$ARCHIVE" ]]; then
  echo "Missing Android NDK compiler or Rust VM archive ($CXX, $ARCHIVE)" >&2
  exit 1
fi

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
cat > "$TMP/vm_link_probe.cpp" <<'EOF'
#include <cstdint>
#include <cstddef>

extern "C" int tm_rust_vm_host_commit(std::uint32_t, std::uint32_t) { return 0; }
extern "C" void tm_rust_vm_host_zero(std::uint32_t, std::uint32_t) {}
extern "C" void tm_rust_vm_host_release(std::uint32_t, std::uint32_t) {}

extern "C" std::uint32_t fc3_rust_vm_alloc(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
extern "C" int fc3_rust_vm_free(std::uint32_t, std::uint32_t, std::uint32_t);
struct Fc3PeImageInfo {
    std::uint32_t image_base, entry_point, size_of_image, size_of_headers;
    std::uint32_t import_rva, import_size, resource_rva, resource_size;
    std::uint32_t tls_rva, tls_size, iat_rva, iat_size, section_count;
};
extern "C" int fc3_rust_pe_validate(const std::uint8_t *, std::size_t, Fc3PeImageInfo *);
using Fc3PeImportCallback = std::uint32_t (*)(const char *, const char *, std::uint16_t, std::uint32_t, std::uint32_t, void *);
extern "C" int fc3_rust_pe_bind_mapped_imports(
    const std::uint8_t *, std::size_t, std::uint32_t, Fc3PeImportCallback, void *);
extern "C" int fc3_rust_pe_apply_relocations(
    std::uint8_t *, std::size_t, std::uint32_t, std::uint32_t);
extern "C" int fc3_rust_pe_map_image(const std::uint8_t *, std::size_t, std::uint8_t *, std::size_t);
struct Fc3PeTlsInfo {
    std::uint32_t directory_rva, template_start, template_end;
    std::uint32_t index_address, callbacks_address, zero_fill;
};
using Fc3TlsCallback = std::uint32_t (*)(std::uint32_t, void *);
extern "C" int fc3_rust_pe_get_tls_info(const std::uint8_t *, std::size_t, Fc3PeTlsInfo *);
extern "C" int fc3_rust_pe_initialize_tls_block(
    const std::uint8_t *, std::size_t, std::uint8_t *, std::uint64_t, std::uint32_t);
extern "C" int fc3_rust_tls_set_teb_array(std::uint8_t *, std::uint64_t, std::uint32_t, std::uint32_t);
extern "C" int fc3_rust_pe_for_each_tls_callback(const std::uint8_t *, std::size_t, Fc3TlsCallback, void *);
using Fc3PeExportCallback = std::uint32_t (*)(std::uint32_t, const char *, std::uint32_t, const char *, void *);
extern "C" int fc3_rust_pe_for_each_export(const std::uint8_t *, std::size_t, std::uint32_t, Fc3PeExportCallback, void *);
extern "C" std::uint32_t noop_export_callback(std::uint32_t, const char *, std::uint32_t, const char *, void *) { return 1; }
extern "C" std::uint32_t noop_tls_callback(std::uint32_t, void *) { return 1; }

extern "C" std::uint32_t noop_import_callback(
    const char *, const char *, std::uint16_t, std::uint32_t, std::uint32_t, void *) {
    return 1;
}

extern "C" __attribute__((visibility("default")))
std::uint32_t fc3_rust_vm_link_probe() {
    return fc3_rust_vm_alloc(0, 4096, 0x3000, 4);
}
extern "C" __attribute__((visibility("default")))
int fc3_rust_pe_link_probe() {
    Fc3PeImageInfo info{};
    return fc3_rust_pe_validate(nullptr, 0, &info);
}
extern "C" __attribute__((visibility("default")))
int fc3_rust_pe_import_link_probe() {
    return fc3_rust_pe_bind_mapped_imports(nullptr, 0, 0, noop_import_callback, nullptr);
}
extern "C" __attribute__((visibility("default")))
int fc3_rust_pe_relocation_link_probe() {
    return fc3_rust_pe_apply_relocations(nullptr, 0, 0, 0);
}
extern "C" __attribute__((visibility("default")))
int fc3_rust_pe_map_link_probe() {
    return fc3_rust_pe_map_image(nullptr, 0, nullptr, 0);
}
extern "C" __attribute__((visibility("default")))
int fc3_rust_pe_tls_info_link_probe() {
    Fc3PeTlsInfo info{};
    return fc3_rust_pe_get_tls_info(nullptr, 0, &info);
}
extern "C" __attribute__((visibility("default")))
int fc3_rust_pe_tls_block_link_probe() {
    return fc3_rust_pe_initialize_tls_block(nullptr, 0, nullptr, 0, 0);
}
extern "C" __attribute__((visibility("default")))
int fc3_rust_tls_teb_link_probe() {
    return fc3_rust_tls_set_teb_array(nullptr, 0, 0, 0);
}
extern "C" __attribute__((visibility("default")))
int fc3_rust_pe_tls_callbacks_link_probe() {
    return fc3_rust_pe_for_each_tls_callback(nullptr, 0, noop_tls_callback, nullptr);
}
extern "C" __attribute__((visibility("default")))
int fc3_rust_pe_exports_link_probe() {
    return fc3_rust_pe_for_each_export(nullptr, 0, 0, noop_export_callback, nullptr);
}
EOF

"$CXX" -std=c++17 -shared -fPIC -Wl,--no-undefined -Wl,-z,max-page-size=16384 \
  -o "$TMP/libfc3_vm_probe.so" "$TMP/vm_link_probe.cpp" "$ARCHIVE" \
  -ldl -lm -llog -landroid -lc++_shared

echo "Rust VM Android ARM64 static archive linked successfully with C host callbacks"
