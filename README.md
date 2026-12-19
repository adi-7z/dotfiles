<h1 align="center">Niri / Mocha</h1>
<p align="center">Arch Linux &nbsp; · &nbsp; Niri &nbsp; · &nbsp; Waybar &nbsp; · &nbsp; Catppuccin Mocha</p>

![Waybar with workspace dots, the expanded calendar and system controls](docs/ui/calendar.png)

<p align="center">
  <img width="32%" src="docs/ui/mixer.png" alt="Per-app mixer with master volume, Music and Firefox">
  <img width="32%" src="docs/ui/bluetooth.png" alt="Bluetooth devices with earbud battery, scan and power controls">
  <img width="32%" src="docs/ui/wifi.png" alt="Wi-Fi picker with the connected network and nearby networks">
</p>

<p align="center"><b>App mixer</b> &nbsp; · &nbsp; <b>Bluetooth</b> &nbsp; · &nbsp; <b>Wi-Fi</b><br>
<sub>Captured in Niri with sample apps, devices and networks.</sub></p>

## On the bar

| Click | What opens |
| --- | --- |
| Speaker | Output, microphone and per-app volume. Right-click to mute. |
| Bluetooth | Scan, connect and confirm pairing codes inline. Open ⓘ to trust or forget a device. |
| Wi-Fi | Choose a network and enter its password inline. |
| Brightness | Adjust the backlight and night light warmth. Use the bottom-right switch to toggle night light. |
| Sliders beside clock | Wallpaper, themes, focus accent, gaps, borders, blur and control order. [Appearance guide](docs/appearance.md) |
| Clock | Scroll through months. Click again or outside to close. |
| Battery | Check battery health, power, remaining time, CPU, RAM and disk usage. Click the profile to switch modes. |
| Power | Lock, log out, sleep, restart or shut down. |

Hover over the music stack to switch players. Click a song title to focus its window.

## Shortcuts

| Super + | Action | Super + | Action |
| --- | --- | --- | --- |
| **D** | Search apps | **W** | Clipboard history |
| **↑ / ↓** | Change workspace | **← / →** | Focus a window |
| **V** | Toggle floating | **Shift C** | Toggle compact mode |
| **T** | Kitty | **E** | Files |
| **Z** | Brave Origin | **Alt L** | Lock |
| **Shift W** | Reload Waybar | **1 – 3** | Jump to a workspace |

## Setup

Start from a TTY or another desktop on Arch. Review the [packages](packages/) and [module guide](docs/modules.md) first. Run `./dot` as your regular user.

```sh
git clone https://github.com/adi-7z/dotfiles.git ~/dotfiles
cd ~/dotfiles
sudo pacman -S --needed $(cat packages/core packages/build-extras)
./dot plan desktop
./dot apply desktop
```

Sign in to Niri. Add your own wallpaper at `~/Pictures/wall.png` or keep the solid Mocha background.

- **Individual modules** — `./dot list`, then try `./dot plan kitty micro`.
- **Original VivoBook** — append `--laptop` to plan and apply for the [display preset](laptop.kdl).
- **Services** — use BlueZ, NetworkManager and a PulseAudio-compatible server such as PipeWire Pulse. Keep system Swaylock and PAM installed. Test unlocking before relying on it.

## Uninstall

```sh
cd ~/dotfiles
./dot undo
```

Each undo restores one batch, newest first. Manual edits are copied to the batch’s `before-undo` directory. Backups live in `~/.local/state/niri-dotfiles/`. Packages and optional GSettings changes are separate.
