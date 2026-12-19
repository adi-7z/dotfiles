# Appearance

Click the sliders left of the clock. Escape or click outside to close. Choose a preset to apply the palette, or install Matugen 4 and choose Dynamic to derive colors from the current wallpaper. Choose a folder under Wallpaper. The gallery starts in ~/Pictures/Wallpapers and includes ~/Pictures/wall.png when present.

The accent follows the palette unless locked. Windows controls gaps and border thickness. Visual effects changes Niri blur passes. Bar layout controls the seven right-side modules. The workspace, music and clock anchors are fixed. Compact mode temporarily overrides gaps and border width.

Theme changes use Niri’s native screen transition. Qt5ct and Qt6ct use Fusion with generated palettes. Apps using Kvantum directly use the closest installed preset. Reopen apps that cache their theme. GTK applications that draw their own widgets can retain custom colors. To preserve individual configurations, set an `exclude` array in ~/.config/waybar/appearance.json with directory names such as `["kitty","qt5ct","Kvantum"]` and restart the appearance helper.

Undo restores one change and saves intervening edits under ~/.local/state/niri-appearance. From a terminal run `python ~/.config/waybar/scripts/appearance.py undo` and sign in again. Use `./dot undo` for an installation batch.

Run `python test-appearance.py` for isolated palette and recovery checks and `./test.sh` for installation checks. Run `./profile-bar 30` to sample CPU, proportional memory, voluntary context switches and writes. Compare equal workloads and display settings.
