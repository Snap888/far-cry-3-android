#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

PCRECOMP="$TMP/pcrecomp"
git clone -q https://github.com/sp00nznet/pcrecomp "$PCRECOMP"
git -C "$PCRECOMP" checkout -q 35548b8d0fd8aa853da67edcf7cd6134f6b9cdc7
git -C "$PCRECOMP" -c user.name=abi-check -c user.email=abi-check@localhost am -q "$ROOT"/tools/patches/pcrecomp/*.patch

EXPECTED_TREE="$(tr -d '[:space:]' < "$ROOT/tools/patches/pcrecomp/TREE")"
ACTUAL_TREE="$(git -C "$PCRECOMP" rev-parse 'HEAD^{tree}')"
if [[ "$ACTUAL_TREE" != "$EXPECTED_TREE" ]]; then
  echo "pcrecomp patched tree mismatch: expected $EXPECTED_TREE, got $ACTUAL_TREE" >&2
  exit 1
fi

cat > "$TMP/cpu_abi_probe.c" <<'EOF'
#include <stddef.h>
#include "recomp_types.h"

_Static_assert(sizeof(V128) == 16, "V128 size");
_Static_assert(_Alignof(V128) == 16, "V128 alignment");
_Static_assert(sizeof(recomp_cpu_t) == 5440, "recomp_cpu_t size");
_Static_assert(_Alignof(recomp_cpu_t) == 16, "recomp_cpu_t alignment");
_Static_assert(offsetof(recomp_cpu_t, c_eax) == 0, "c_eax offset");
_Static_assert(offsetof(recomp_cpu_t, c_esp) == 12, "c_esp offset");
_Static_assert(offsetof(recomp_cpu_t, c_cur_func) == 48, "c_cur_func offset");
_Static_assert(offsetof(recomp_cpu_t, c_mm) == 88, "c_mm offset");
_Static_assert(offsetof(recomp_cpu_t, c_xmm) == 160, "c_xmm offset");
_Static_assert(offsetof(recomp_cpu_t, c_icall_trace) == 288, "c_icall_trace offset");
_Static_assert(offsetof(recomp_cpu_t, c_icall_from) == 800, "c_icall_from offset");
_Static_assert(offsetof(recomp_cpu_t, c_host) == 1312, "c_host offset");
_Static_assert(offsetof(recomp_cpu_t, c_st_win) == 1344, "c_st_win offset");
_Static_assert(offsetof(recomp_cpu_t, c_st_i64_win) == 3392, "c_st_i64_win offset");

int main(void) { return 0; }
EOF

cc -std=gnu11 -Wall -Wextra -Werror \
  -DRECOMP_CPU_STRUCT -DRECOMP_X87_WINDOW \
  -I"$PCRECOMP/runtime/recomp32" \
  -c "$TMP/cpu_abi_probe.c" -o "$TMP/cpu_abi_probe.o"

cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
  -DRECOMP_CPU_STRUCT -DRECOMP_X87_WINDOW -DRECOMP_CPU_TLS_SLOT=2 \
  -DRECOMP_TLS=__thread -DFC3_RUST_VM=1 \
  -I"$ROOT/runtime/include" -I"$PCRECOMP/runtime/recomp32" \
  -fsyntax-only "$ROOT/runtime/src/mem.c" "$ROOT/runtime/src/loader.c" "$ROOT/runtime/src/thread.c"

cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
  -DRECOMP_CPU_STRUCT -DRECOMP_X87_WINDOW -DRECOMP_CPU_TLS_SLOT=2 \
  -DRECOMP_TLS=__thread -DFC3_RUST_VM=1 -DAC_LAZY_JIT=1 \
  -I"$ROOT/runtime/include" -I"$PCRECOMP/runtime/recomp32" \
  -fsyntax-only "$ROOT/runtime/src/loader.c" "$ROOT/runtime/src/thread.c"

echo "C ABI and Rust-VM C bridge syntax probes passed against exact patched pcrecomp tree $ACTUAL_TREE (AOT and Lazy JIT)"
