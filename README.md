# Niri dotfiles

A modular Arch Linux desktop with floating Waybar sections, a sliding workspace indicator, music and tray stacks, a calendar, and a Catppuccin palette. Choose individual tools, the desktop, or the full setup. Everything installs under your home directory.

## Restore

Start in an existing Arch installation with a regular user and GitHub access. Use a TTY or a different desktop session when replacing a running desktop. Review the [package lists](packages/) first.

```sh
git clone https://github.com/adi-7z/dotfiles.git ~/dotfiles
cd ~/dotfiles
sudo pacman -S --needed $(cat packages/core packages/build-extras)
./dot list
./dot plan desktop
./dot apply desktop
```

Log out and select the Niri session. The installer never runs a package manager. Use your existing audio, networking, power and authentication services. [Optional packages](packages/optional) cover common choices. Review [AUR dependencies](packages/aur) before installing them, especially the fonts and icon themes. Select an authentication agent appropriate to the machine. The bundled Niri config starts Soteria.

**For the original VivoBook**, use `./dot apply desktop --laptop` instead of the last command. **On a different machine**, omit that flag so Niri picks the output mode and scale. Place a wallpaper at `~/Pictures/wall.png` at any time. Without that file the next login uses a solid Mocha background.

## Choose modules

| Selection | What it installs |
| --- | --- |
| `core` | Niri, Waybar, session helpers, Fuzzel config, Mako, Kitty, GTK and Qt |
| `desktop` | Core plus locally built Fuzzel motion, Swaylock pills and sidebar fades |
| `all` | Desktop plus every optional module, including Bash and app associations |
| `niri` | Workspace rules, shortcuts, session, bar and launcher |
| `bar` | Waybar CSS, scripts, CFFI modules, smooth backlight and session helpers |
| `session` | Login and power fades, window restore, user service, Swaylock config |
| `launcher`, `notifications`, `kitty`, `gtk`, `qt` | Individual app and appearance settings |
| `motion`, `lock`, `sidebars` | Optional custom Fuzzel, Swaylock and Bluetooth/Wi-Fi builds |
| `micro`, `code`, `tools` | Micro, VS Code settings and keys, btop and Cava |
| `shell`, `defaults`, `mpv` | Bash, MIME associations, or mpv settings for Hikari 0.13 with uosc |

```sh
./dot plan kitty micro                 # preview only
./dot apply kitty micro tools          # mix and match
./dot apply core --width 1100          # narrower logical display
./dot apply bar --backlight amdgpu_bl1 # choose a device from /sys/class/backlight
./dot undo                             # reverse the latest changed batch
```

The default bar width is 1235 logical pixels. Waybar detects the battery and adapter. The build selects the first backlight in name order. On desktops without one, the brightness helper has no panel to control. The original [display preset](laptop.kdl) uses eDP-1 at 1920×1200 with 1.25 scale.

## What changes

- Run `./dot` as the destination user, never with sudo. It expects standard home paths such as `/home/alex` and the usual `~/.config` layout. It refuses redirected parent directories and avoids replacing directories with files.
- Both plan and apply render paths, build selected helpers in temporary storage and validate Niri when available. Plan prints the file changes. Apply copies changed files and backs up their previous contents under `~/.local/state/niri-dotfiles/`. Keep backups private, as previous local configs may contain secrets.
- Undo works newest first and stops if a managed file has changed. Save those edits before restoring. Empty directories can remain. Rerun the module after editing this checkout. Changes in your home directory do not sync back automatically.
- For GNOME apps, optionally run `./appearance.sh` in the graphical session. It writes six interface preferences with GSettings, separately from file backups and undo.
- The original appearance uses SF Pro, Iosevka Nerd Font, JetBrains Mono Nerd Font, MacTahoe icons and cursors, and Tela-circle for Waybar. Install these separately or edit the templates in [modules](modules/). The GTK theme and Kvantum palette are included.
- The setup assumes a Niri version supporting blur and a Waybar build with CFFI and Niri workspace taskbars. The tested versions were Niri 26.04 and Waybar 0.16.0. Rebuild after library updates by reapplying your selection.

## Daily shortcuts

| Key | Action |
| --- | --- |
| Super + D / T / E / Z | Launcher / Kitty / Files / Brave Origin |
| Super + Up / Down | Change workspace |
| Super + Left / Right | Focus adjacent window |
| Super + V | Toggle floating |
| Super + Shift + W | Reload Waybar |
| Super + Alt + L | Lock |

## Local builds and boundaries

[build.sh](build.sh) compiles the [bar](src/bar/) and [session helpers](src/session/) locally. The optional builds use source snapshots with local changes from Fuzzel 1.15.0, Swaylock 1.8.6, [bm-sidebar 1.0.0](https://github.com/Relz/bluetooth-manager-sidebar) and [nm-sidebar 1.4.0](https://github.com/Relz/network-manager-sidebar). Upstream licenses live with the sources. The snapshots allow local builds with the required system libraries. No prebuilt plugins are stored here.

Keep the distro Swaylock package and its PAM configuration installed. The custom locker is selected only for Arch's `swaylock-1.8.6-1` and falls back to the system locker on other versions. For a new system, test locking and unlocking before relying on it. Sidebar system integrations require their corresponding packages. The mpv module expects Hikari and uosc installed separately. Shell and defaults can replace existing preferences, so preview them first.

The repo excludes the wallpaper, fonts, browser profiles, network and Bluetooth credentials, keyrings, histories, clipboard data, window snapshots, caches and local backups. It leaves boot, login manager, system services and hardware policies alone. The [VivoBook fan controller](https://github.com/adi-7z/vivobook-fan) is a separate device-specific project.

## Check a clean restore

Run `./test.sh` after installing build dependencies. It uses a temporary home to check planning, backup, edit protection, undo, both output presets, module builds, CSS assets and dynamic loading of the three Waybar plugins. It does not launch a desktop or test hardware, authentication or power actions.
