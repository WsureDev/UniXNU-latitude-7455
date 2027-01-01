#!/bin/bash
# Fail if the real driver no longer matches the exact replacement seams.
# Do not run any MMIO, SMC or kernel code on the host.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
src="$root/package/yoga-usb"
work=$(mktemp -d "${TMPDIR:-/tmp}/thena-tests.XXXXXXXX")
trap 'rm -f "$work"/ThenaMTFixture.inc "$work"/ThenaWlanFixture.inc "$work"/ThenaFixture.inc "$work"/runner "$work"/unit; rmdir "$work"' EXIT
compiler=${CXX:-c++}
flags=(-std=c++17 -O1 -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all -I"$src" -I"$work")
# Exercise the actual worker's routing code without IORegistry or kernel IO.
awk '
    /^struct TouchStats / {copy=1;stats++}
    /^enum Stack / {print;copy=0}
    /^mt::Encoder encoder;/ {copy=1}
    /^unsigned attachedStack/ {copy=0}
    /^bool sendMT/ {copy=1;send++}
    /^void attachBridge/ {copy=0}
    /^extern "C" bool dell_mt_report.* \{$/ {copy=1;route++}
    /^extern "C" void dell_mt_status/ {copy=0}
    copy {print}
    END {if (stats!=1 || send!=1 || route!=1) exit 1}
' "$src/DellHid.cpp" > "$work/ThenaMTFixture.inc"
"$compiler" "${flags[@]}" tests/dell-mt.cpp -o "$work/unit"
"$work/unit"
# Keep the production Wi-Fi reader. Replace only the IOKit includes.
cat > "$work/ThenaWlanFixture.inc" <<'CPP'
#include <cstdlib>
#include <cstring>
static bool failReportAllocation=false;
static void *IOMallocData(size_t n) { return failReportAllocation ? nullptr : std::malloc(n); }
static void IOFreeData(void *p,size_t) { std::free(p); }
CPP
sed '/^#include <IOKit\//d' "$src/DellWifi.cpp" >> "$work/ThenaWlanFixture.inc"
"$compiler" "${flags[@]}" tests/dell-wlan.cpp -o "$work/unit"
"$work/unit"
"$compiler" "${flags[@]}" tests/dell-wifi-bar.cpp -o "$work/unit"
"$work/unit"
"$compiler" "${flags[@]}" tests/dell-wifi-memory.cpp -o "$work/unit"
"$work/unit"
"$compiler" "${flags[@]}" tests/dell-thena.cpp -o "$work/unit"
"$work/unit"
for spec in "true:false" "false:true" "false:false";do
    mode=${spec%%:*}
    timed=${spec##*:}
    awk -v opt="$mode" -v tdesk="$timed" '
        /^namespace Thena \{/ {copy=1}
        /^constexpr bool shortCheck =/ {sub(/= (true|false);/,"= " opt ";");m++}
        /^constexpr bool timedDesktop =/ {sub(/= (true|false);/,"= " tdesk ";");td++}
        /^struct Mmio \{/ {copy=0;print "using Mmio=FakeHardware;";mapn++}
        /^static Mmio thermalIO/ {copy=1}
        /^static int32_t psci\(/ {copy=0;print "static int32_t psci(unsigned op,unsigned arg) { return fakePsci(op,arg); }";p++}
        /^\[\[noreturn\]\] static void off\(/ {copy=1}
        /__asm__ volatile\("wfi"/ {print "    __builtin_trap();";w++;next}
        /^\/\/ EC worker implementation/ {copy=0}
        copy {print}
        END {if (mapn!=1 || m!=1 || td!=1 || p!=1 || w!=1) exit 1}
    ' "$src/DellBench.cpp" > "$work/ThenaFixture.inc"
    if grep -E 'yoga_safe_mmio|__asm__|#include' "$work/ThenaFixture.inc";then exit 1;fi
    "$compiler" "${flags[@]}" tests/dell-lifecycle.cpp -o "$work/runner"
    if [[ $mode == true ]];then
        for i in {0..32};do "$work/runner" "$i";done
        for i in {33..48};do "$work/runner" "$i";done
    elif [[ $timed == true ]];then
        for i in {0..32};do "$work/runner" "$i";done
        for i in {49..88};do "$work/runner" "$i";done
    else
        for i in 89 90 91 92;do "$work/runner" "$i";done
    fi
done
