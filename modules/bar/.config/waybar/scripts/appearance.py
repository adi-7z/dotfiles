"""Transactional layout settings. No UI dependencies."""
import json, os, re, shutil, subprocess, tempfile, time
from pathlib import Path

HOME = Path.home()
C = HOME / '.config'
STATE = HOME / '.local/state/niri-layout'
HERE = Path(__file__).resolve().parent
DEFAULT = dict(menu_opacity=69,opacity=None,gaps=12,width=1.5,blur=3,
               wallpaper=str(HOME/'Pictures/wall.png'),folder=str(HOME/'Pictures/Wallpapers'))
SETTINGS = C/'waybar/appearance.json'
BAR = C/'waybar/config.jsonc'
NIRI = C/'niri/config.kdl'

def settings():
    result=DEFAULT.copy()
    if NIRI.is_file():
        data=NIRI.read_text()
        levels=re.findall(r'(?m)^    opacity ([0-9.]+) // desktop-opacity:',data)
        if levels and len(set(levels))==1:
            result['opacity']=round(100*float(levels[0]))
        for name,pat in [('width',r'\n    border \{[^}]*?\n        width ([0-9.]+)'),('gaps',r'(?m)^    gaps ([0-9]+)'),('blur',r'(?m)^    passes ([0-9]+)')]:
            match=re.search(pat,data)
            if match:result[name]=float(match[1])
    if SETTINGS.exists():
        stored=json.loads(SETTINGS.read_text())
        result['menu_opacity']=max(35,min(100,int(stored.get('menu_opacity',69))))
        for key in ('wallpaper','folder'):
            result[key]=stored.get(key,result[key])
    return result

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
    level=s.get('opacity')
    if level is not None and not 65<=level<=100:
        raise ValueError('Opacity outside slider range')
    def opacity(match):
        value=match[1] if level is None else f'{level/100:.2f}'
        return f'    opacity {value} // desktop-opacity: {match[1]}'
    text=re.sub(r'(?m)^    opacity [0-9.]+ // desktop-opacity: ([0-9.]+)$',opacity,text)
    text=re.sub(r'(?m)^(    gaps )\S+',lambda m:m[1]+str(int(s['gaps'])),text,count=1)
    text=re.sub(r'(?m)^(    passes )\S+',lambda m:m[1]+str(int(s['blur'])),text,count=1)
    return re.sub(r'(\n    border \{[^}]*?\n        width )[^\s]+',lambda m:m[1]+str(s['width']),text,count=1)

def validate(text):
    with tempfile.NamedTemporaryFile(dir=NIRI.parent,suffix='.kdl',mode='w') as f:
        f.write(text)
        f.flush()
        subprocess.run(['niri','validate','-c',f.name],check=True,capture_output=True)

def commit(files,transition=False,original=None):
    files={k:v for k,v in files.items() if (k==NIRI and original is not None) or not k.exists() or k.read_text()!=v}
    if not files:return
    if NIRI in files:validate(files[NIRI])
    d,before=snapshot(files)
    if original is not None:
        before['niri/config.kdl']=original
        atomic(d/'before.json',json.dumps(before))
    try:
        if transition: subprocess.run(['niri','msg','action','do-screen-transition','-d','130' if BAR in files else '45'],check=False)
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
