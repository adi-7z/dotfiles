#!/usr/bin/python
"""Clock companion. Uses the Waybar anchor signal and GTK frame clock."""
import ctypes as ct
import os, subprocess, sys, json, re, signal, concurrent.futures
from pathlib import Path
import gi
gi.require_version('Gtk','3.0')
gi.require_version('GtkLayerShell','0.1')
from gi.repository import Gtk, Gdk, Gio, GLib, GdkPixbuf, GtkLayerShell as L
import appearance as a

EDGE=L.Edge
BUS='org.waybar.Bell'
PATH='/org/waybar/Bell'
MODULES={'pulseaudio/slider':'Audio','custom/bluetooth':'Bluetooth','network':'Wi-Fi',
         'cffi/panel':'Display','battery':'Battery','custom/power':'Power','tray':'Tray'}
def thumb(path):
    import hashlib
    cache=a.HOME/'.cache/niri-appearance'
    cache.mkdir(parents=True,exist_ok=True,mode=0o700)
    key=hashlib.sha256((str(path)+str(path.stat().st_mtime_ns)).encode()).hexdigest()
    dest=cache/(key+'.png')
    if not dest.exists():
        pix=GdkPixbuf.Pixbuf.new_from_file_at_scale(str(path),240,140,True)
        pix.savev(str(dest),'png',[],[])
    return GdkPixbuf.Pixbuf.new_from_file_at_scale(str(dest),116,66,True)

def button(text,fn):
    b=Gtk.Button(label=text)
    b.connect('clicked',lambda *_:fn())
    b.connect('enter-notify-event',lambda w,e:w.get_window().set_cursor(Gdk.Cursor.new_from_name(w.get_display(),'pointer')))
    return b

def box(vertical=False):
    return Gtk.Box(orientation=Gtk.Orientation.VERTICAL if vertical else Gtk.Orientation.HORIZONTAL,spacing=4)

def surface(name):
    w=Gtk.Window()
    w.set_visual(w.get_screen().get_rgba_visual())
    w.set_name(name)
    w.set_resizable(False)
    L.init_for_window(w)
    L.set_namespace(w,'bar-appearance')
    L.set_layer(w,L.Layer.TOP)
    L.set_exclusive_zone(w,-1)
    for edge in (EDGE.LEFT,EDGE.BOTTOM):L.set_anchor(w,edge,True)
    return w

