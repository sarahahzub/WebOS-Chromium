#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
xml=../../tvproto/webos-foreign.xml
wayland-scanner client-header "$xml" "$tmp/webos-foreign-client-protocol.h"
wayland-scanner private-code "$xml" "$tmp/foreign.c"
cc -std=gnu11 -O1 -Wno-format-truncation -I"$tmp" close-full.c "$tmp/foreign.c" -lwayland-client -ldl -pthread -o "$tmp/check"
timeout 5 "$tmp/check"
