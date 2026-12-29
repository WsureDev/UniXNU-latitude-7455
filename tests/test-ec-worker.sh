#!/bin/bash
# Compile the production launch and snapshot paths with fake kernel primitives.
set -euo pipefail
cd "$(dirname "$0")/.."
w=$(mktemp -d "${TMPDIR:-/tmp}/rfan-worker.XXXXXX")
trap 'rm -f "$w/worker.inc" "$w/worker"; rmdir "$w"' EXIT
sed -n '/^\/\/ EC worker implementation/,$p' package/yoga-usb/DellBench.cpp > "$w/worker.inc"
c++ -std=c++17 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Ipackage/yoga-usb -I"$w" tests/ec-worker.cpp -o "$w/worker"
"$w/worker"
