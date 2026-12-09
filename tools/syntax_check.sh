#!/bin/sh
# Syntax-check every gen/recomp_*.c (same flags as the host build) and write all errors to
# work/gen_syntax.log; tools/exclude_from_errors.py then excludes the garbage seeds. Run in ac-hostdev.
cd /w
FLAGS='-DRECOMP_LOCAL_REGS -DRECOMP_MEM_QUAL= -DRECOMP_STRICT_ICALL -DRECOMP_TLS=__thread -DRECOMP_X87_WINDOW -DRECOMP_CPU_STRUCT -DRECOMP_FAST_DISPATCH -Ithird_party/pcrecomp/runtime/recomp32 -Igen -O0 -w -fwrapv -fno-strict-aliasing -include runtime/include/guest_prelude.h -fsyntax-only -ferror-limit=0'
ls gen/recomp_*.c | xargs -P 16 -I{} sh -c "clang $FLAGS {} 2>&1 | grep -E 'error' " > work/gen_syntax.log 2>&1
echo "errors: $(wc -l < work/gen_syntax.log)"
