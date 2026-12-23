"""Read the desktop's Niri binds on demand. Never run the configured commands."""
import re
import shlex
from pathlib import Path

KEYS = dict(Mod='Win', Super='Win', Page_Down='PgDn', Page_Up='PgUp',
            Slash='/', BracketLeft='[', BracketRight=']', Comma=',', Period='.',
            Minus='−', Equal='=', Escape='Esc', Delete='Del', Print='PrtSc',
            Left='←', Right='→', Up='↑', Down='↓')
MEDIA = {
    'AudioRaiseVolume': ('Volume up', 'Vol +'),
    'AudioLowerVolume': ('Volume down', 'Vol −'),
    'AudioMute': ('Mute speakers', 'Mute'),
    'AudioMicMute': ('Mute microphone', 'Mic mute'),
    'AudioPlay': ('Play or pause', 'Play / pause'),
    'AudioStop': ('Stop playback', 'Stop'),
    'AudioPrev': ('Previous track', 'Previous'),
    'AudioNext': ('Next track', 'Next'),
    'MonBrightnessUp': ('Increase brightness', 'Brightness +'),
    'MonBrightnessDown': ('Decrease brightness', 'Brightness −'),
}
LABELS = {
    'show-hotkey-overlay':'Show shortcuts', 'toggle-keyboard-shortcuts-inhibit':'Toggle shortcut capture',
    'consume-or-expel-window-left':'Join or split left', 'consume-or-expel-window-right':'Join or split right',
    'consume-window-into-column':'Join column', 'expel-window-from-column':'Split from column',
    'toggle-window-floating':'Toggle floating', 'switch-preset-column-width':'Next column width',
    'switch-preset-column-width-back':'Previous column width', 'switch-preset-window-height':'Next window height',
    'expand-column-to-available-width':'Fill available width', 'maximize-window-to-edges':'Maximize to edges',
    'screenshot':'Select screenshot area', 'screenshot-screen':'Capture screen', 'screenshot-window':'Capture window',
}

def bindings(path, seen=None):
    seen=set() if seen is None else seen
    path=path.resolve()
    if path in seen:return
    seen.add(path)
    text=path.read_text()
    for file in re.findall(r'(?m)^\s*include\s+"([^"]+)"',text):
        other=path.parent/Path(file).expanduser()
        if other.is_file():yield from bindings(other,seen)
    text=re.sub(r'(?m)^[ \t]*//.*$', '', text)
    for block in re.findall(r'(?ms)^[ \t]*binds\s*\{(.*?)^\s*\}',text):
        for match in re.finditer(r'(?m)^[ \t]*([\w+.-]+)([^{}\n]*)\{\s*([^{}]+?)\s*\}',block):
            chord,options,command=match.groups()
            try:parts=shlex.split(command.rstrip('; '))
            except ValueError:continue
            if not parts:continue
            action=parts[0]
            title=re.search(r'hotkey-overlay-title="([^"]+)"',options)
            label=title[1] if title else LABELS.get(action,action.replace('-',' ').capitalize())
            keys=' + '.join('Wheel '+KEYS.get(k[11:],k[11:]) if k.startswith('WheelScroll') else KEYS.get(k,k) for k in chord.split('+'))
            group='Windows'
            if chord.removeprefix('XF86') in MEDIA:
                group='Sound & display'
                label,keys=MEDIA[chord[4:]]
            elif action.startswith('spawn'):
                group='Apps & system'
                if not title:
                    if 'session-transition' in command:label={'logout':'Log out','monitors':'Turn off displays'}.get(parts[-1],parts[-1])
                    elif 'toggle-compact' in command:label='Toggle compact mode'
                    elif 'waybar/scripts/launch.sh' in command:label='Reload Waybar'
                    elif 'orca' in command:label='Toggle screen reader'
                    else:label='Open '+Path(parts[1].split()[0]).name if len(parts)>1 and parts[1].strip() else 'Run command'
            elif 'workspace' in action:group='Workspaces'
            elif 'monitor' in action:group='Displays'
            elif 'screenshot' in action or 'shortcut' in action or 'hotkey' in action:group='Apps & system'
            elif any(k in action for k in ('width','height','maximize','fullscreen','center')):group='Sizing & layout'
            if len(parts)>1 and not action.startswith('spawn'):
                label+=' '+parts[1]
            yield group,label,keys,chord,action
