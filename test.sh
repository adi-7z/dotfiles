#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -r -- "$tmp"' EXIT
export HOME="$tmp/other-user"
mkdir -p "$HOME/.config/kitty"
echo original >"$HOME/.config/kitty/kitty.conf"
./dot plan kitty >"$tmp/plan"
grep -qx original "$HOME/.config/kitty/kitty.conf"
./dot apply kitty shell
echo edited >>"$HOME/.bashrc"
if ./dot undo 2>"$tmp/errors"; then exit 1; fi
grep -q 'Edited since install' "$tmp/errors"
cp modules/shell/.bashrc "$HOME/.bashrc"
./dot undo
test ! -e "$HOME/.bashrc"
grep -qx original "$HOME/.config/kitty/kitty.conf"
./dot apply all --backlight amdgpu_bl1 --width 1100
grep -Fq "$HOME/.local/libexec" "$HOME/.config/niri/config.kdl"
! grep -q 'eDP-1' "$HOME/.config/niri/config.kdl" || exit 1
test -f "$HOME/.config/gtk-4.0/gtk.css"
test -d "$HOME/.config/gtk-4.0/assets"
test -f "$HOME/.config/systemd/user/graphical-session.target.wants/desktop-power-fade.service"
for f in smooth-backlight power-fade login-fade fuzzel-motion swaylock-pills polished-sidebars/{nm,bm}-sidebar{,-gui}; do
  test -x "$HOME/.local/libexec/$f"
done
python - <<'PY'
import ctypes, json, pathlib, re
bar=pathlib.Path.home()/'.config/waybar'
cfg=json.loads((bar/'config.jsonc').read_text())
assert cfg['width']==1100
for name in ('music', 'panel', 'icon-fade'):
    lib=ctypes.CDLL(cfg['cffi/'+name]['module_path'])
    assert lib.wbcffi_init
for name in re.findall(r'url\("([^"]+)"\)',(bar/'style.css').read_text()):
    assert (bar/name).is_file(), name
PY
./dot undo
grep -qx original "$HOME/.config/kitty/kitty.conf"
test ! -e "$HOME/.config/niri/config.kdl"
./dot apply niri --laptop
grep -q 'eDP-1' "$HOME/.config/niri/config.kdl"
./dot undo
echo "Restore checks passed"
