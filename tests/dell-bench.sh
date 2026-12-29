#!/bin/bash
# Fail if the real driver no longer matches the exact replacement seams.
# Do not run any MMIO, SMC or kernel code on the host.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
src="$root/package/yoga-usb"
work=$(mktemp -d "${TMPDIR:-/tmp}/thena-tests.XXXXXXXX")
trap 'rm -f "$work"/ThenaFixture.inc "$work"/runner "$work"/unit; rmdir "$work"' EXIT
compiler=${CXX:-c++}
flags=(-std=c++17 -O1 -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all -I"$src" -I"$work")
"$compiler" "${flags[@]}" tests/dell-thena.cpp -o "$work/unit"
"$work/unit"
for mode in true false;do
    awk -v opt="$mode" '
        /^namespace Thena \{/ {copy=1}
        /^constexpr bool shortCheck =/ {sub(/= (true|false);/,"= " opt ";");m++}
        /^struct Mmio \{/ {copy=0;print "using Mmio=FakeHardware;";mapn++}
        /^static Mmio thermalIO/ {copy=1}
        /^static int32_t psci\(/ {copy=0;print "static int32_t psci(unsigned op,unsigned arg) { return fakePsci(op,arg); }";p++}
        /^\[\[noreturn\]\] static void off\(/ {copy=1}
        /__asm__ volatile\("wfi"/ {print "    __builtin_trap();";w++;next}
        /^\/\/ EC worker implementation/ {copy=0}
        copy {print}
        END {if (mapn!=1 || m!=1 || p!=1 || w!=1) exit 1}
    ' "$src/DellBench.cpp" > "$work/ThenaFixture.inc"
    if grep -E 'yoga_safe_mmio|__asm__|#include' "$work/ThenaFixture.inc";then exit 1;fi
    "$compiler" "${flags[@]}" tests/dell-lifecycle.cpp -o "$work/runner"
    for i in {0..32};do "$work/runner" "$i";done
    if [[ $mode == true ]];then
        for i in {33..48};do "$work/runner" "$i";done
    else
        for i in {49..85};do "$work/runner" "$i";done
    fi
done
