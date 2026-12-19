"""Exercise all palettes and restore without touching the live desktop."""
import os, sys, json, tempfile
from pathlib import Path
sys.path.insert(0,str(Path(__file__).parent/'modules/bar/.config/waybar/scripts'))
with tempfile.TemporaryDirectory() as tmp:
    os.environ['HOME']=tmp
    import appearance as a
    for d in ('gtk-4.0','gtk-3.0','niri','qt5ct','qt6ct','waybar','kitty','micro/colorschemes'):
        (a.C/d).mkdir(parents=True)
    base=a.C/'gtk-4.0/gtk.css'
    real=a.HOME/'theme.css'
    real.write_text('/* existing */')
    base.symlink_to(real)
    for ver in '56':
        (a.C/f'qt{ver}ct/qt{ver}ct.conf').write_text('[Appearance]\nstyle=kvantum-dark\ncustom_palette=true\ncolor_scheme_path=/tmp/foo')
    a.NIRI.write_text('layout {\n    gaps 12\n    border {\n        width 1.5\n        active-gradient from="#63779f" to="#45475a" angle=45\n    }\n}\nblur {\n    passes 3\n}\n')
    for name in a.THEMES:
        s=a.DEFAULT|dict(theme=name)
        p=a.palette(s)
        assert set(a.BASE)==set(p)
        files=a.render(s,p)
        a.commit(files)
        assert base.is_file() and not base.is_symlink()
        assert real.read_text()=='/* existing */'
        assert a.undo() and base.is_symlink()
    assert not a.undo()
    original=a.NIRI.read_text()
    for value in range(1,9):
        a.atomic(a.NIRI,a.layout(original,a.DEFAULT|dict(gaps=value)))
    a.commit({a.NIRI:a.NIRI.read_text()},original=original)
    assert a.undo() and a.NIRI.read_text()==original and not a.undo()
    print('15 palettes, GTK symlink, slider transaction and Undo passed')
