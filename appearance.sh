#!/bin/sh
# Optional. Run inside your desktop session, independently of ./dot.
set -eu
schema=org.gnome.desktop.interface
set_key() { gsettings set "$schema" "$1" "$2"; }
set_key color-scheme prefer-dark
set_key gtk-theme Catppuccin-Dark
set_key icon-theme MacTahoe-dark
set_key cursor-theme MacTahoe-cursors
set_key cursor-size 24
set_key font-name 'SF Pro Text 11'
