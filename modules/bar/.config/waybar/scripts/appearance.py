"""Palette generation and transactional desktop settings. No UI dependencies."""
import json, os, re, shutil, subprocess, tempfile, time
from pathlib import Path

HOME = Path.home()
C = HOME / '.config'
STATE = HOME / '.local/state/niri-appearance'
HERE = Path(__file__).resolve().parent
BASE = dict(re.findall(r'@define-color (\w+) #(\w+);', (HERE/'original.css').read_text()))
# Background, foreground, blue, purple, red, green, yellow
THEMES = {
 'Mocha':'1e1e2e cdd6f4 89b4fa cba6f7 f38ba8 a6e3a1 f9e2af',
 'Macchiato':'24273a cad3f5 8aadf4 c6a0f6 ed8796 a6da95 eed49f',
 'Frappé':'303446 c6d0f5 8caaee ca9ee6 e78284 a6d189 e5c890',
 'Latte':'eff1f5 4c4f69 1e66f5 8839ef d20f39 40a02b df8e1d',
 'Tokyo Night':'1a1b26 c0caf5 7aa2f7 bb9af7 f7768e 9ece6a e0af68',
 'Tokyo Storm':'24283b c0caf5 7aa2f7 bb9af7 f7768e 9ece6a e0af68',
 'Tokyo Day':'e1e2e7 3760bf 2e7de9 9854f1 f52a65 587539 8c6c3e',
 'Nord':'2e3440 eceff4 88c0d0 b48ead bf616a a3be8c ebcb8b',
 'Gruvbox Dark':'282828 ebdbb2 83a598 d3869b fb4934 b8bb26 fabd2f',
 'Gruvbox Light':'fbf1c7 3c3836 076678 8f3f71 9d0006 79740e b57614',
 'Rosé Pine':'191724 e0def4 9ccfd8 c4a7e7 eb6f92 31748f f6c177',
 'Rosé Moon':'232136 e0def4 9ccfd8 c4a7e7 eb6f92 3e8fb0 f6c177',
 'Rosé Dawn':'faf4ed 575279 286983 907aa9 b4637a 56949f ea9d34',
 'Everforest Dark':'2d353b d3c6aa 7fbbb3 d699b6 e67e80 a7c080 dbbc7f',
 'Everforest Light':'fdf6e3 5c6a72 3a94c5 df69ba f85552 8da101 dfa000'}
DEFAULT = dict(theme='Mocha',accent='',lock=False,gaps=12,width=1.5,blur=3,
               wallpaper=str(HOME/'Pictures/wall.png'),folder=str(HOME/'Pictures/Wallpapers'))
SETTINGS = C/'waybar/appearance.json'
BAR = C/'waybar/config.jsonc'
NIRI = C/'niri/config.kdl'

def settings():
    result=DEFAULT.copy()
    if NIRI.is_file():
        data=NIRI.read_text()
        for name,pat in [('width',r'\n    border \{[^}]*?\n        width ([0-9.]+)'),('gaps',r'(?m)^    gaps ([0-9]+)'),('blur',r'(?m)^    passes ([0-9]+)')]:
            match=re.search(pat,data)
            if match:result[name]=float(match[1])
    return result | (json.loads(SETTINGS.read_text()) if SETTINGS.exists() else {})

def mix(a,b,t):
    return ''.join('%02x'%round(int(a[i:i+2],16)*(1-t)+int(b[i:i+2],16)*t) for i in (0,2,4))

def palette(s):
    name=s['theme']
    if name=='Dynamic':
        exe=shutil.which('matugen') or HOME/'.local/bin/matugen'
        raw=subprocess.check_output([exe,'image',s['wallpaper'],'--dry-run','--prefer=saturation','-j','hex'],timeout=12)
        colors=json.loads(raw)['colors']
        values=[colors[k]['default']['color'].lstrip('#') for k in
                ('surface','on_surface','primary','tertiary','error','secondary','tertiary')]
    else:
        values=THEMES[name].split()
    p=dict(zip('base text blue mauve red green yellow'.split(),values))
    bg,fg,blue,purple,red,green,yellow=values
    if name=='Mocha':
        p=BASE.copy()
    else:
        for i,key in enumerate('surface0 surface1 surface2 overlay0 overlay1 overlay2 subtext0 subtext1'.split()):
            p[key]=mix(bg,fg,(i+1)/9)
        p.update(mantle=mix(bg,'000000',.1),crust=mix(bg,'000000',.23),
                 lavender=mix(blue,purple,.5),flamingo=mix(red,fg,.4),rosewater=mix(red,fg,.6),
                 pink=mix(red,purple,.6),sky=mix(blue,green,.3),teal=mix(blue,green,.65),
                 sapphire=mix(blue,green,.18),maroon=mix(red,bg,.15),peach=mix(red,yellow,.5))
    if s['accent']:p['blue']=s['accent']
    assert all(re.fullmatch('[a-fA-F0-9]{6}',v) for v in p.values())
    return p

