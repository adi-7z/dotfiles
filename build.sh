#!/usr/bin/env bash
# Build only the helpers required by the requested modules, outside the live home.
set -euo pipefail
cd "$(dirname "$0")"
dest=$1 work=$2 panel=$3 home=$4
shift 4
lib=$dest/.local/libexec
bar=$dest/.config/waybar/icon-fade
mkdir -p "$lib" "$work"
compile() {
  local packages=$1 output=$2
  shift 2
  pkg-config --exists --print-errors $packages
  cc -O2 -Wall -Wl,-z,defs "$@" -o "$output" $(pkg-config --cflags --libs $packages) -lm
}
project() {
  local dir=$1 name=$2
  shift 2
  meson setup --wrap-mode=nodownload --buildtype=release "$work/$name" "src/$dir" "$@"
  meson compile -C "$work/$name" -j 4
}
for module; do
 case $module in
 bar)
  mkdir -p "$bar"
  compile 'gtk+-3.0 gtk-layer-shell-0 playerctl wayland-client libnm libpulse-mainloop-glib' "$bar/music-lock-events.so" -shared -fPIC src/bar/music{,-effect}.c src/bar/gamma-control.c
  compile "gtk+-3.0 wayland-client" "$bar/bell-blur.so" -shared -fPIC src/bar/{bell-blur,music-effect,gamma-control}.c -lm
  compile 'gtk+-3.0' "$bar/taskbar-local.so" -shared -fPIC src/bar/icon-fade.c
  compile 'gtk+-3.0' "$bar/panel-sf.so" -shared -fPIC "-DPANEL=\"$panel\"" src/bar/panel.c
  compile libsystemd "$lib/smooth-backlight" "-DPANEL=\"$panel\"" src/bar/backlight.c ;;
 session)
  bash src/session/build-wipe.sh "$lib/compact-wipe"
  compile 'gtk+-3.0 gtk-layer-shell-0' "$lib/login-fade" "-DUSER_HOME=\"$home\"" src/session/login-fade.c
  compile 'gtk+-3.0 gtk-layer-shell-0 gio-unix-2.0' "$lib/power-fade" src/session/fade.c ;;
 lock)
  project lock lock --prefix=/usr -Dpam=enabled -Dman-pages=disabled
  install -m755 "$work/lock/swaylock" "$lib/swaylock-pills" ;;
 motion)
  # fcft's pkg-config metadata also needs the tllist headers.
  cat > "$work/tllist.pc" <<PC
Name: tllist
Description: Typed linked list header
Version: 1.1.0
Cflags: -I$PWD/src/fuzzel/subprojects/tllist
PC
  export PKG_CONFIG_PATH="$work${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
  project fuzzel fuzzel -Dsvg-backend=resvg -Denable-cairo=enabled
  install -m755 "$work/fuzzel/fuzzel" "$lib/fuzzel-motion" ;;
 sidebars)
  mkdir -p "$lib/polished-sidebars"
  for pair in bluetooth-manager-sidebar-1.0.0:bm network-manager-sidebar-1.4.0:nm; do
   name=${pair#*:}
   project "side/${pair%:*}" "$name" --prefix=/usr --libexecdir=libexec
   for suffix in '' -gui; do
    file="$name-sidebar$suffix"
    install -m755 "$(find "$work/$name" -type f -name "$file" -print -quit)" "$lib/polished-sidebars/$file"
   done
  done ;;
 esac
done
