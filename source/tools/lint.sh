#!/bin/sh
# lint.sh: checks the launcher, the scripts, the Python tools and the TV Tools extension. Nothing is changed.
# Needs: clang-format 18, cppcheck, shellcheck, gcc-arm-linux-gnueabi, libwayland-bin and libwayland-dev (Ubuntu
# packages), python3 with pyflakes, and node with "npm install" done in this folder.
set -eu
cd "$(dirname "$0")/.."
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT

C="package/launcher/cnrun.c tools/orderfile/cov.c container/smoke/softfp_test.c"

echo "== C"
clang-format --dry-run -Werror $C
wayland-scanner client-header tvproto/webos-foreign.xml "$W/webos-foreign-client-protocol.h"
cp /usr/include/wayland-client*.h /usr/include/wayland-util.h /usr/include/wayland-version.h "$W/"
for f in $C; do
	arm-linux-gnueabi-gcc -march=armv7-a -mfpu=neon -mfloat-abi=softfp -std=gnu11 -O2 -Wall -Wextra \
		-Wno-unused-parameter -Wno-format-truncation -Werror -isystem "$W" -c -o /dev/null "$f"
done
cppcheck --quiet --enable=warning,performance,portability --platform=unix32 --std=c11 -D__arm__ -I "$W" \
	--suppress=missingIncludeSystem --suppress=varFuncNullUB --inline-suppr --error-exitcode=1 $C

echo "== shell"
shellcheck -S warning package/run.sh package/launcher/build.sh container/*.sh tools/*.sh tools/*/*.sh

echo "== Python"
python3 -m pyflakes package modalapp container tools tvproto

echo "== JavaScript"
node node_modules/eslint/bin/eslint.js package/ext/tvtools

echo "all checks passed"