def atomic(path,data):
    path.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent,delete=False) as f:
        f.write(data.encode())
    os.replace(f.name,path)

def snapshot(files):
    d=STATE/str(time.time_ns())
    d.mkdir(parents=True,mode=0o700)
    before={str(k.relative_to(C)):{"link":os.readlink(k)} if k.is_symlink() else k.read_text() if k.exists() else None for k in files}
    atomic(d/'before.json',json.dumps(before))
    return d,before

def restore(before):
    for key,value in before.items():
        path=C/key
        if value is None:path.unlink(missing_ok=True)
        elif isinstance(value,dict):
            with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
                link=Path(tmp)/'link'
                link.symlink_to(value['link'])
                link.replace(path)
        else:atomic(path,value)

def layout(text,s):
    text=re.sub(r'(?m)^(    gaps )\S+',lambda m:m[1]+str(int(s['gaps'])),text,count=1)
    text=re.sub(r'(?m)^(    passes )\S+',lambda m:m[1]+str(int(s['blur'])),text,count=1)
    return re.sub(r'(\n    border \{[^}]*?\n        width )[^\s]+',lambda m:m[1]+str(s['width']),text,count=1)

def validate(text):
    with tempfile.NamedTemporaryFile(dir=NIRI.parent,suffix='.kdl',mode='w') as f:
        f.write(text)
        f.flush()
        subprocess.run(['niri','validate','-c',f.name],check=True,capture_output=True)

def closest_kvantum(background,accent):
    """Prefer matching lightness, then surface and highlight distance."""
    def rgb(value):
        return tuple(bytes.fromhex(value[:6]))
    def distance(left,right):
        return sum((x-y)**2 for x,y in zip(rgb(left),rgb(right)))
    choices=[]
    for folder in (C/'Kvantum',Path('/usr/share/Kvantum')):
        for path in folder.glob('*/*.kvconfig'):
            try:
                colors=dict(re.findall(r'^(window|highlight)\.color=#([\da-fA-F]{6})',
                                       path.read_text(),re.MULTILINE))
            except (OSError,UnicodeError):
                continue
            if len(colors)!=2:continue
            surface=colors['window']
            mismatch=(sum(rgb(surface))>382)!=(sum(rgb(background))>382)
            score=3*distance(surface,background)+distance(colors['highlight'],accent)
            choices.append((mismatch,score,path.stem))
    return min(choices)[2] if choices else None

