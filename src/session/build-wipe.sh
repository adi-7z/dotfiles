#!/bin/bash
set -eu
out=$1
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
stable=$(pkg-config --variable=pkgdatadir wayland-protocols)/stable
for xml in src/fuzzel/external/wlr-layer-shell-unstable-v1.xml "$stable/viewporter/viewporter.xml" "$stable/xdg-shell/xdg-shell.xml"; do
    name=$(basename "$xml" .xml)
    wayland-scanner client-header "$xml" "$d/$name.h"
    wayland-scanner private-code "$xml" "$d/$name.c"
done
cc -O2 -Wall -I"$d" src/session/compact-wipe.c "$d"/*.c -o "$out" $(pkg-config --libs --cflags wayland-client) -lm
