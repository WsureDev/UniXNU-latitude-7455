#!/bin/bash
# Pass the resolved and pinned UniXNU drivers/GopFramebuffer directory.
set -euo pipefail
test $# = 1
gop=$(cd -P "$1" && pwd)
cd "$(dirname "$0")/.."
src=$PWD/package/yoga-usb
work=$(mktemp -d "${TMPDIR:-/tmp}/dell-display.XXXXXXXX")
trap 'rm -f "$work"/{NativeLegacyDisplay.cpp,NativeLegacyDisplay.cpp.orig,NativeLegacyDisplay.cpp.rej,gate.inc,fences.inc,meter.inc,host};rmdir "$work"' EXIT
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
for test in tests/dell-fence.cpp tests/dell-panel.cpp tests/yoga-xr10.cpp;do
    "${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fno-omit-frame-pointer \
        -fsanitize=address,undefined -fno-sanitize-recover=all -I"$work" -I"$src" -I"$gop" "$test" -o "$work/host"
    "$work/host"
done