def render(s,p):
    files={}
    bg,fg,blue,shade=[p[k] for k in ('base','text','blue','surface0')]
    light=int(bg[:2],16)>150
    aliases=dict(volume='maroon',brightness='yellow',wifi='blue',bton='blue')
    controls=(HERE/'controls.template').read_text()
    if s['theme']!='Mocha' or s['accent']:
        def replace(m):
            key=aliases.get(m[1],m[1])
            return f'@define-color control_{m[1]} #{mix(p[key],bg,.12)};'
        controls=re.sub(r'@define-color control_(\w+) #\w+;',replace,controls)
    files[C/'waybar/controls.css']=controls
    fuzzel=C/'fuzzel/blue.ini'
    if fuzzel.exists():
        roles=dict(background='base',text='text',prompt='subtext1',placeholder='overlay2',
                   input='text',match='blue',selection='surface2',counter='overlay2',border='surface1')
        roles.update({'selection-text':'text','selection-match':'blue'})
        files[fuzzel]=re.sub(r'(?m)^([\w-]+)=[a-fA-F0-9]{6}',lambda m:m[1]+'='+p[roles[m[1]]] if m[1] in roles else m[0],fuzzel.read_text())
    for ver in ('3','4'):
        config=C/f'gtk-{ver}.0/settings.ini'
        if config.is_file():
            mode='Light' if light else 'Dark'
            data=config.read_text()
            if (HOME/'.themes'/('Catppuccin-'+mode)).is_dir():
                data=re.sub('(?m)^gtk-theme-name=Catppuccin-.*','gtk-theme-name=Catppuccin-'+mode,data)
            files[config]=re.sub('(?m)^gtk-application-prefer-dark-theme=.*','gtk-application-prefer-dark-theme='+str(int(not light)),data)
    files[C/'waybar/mocha.css']=''.join(f'@define-color {k} #{p[k]};\n' for k in BASE)
    files[C/'waybar/palette.json']=json.dumps({v:p[k] for k,v in BASE.items()})
    focus='63779f' if s['theme']=='Mocha' and not s['accent'] else mix(blue,bg,.25)
    files[C/'waybar/mocha.css']+=f'@define-color focus_accent #{focus};\n'
    if NIRI.exists():
        files[NIRI]=re.sub(r'active-gradient from="#\w+" to="#\w+" angle=45',
            f'active-gradient from="#{focus}" to="#{p["surface1"]}" angle=45',NIRI.read_text())
    kv=C/'Kvantum/kvantum.kvconfig'
    if kv.is_file():
        selected=closest_kvantum(bg,blue)
        if selected:
            files[kv]=re.sub('(?m)^theme=.*','theme='+selected,kv.read_text(),count=1)
    for ver in ('5','6'):
        folder=C/f'qt{ver}ct'
        path=folder/f'qt{ver}ct.conf'
        if not path.exists():continue
        conf=re.sub('(?m)^style=.*','style=Fusion',path.read_text())
        conf=re.sub('(?m)^custom_palette=.*','custom_palette=true',conf)
        qt=folder/'style-colors.conf'
        files[path]=re.sub('(?m)^color_scheme_path=.*','color_scheme_path='+str(qt),conf)
        roles=[fg,shade,p['surface2'],p['surface1'],p['mantle'],shade,fg,fg,fg,bg,bg,
               p['crust'],blue,bg,blue,p['mauve'],p['mantle'],bg,fg,p['subtext0'],blue]
        files[qt]='[ColorScheme]\n'+''.join(k+'_colors='+', '.join('#ff'+x for x in roles)+'\n' for k in ('active','inactive','disabled'))
    for ver in ('3','4'):
        path=C/f'gtk-{ver}.0/gtk.css'
        if not path.parent.exists():continue
        if path.is_symlink():
            css='@import url("'+path.resolve().as_uri()+'");\n'
        else:
            css=path.read_text() if path.exists() else ''
        if ver=='4' and css.startswith('@import url("file:'):
            other=HOME/'.themes'/('Catppuccin-Light' if light else 'Catppuccin-Dark')/'gtk-4.0/gtk.css'
            if other.exists():css=re.sub('Catppuccin-(Light|Dark)/gtk-4.0/gtk.css',other.parent.parent.name+'/gtk-4.0/gtk.css',css)
        defs=dict(theme_bg_color=bg,theme_fg_color=fg,theme_base_color=bg,theme_text_color=fg,
                  theme_selected_bg_color=blue,theme_selected_fg_color=bg,accent_color=blue,
                  accent_bg_color=blue,accent_fg_color=bg,window_bg_color=bg,window_fg_color=fg,
                  view_bg_color=bg,view_fg_color=fg,headerbar_bg_color=shade,headerbar_fg_color=fg)
        css=re.sub(r'/\* niri appearance \*/.*?/\* end appearance \*/','',css,flags=re.S)
        files[path]=css+'/* niri appearance */\n'+''.join(f'@define-color {k} #{v};\n' for k,v in defs.items())+"/* end appearance */"
    kitty=C/'kitty/current-theme.conf'
    if kitty.exists():
        keys=dict(background=bg,foreground=fg,cursor=blue,selection_background=blue,selection_foreground=bg)
        for n,k in enumerate('surface0 red green yellow blue mauve teal text'.split()):
            keys['color'+str(n)]=p[k]
            keys['color'+str(n+8)]=mix(p[k],fg,.2)
        files[kitty]=''.join(f'{k} #{v}\n' for k,v in keys.items())
    micro=C/'micro/colorschemes/catppuccin-mocha.micro'
    if micro.exists():
        template=HERE/'micro.template'
        files[micro]=re.sub(r'#[a-fA-F0-9]{6}',lambda m:'#'+{v:p[k] for k,v in BASE.items()}.get(m[0][1:],m[0][1:]),template.read_text())
    excluded=set(s.get('exclude',[]))
    return {path:data for path,data in files.items()
            if path.relative_to(C).parts[0] not in excluded}

def commit(files,transition=False,original=None):
    files={k:v for k,v in files.items() if (k==NIRI and original is not None) or not k.exists() or k.read_text()!=v}
    if not files:return
    if NIRI in files:validate(files[NIRI])
    d,before=snapshot(files)
    if original is not None:
        before['niri/config.kdl']=original
        atomic(d/'before.json',json.dumps(before))
    try:
        if transition: subprocess.run(['niri','msg','action','do-screen-transition','-d','0'],check=False)
        for path,value in files.items():atomic(path,value)
        atomic(d/'done','ok')
    except BaseException:
        restore(before)
        raise

def undo():
    latest=max(STATE.glob('*/done'),default=None)
    if not latest:return False
    before=json.loads((latest.parent/'before.json').read_text())
    if 'niri/config.kdl' in before:validate(before['niri/config.kdl'])
    _,current=snapshot([C/key for key in before])
    try:
        restore(before)
        latest.rename(latest.with_name('undone'))
    except BaseException:
        restore(current)
        raise
    return True

if __name__=='__main__':
    import sys
    if sys.argv[1:]==['undo']:print('Restored' if undo() else 'No earlier change')