class Panel:
    def __init__(self):
        self.s=a.settings()
        self.pool=concurrent.futures.ThreadPoolExecutor(max_workers=1)
        self.jobs=[]
        self.tiles=[]
        self.drag=None
        self.request=None
        self.pending=0
        self.wall=None
        self.pool_bg=concurrent.futures.ThreadPoolExecutor(max_workers=1)
        self.bus=Gio.bus_get_sync(Gio.BusType.SESSION,None)
        self.style=Gtk.CssProvider()
        Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(),self.style,800)
        self.paint()
        self.orb=surface('orb')
        self.orb.add(button('',self.toggle))
        self.win=surface('panel')
        L.set_layer(self.win,L.Layer.OVERLAY)
        self.win.connect('key-press-event',self.key)
        self.dismiss=surface('dismiss')
        for edge in (EDGE.RIGHT,EDGE.TOP):L.set_anchor(self.dismiss,edge,True)
        self.dismiss.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
        self.dismiss.connect('button-press-event',lambda *_:self.toggle())
        self.reveal=Gtk.Revealer()
        self.reveal.set_transition_type(Gtk.RevealerTransitionType.SLIDE_UP)
        self.reveal.set_transition_duration(210)
        self.reveal.connect('notify::child-revealed',self.settled)
        self.win.add(self.reveal)
        self.body=box(True)
        self.body.set_size_request(288,314)
        self.reveal.add(self.body)
        self.head=box()
        self.body.add(self.head)
        self.stack=Gtk.Stack()
        self.stack.set_transition_duration(155)
        self.body.pack_start(self.stack,True,True,0)
        self.status=Gtk.Label()
        self.status.set_max_width_chars(32)
        self.status.set_ellipsize(3)
        self.body.add(self.status)
        self.glass=None
        self.win.connect('destroy',lambda *_:Gtk.main_quit())
        try:
            lib=ct.CDLL(str(a.HERE.parent/'icon-fade/bell-blur.so'))
            lib.bell_init.argtypes=[ct.c_void_p]
            lib.bell_mask.argtypes=[ct.c_void_p,ct.POINTER(ct.c_int),ct.c_int]
            if lib.bell_init(hash(self.win)):
                self.glass=lib
                self.win.connect('size-allocate',self.mask)
                self.win.connect('map',lambda w:self.mask(w,w.get_allocation()))
                self.win.connect('unmap',lambda *_:lib.bell_release())
        except OSError:pass
        self.bus.signal_subscribe(None,BUS,'Customize',PATH,None,0,self.position)
        self.bus.emit_signal(None,PATH,BUS,'Locate',None)
        if a.SETTINGS.exists() and self.s['wallpaper']!=a.DEFAULT['wallpaper']:self.background()
    def mask(self,w,r):
        self.glass.bell_mask(hash(w),(ct.c_int*6)(0,0,r.width,r.height,0,r.height),1)
    def paint(self):
        path=a.C/'waybar/palette.json'
        colors=json.loads(path.read_text()) if path.exists() else {}
        get=lambda k:'#'+colors.get(a.BASE[k],a.BASE[k])
        self.style.load_from_data(f"""
        window {{background:transparent;}}
        #orb,#panel {{background:alpha({get('base')},.82);border-radius:14px;box-shadow:inset 0 0 0 1px {get('surface1')};}}
        * {{color:{get('text')};font: 13px 'SF Pro Text','JetBrainsMonoNL Nerd Font Propo';}}
        button {{border:none;box-shadow:none;background:none;min-width:24px;min-height:26px;padding:2px 6px;border-radius:13px;}}
        button:hover {{background:alpha({get('surface1')},.55);}}
        #orb button {{background:{get('surface0')};color:{get('blue')};min-height:22px;min-width:22px;margin:3px;padding:0;}}
        #orb button label {{color:{get('blue')};font:12px 'JetBrainsMonoNL Nerd Font Propo';}}
        #orb button:hover {{background:{get('surface1')};}}
        #panel > revealer > box {{padding:10px;}}
        #panel stack,viewport,scrolledwindow {{background:transparent;border:0;}}
        #active {{box-shadow:inset 0 0 0 2px {get('blue')};}}
        scale highlight {{background:{get('blue')};}}
        """.encode())
    def position(self,b,s,p,i,m,args):
        x,margin,width,height=args.unpack()
        if not 14<=x<=width-14:return
        for win,left,bottom in [(self.orb,x-14,margin),(self.win,max(4,min(width-292,x-144)),margin+36)]:
            L.set_margin(win,EDGE.LEFT,left)
            L.set_margin(win,EDGE.BOTTOM, bottom)
        self.orb.show_all()
    def key(self,w,e):
        if e.keyval==Gdk.KEY_Escape:self.toggle()
    def settled(self,w,*_):
        if not w.get_reveal_child():self.win.hide()
    def cancel(self):
        for job in self.jobs:job.cancel()
        self.jobs.clear()
        self.tiles.clear()
    def toggle(self):
        if self.reveal.get_reveal_child():
            if self.drag:
                a.atomic(a.NIRI,self.drag[1])
                self.drag=None
            if self.pending:
                GLib.source_remove(self.pending)
                self.pending=0
            self.cancel()
            self.dismiss.hide()
            L.set_keyboard_mode(self.win,L.KeyboardMode.NONE)
            self.reveal.set_reveal_child(False)
            GLib.timeout_add(235,lambda:self.settled(self.reveal))
        else:
            self.page('Appearance')
            self.dismiss.show()
            L.set_keyboard_mode(self.win,L.KeyboardMode.EXCLUSIVE)
            self.win.show_all()
            self.reveal.set_reveal_child(True)
    def page(self,title):
        self.cancel()
        self.title=title
        self.status.set_text('')
        home=title=='Appearance'
        for w in self.head.get_children():w.destroy()
        if not home:self.head.add(button('‹',lambda:self.page('Appearance')))
        self.head.pack_start(Gtk.Label(label=title),True,True,0)
        self.head.add(button('Undo',self.undo))
        self.head.add(button('×',self.toggle))
        scroll=Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER,Gtk.PolicyType.AUTOMATIC)
        content=box(True)
        scroll.add(content)
        if home:
            for key in ['Wallpaper','Theme','Accent','Windows','Visual effects','Bar layout']:
                label=key+('   ·   '+self.s['theme'] if key=='Theme' else '')+'    ›'
                content.add(button(label,lambda k=key:self.page(k)))
        elif title=='Theme':
            for name in [*a.THEMES,'Dynamic']:
                b=button(name,lambda n=name:self.apply(theme=n))
                if name in a.THEMES:
                    swatches=' '.join(f'<span foreground="#{v}">●</span>' for v in a.THEMES[name].split()[2:5])
                    b.get_child().set_markup(swatches+'    '+name)
                if name==self.s['theme']:b.set_name('active')
                content.add(b)
        elif title=='Accent':
            content.add(button('Lock accent   '+('On' if self.s['lock'] else 'Off'),lambda:self.apply(lock=not self.s['lock'])))
            for key in ('Default','blue','mauve','pink','red','peach','yellow','green','teal'):
                b=button(key.title(),lambda k=key:self.apply(accent='' if k=='Default' else a.BASE[k]))
                if key!='Default':b.get_child().set_markup(f'<span foreground="#{a.BASE[key]}">●</span>   {key.title()}')
                content.add(b)
        elif title=='Wallpaper':
            content.add(button('Choose folder…',self.folder))
            grid=Gtk.Grid(column_spacing=4,row_spacing=4,column_homogeneous=True)
            content.add(grid)
            paths=sorted(Path(self.s['folder']).expanduser().glob('*'))
            wall=Path(a.DEFAULT['wallpaper'])
            if wall.exists() and wall not in paths:paths.insert(0,wall)
            for i,path in enumerate(p for p in paths if p.suffix.lower() in ('.jpg','.jpeg','.webp','.png') and p.is_file()):
                b=button('',lambda p=path:self.apply(wallpaper=str(p)))
                b.set_size_request(124,74)
                if str(path)==self.s['wallpaper']:b.set_name('active')
                grid.attach(b,i%2,i//2,1,1)
                self.tiles.append((path,b))
            adj=scroll.get_vadjustment()
            adj.connect('changed',self.load_visible,scroll)
            adj.connect('value-changed',self.load_visible,scroll)
            GLib.idle_add(self.load_visible,adj,scroll)
        elif title=='Bar layout':
            config=json.loads(a.BAR.read_text())
            order=config['modules-right']
            for key in [k for k in order if k in MODULES]+[k for k in MODULES if k not in order]:
                row=box()
                content.add(row)
                row.pack_start(button(('✓  ' if key in order else '')+MODULES[key],lambda k=key:self.module(k,0)),True,True,0)
                if key in order:
                    for d,glyph in [(-1,'‹'),(1,'›')]:
                        row.add(button(glyph,lambda k=key,d=d:self.module(k,d)))
        else:
            for key,label,lo,hi,step in ([('blur','Blur passes',1,5,1)] if title=='Visual effects' else [('gaps','Window gaps',0,28,1),('width','Border width',0.5,5,.5)]):
                content.add(Gtk.Label(label=label))
                scale=Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL,lo,hi,step)
                scale.set_value(self.s[key])
                scale.connect('button-press-event',self.begin)
                scale.connect('value-changed',self.preview,key)
                scale.connect('button-release-event',self.release,key)
                content.add(scale)
        old=self.stack.get_children()
        scroll.show_all()
        self.stack.add(scroll)
        self.stack.set_transition_type(Gtk.StackTransitionType.SLIDE_RIGHT if home else Gtk.StackTransitionType.SLIDE_LEFT)
        self.stack.set_visible_child(scroll)
        self.head.show_all()
        GLib.timeout_add(185,lambda:self.cleanup(old))
    def cleanup(self,old):
        for item in old:
            if item!=self.stack.get_visible_child():item.destroy()
    def load_visible(self,adj,scroll):
        if not self.tiles or self.stack.get_visible_child()!=scroll:return
        start=max(0,int(adj.get_value()/78)-1)*2
        end=(int((adj.get_value()+adj.get_page_size())/78)+3)*2
        for path,b in self.tiles[start:end]:
            if getattr(b,'loading',False):continue
            b.loading=True
            job=self.pool.submit(thumb,path)
            self.jobs.append(job)
            job.add_done_callback(lambda j,b=b:GLib.idle_add(self.image,j,b))
    def image(self,j,b):
        if j in self.jobs and not j.cancelled() and not j.exception():
            self.jobs.remove(j)
            b.set_image(Gtk.Image.new_from_pixbuf(j.result()))
            b.set_always_show_image(True)
    def folder(self):
        d=Gtk.FileChooserNative.new('Wallpaper folder',self.win,Gtk.FileChooserAction.SELECT_FOLDER,'Select','Cancel')
        L.set_keyboard_mode(self.win,L.KeyboardMode.NONE)
        if d.run()==Gtk.ResponseType.ACCEPT:self.apply(folder=d.get_filename())
        d.destroy()
        L.set_keyboard_mode(self.win,L.KeyboardMode.EXCLUSIVE)
    def background(self):
        path=Path(self.s['wallpaper'])
        if path.is_file():
            old=self.wall
            self.wall=subprocess.Popen(['swaybg','-i',str(path),'-m','fill'])
            if old:GLib.timeout_add(450,lambda:old.terminate())
        elif self.wall:
            self.wall.terminate()
            self.wall=None
    def module(self,key,d):
        cfg=json.loads(a.BAR.read_text())
        order=cfg['modules-right']
        if d:
            i=order.index(key)
            j=max(1,min(len(order)-1,i+d))
            order[i],order[j]=order[j],order[i]
        elif key in order:order.remove(key)
        else:order.append(key)
        a.commit({a.BAR:json.dumps(cfg,indent=4)+'\n'})
        self.reload()
    def reload(self):
        subprocess.run(['pkill','-USR2','-u',str(os.getuid()),'-x','waybar'])
        self.page(self.title)
    def begin(self,w,e):
        if self.pending:
            GLib.source_remove(self.pending)
            self.pending=0
        self.request=None
        self.drag=(w,a.NIRI.read_text())
    def preview(self,w,key):
        if self.pending:
            if self.drag:return
            GLib.source_remove(self.pending)
        self.pending=GLib.timeout_add(70,self.flush,w,key)
    def flush(self,w,key):
        self.pending=0
        if self.drag and self.drag[0]==w:
            text=a.layout(self.drag[1],self.s|{key:w.get_value()})
            if a.NIRI.read_text()!=text:
                a.validate(text)
                a.atomic(a.NIRI,text)
        else:self.apply(**{key:w.get_value()})
    def release(self,w,e,key):
        if self.pending:
            GLib.source_remove(self.pending)
            self.pending=0
        if self.drag:
            original=self.drag[1]
            self.drag=None
            if self.s[key]==w.get_value():
                a.atomic(a.NIRI,original)
                return
            try:self.apply(**{key:w.get_value()},original=original)
            finally:
                if self.s[key]!=w.get_value() or a.layout(original,self.s)==original:
                    a.atomic(a.NIRI,original)
        else:self.apply(**{key:w.get_value()})
    def apply(self,original=None,**changes):
        if self.request:self.request.cancel()
        self.request=None
        s=self.s|changes
        if s==self.s and 'theme' not in changes:return
        if 'theme' in changes or ('wallpaper' in changes and s['theme']=='Dynamic'):
            if not s['lock']:s['accent']=''
        if changes.get('lock') and not s['accent']:
            palette=a.C/'waybar/palette.json'
            s['accent']=json.loads(palette.read_text())[a.BASE['blue']] if palette.exists() else a.BASE['blue']
        themed=bool(changes.keys() & {'theme','accent','lock'}) or ('wallpaper' in changes and s['theme']=='Dynamic')
        def prepare():
            files={a.SETTINGS:json.dumps(s,indent=2)}
            if themed:files.update(a.render(s,a.palette(s)))
            if changes.keys() & {'width','gaps','blur'}:files[a.NIRI]=a.layout(a.NIRI.read_text(),s)
            return files
        if themed:
            self.status.set_text('Preparing colors…')
            self.request=self.pool_bg.submit(prepare)
            self.request.add_done_callback(lambda j:GLib.idle_add(self.finish,j,s,changes))
        else:self.finish(None,s,changes,prepare(),original)
    def finish(self,j,s,changes,files=None,original=None):
        if j and j!=self.request:return
        try:
            if j:files=j.result()
            a.commit(files,bool(j or 'wallpaper' in changes),original)
            self.s=s
            if 'wallpaper' in changes:self.background()
            if j:
                self.paint()
                self.bus.emit_signal(None,PATH,BUS,'Palette',None)
            if not changes.keys() & {'gaps','width','blur'}:self.page(self.title)
            if j:self.status.set_text('Some apps update when reopened')
        except Exception as e:
            print(e,file=sys.stderr)
            self.status.set_text('Could not apply settings')
    def undo(self):
        self.request=None
        if a.undo():
            prev=self.s
            self.s=a.settings()
            self.paint()
            self.bus.emit_signal(None,PATH,BUS,'Palette',None)
            if prev['wallpaper']!=self.s['wallpaper']:self.background()
            if prev==self.s:self.reload()
            else:self.page(self.title)

if __name__=='__main__':
    import fcntl
    lock=open(Path(GLib.get_user_runtime_dir())/'niri-appearance.lock','a')
    try:fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
    except BlockingIOError:sys.exit(0)
    panel=Panel()
    Gtk.main()
