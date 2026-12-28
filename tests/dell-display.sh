#!/bin/bash
# Pass the resolved and pinned UniXNU drivers/GopFramebuffer directory.
set -euo pipefail
test $# = 1
gop=$(cd -P "$1" && pwd)
cd "$(dirname "$0")/.."
src=$PWD/package/yoga-usb
work=$(mktemp -d "${TMPDIR:-/tmp}/dell-display.XXXXXXXX")
trap 'rm -f "$work"/{NativeLegacyDisplay.cpp,NativeLegacyDisplay.cpp.orig,NativeLegacyDisplay.cpp.rej,gate.inc,fences.inc,meter.inc,views.inc,timer.inc,host};rmdir "$work"' EXIT
cp "$gop/NativeLegacyDisplay.cpp" "$work/"
(cd "$work";patch -s -f -F 0 -p1 -i "$src/dell-frame.patch")
file="$work/NativeLegacyDisplay.cpp"
awk '
/^        if\(!directOn && !gpuBypass && dellPanelSize\(/ {show=1;n++}
show && /^        noteSurface\(/ {show=0}
show {print}
END {if(n!=1 || show)exit 1}
' "$file" > "$work/gate.inc"
awk '
/^    struct E1Snapshot / {p=1;n++}
/^    IOTimerEventSource \*fenceTimer=/ {p=0}
/^    bool gpuWrote\(/ {p=1;n++}
/^    static void fenceFired\(/ {p=0}
/^    void fenceTick\(/ {p=1;n++}
/^    bool cancelSwapsAfterTimeout\(/ {p=1;n++;sub(" override","")}
p {print}
p && n>=3 && /^    }$/ {p=0}
END {if(n!=4 || p)exit 1}
' "$file" > "$work/fences.inc"
awk '
/^static unsigned busyPolls,/ {p=1;n++}
/^void native_legacy_copy_timing_observed/ {p=0}
p {print}
END {if(n!=1 || p)exit 1}
' "$src/YogaDisplay.cpp" > "$work/meter.inc"
# Run the staged mapping/copy path on RAM, replacing only two cycle
# counter reads and the device store barrier with host sentinels.
awk '
/^        const bool hold=dellViewEligible\(/ {p=1;n++}
p && /^        if\(half\) \{/ {p=0}
p && /uint64_t begin;__asm__/ {print "                uint64_t begin=1;";b++;next}
p && /uint64_t end;__asm__/ {print "                    uint64_t end=2;";e++;next}
p && /__asm__ volatile\("dsb sy"/ {print "                    ++barriers;";d++;next}
p {print}
END {if(n!=1 || p || b!=1 || e!=1 || d!=1)exit 1}
' "$file" > "$work/views.inc"
awk '
/^    void vsyncTick\(\)/ {p=1;n++}
p && /^        if\(gopVsyncPll / {p=0;print "        vsyncArmed=true;vsyncTimer->wakeAtTime(vsyncNext);";print "    }"}
p {print}
END {if(n!=1 || p)exit 1}
' "$file" > "$work/timer.inc"
for test in tests/dell-timer.cpp tests/dell-fence.cpp tests/dell-panel.cpp tests/yoga-xr10.cpp tests/dell-views.cpp;do
    "${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fno-omit-frame-pointer \
        -fsanitize=address,undefined -fno-sanitize-recover=all -I"$work" -I"$src" -I"$gop" "$test" -o "$work/host"
    "$work/host"
done
