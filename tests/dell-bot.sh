#!/bin/bash
# Compile out unreachable enumeration and substitute only the ARM yield hint
# on non-ARM test hosts. The clock and xHC API come from the test fixture.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/dell-bot.XXXXXXXX")
trap 'rm -f "$work"/msc.c "$work"/check; rmdir "$work"' EXIT
src=package/yoga-usb
case $(uname -m) in
    arm64|aarch64) cp "$src/usb_msc.c" "$work/msc.c";;
    *) sed 's/__asm__ volatile("yield")/((void)0)/g' "$src/usb_msc.c" >"$work/msc.c";;
esac
link=-Wl,--gc-sections
if [[ $(uname -s) == Darwin ]];then link=-Wl,-dead_strip;fi
"${CC:-cc}" -std=c11 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=all -ffunction-sections -fdata-sections -I"$src" \
    "$work/msc.c" tests/dell-bot.c "$link" -o "$work/check"
"$work/check"
