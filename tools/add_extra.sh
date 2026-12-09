#!/bin/sh
# Append unresolved targets (work/icall.txt from TM_ICALL_COLLECT, or VAs as arguments) to
# config/extra_funcs.txt, rebuild the extra catalog and lift it into gen/extra.
cd "$(dirname "$0")/.."
PY=${PY:-python3}
export PCRECOMP=$PWD/third_party/pcrecomp
if [ $# -gt 0 ]; then for v in "$@"; do echo "$v run-time target" >> config/extra_funcs.txt; done
elif [ -f work/icall.txt ]; then awk '{print $1, $3, "from", $2}' work/icall.txt | sort -u -k1,1 >> config/extra_funcs.txt; fi
awk '!/^#/ && !seen[$1]++ || /^#/' config/extra_funcs.txt > config/extra_funcs.tmp && mv config/extra_funcs.tmp config/extra_funcs.txt
$PY -I tools/extra_catalog.py ref/AssassinsCreed_Dx9.exe work/catalog.json config/extra_funcs.txt work/catalog_extra.json
$PY -I tools/run_lift.py lift ref/AssassinsCreed_Dx9.exe work/catalog_extra.json gen/extra --prefix extra_ | grep -E '"functions"|lift_failures|unimplemented_total'
