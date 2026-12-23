#!/usr/bin/python
"""Clock companion. Uses the Waybar anchor signal and GTK frame clock."""
import ctypes as ct
import os, subprocess, sys, json, re, signal, concurrent.futures
from pathlib import Path
from keybinds import bindings
import gi, cairo, math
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

class DragScale(Gtk.Scale):
    def do_scroll_event(self,event):
        # Let the enclosing viewport scroll without adjusting the range.
        return False

def draw_sliders(w,cr):
    cr.save()
    cr.translate(w.get_allocated_width()/2,w.get_allocated_height()/2)
    color=w.get_style_context().get_color(w.get_state_flags())
    Gdk.cairo_set_source_rgba(cr,color)
    cr.set_line_width(1.1)
    cr.set_line_cap(cairo.LINE_CAP_ROUND)
    for x,y in ((-2,-3.5),(2,0),(-2,3.5)):
        cr.move_to(-5,y);cr.line_to(x-1.2,y)
        cr.move_to(x+1.2,y);cr.line_to(5,y)
        cr.new_sub_path()
        cr.arc(x,y,1.2,0,2*math.pi)
        cr.stroke()
    cr.restore()
    return True

def button(text,fn):
    b=Gtk.Button(label=text)
    if text=='':
        icon=b.get_child()
        icon.set_text('')
        icon.connect('draw',draw_sliders)
        b.get_accessible().set_name('Desktop settings')
    b.connect('clicked',lambda *_:fn())
    b.connect('enter-notify-event',lambda w,e:w.get_window().set_cursor(Gdk.Cursor.new_from_name(w.get_display(),'pointer')))
    return b

def circle(glyph,callback,hint):
    item=button(glyph,callback)
    item.set_name('action')
    item.set_valign(Gtk.Align.CENTER)
    item.set_halign(Gtk.Align.CENTER)
    item.get_accessible().set_name(hint)
    return item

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
        self.menu_level=self.s["menu_opacity"]
        self.pool=concurrent.futures.ThreadPoolExecutor(max_workers=1)
        self.jobs=[]
        self.tiles=[]
        self.drag=None
        self.pending=0
        self.wall=None
        self.bus=Gio.bus_get_sync(Gio.BusType.SESSION,None)
        self.style=Gtk.CssProvider()
        Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(),self.style,800)
        self.paint()
        self.orb=surface('orb')
        self.press_owner=None
        hit=Gtk.EventBox()
        hit.set_visible_window(False)
        hit.set_above_child(True)
        hit.add(button('',self.toggle))
        self.orb.add(hit)
        hit.connect('realize',lambda w:w.get_window().set_cursor(Gdk.Cursor.new_from_name(w.get_display(),'pointer')))
        self.win=surface('panel')
        L.set_layer(self.win,L.Layer.OVERLAY)
        self.win.connect('key-press-event',self.key)
        self.dismiss=surface('dismiss')
        for edge in (EDGE.RIGHT,EDGE.TOP):L.set_anchor(self.dismiss,edge,True)
        for target in (hit,self.dismiss):
            target.add_events(Gdk.EventMask.BUTTON_PRESS_MASK|Gdk.EventMask.BUTTON_RELEASE_MASK)
            target.connect('button-press-event',self.press)
            target.connect('button-release-event',self.release_click)
        self.progress=0.
        self.opened=False
        self.tick=0
        self.chooser=None
        self.win.set_app_paintable(True)
        self.win.connect('draw',self.draw_panel)
        self.body=box(True)
        self.root=Gtk.Fixed()
        self.root.set_size_request(288,400)
        self.win.add(self.root)
        self.body.set_size_request(280,362)
        self.root.put(self.body,4,6)
        self.anchor=button('',self.toggle)
        self.anchor.set_name('anchor')
        self.anchor.get_accessible().set_name('Close desktop controls')
        self.root.put(self.anchor,133,375)
        self.reset=button('Reset defaults',self.reset_defaults)
        self.reset.set_name('reset')
        self.root.put(self.reset,5,375)
        self.center=144
        self.head=box()
        self.body.add(self.head)
        self.stack=Gtk.Stack()
        self.stack.set_transition_duration(155)
        self.body.pack_start(self.stack,True,True,0)
        self.status=Gtk.Label()
        self.status.set_max_width_chars(32)
        self.status.set_ellipsize(3)
        self.status.set_no_show_all(True)
        self.body.add(self.status)
        self.glass=None
        self.win.connect('destroy',lambda *_:Gtk.main_quit())
        try:
            lib=ct.CDLL(str(a.HERE.parent/'icon-fade/bell-blur.so'))
            lib.bell_init.argtypes=[ct.c_void_p]
            lib.bell_mask.argtypes=[ct.c_void_p,ct.POINTER(ct.c_int),ct.c_int]
            if lib.bell_init(hash(self.win)):
                self.glass=lib
                self.win.connect('unmap',lambda *_:lib.bell_release())
        except OSError:pass
        self.bus.signal_subscribe(None,BUS,'Customize',PATH,None,0,self.position)
        self.bus.emit_signal(None,PATH,BUS,'Locate',None)
        if a.SETTINGS.exists() and self.s['wallpaper']!=a.DEFAULT['wallpaper']:self.background()
    def draw_panel(self,w,cr):
        width,height=w.get_allocated_width(),w.get_allocated_height()
        t=self.progress
        top=round((height-28)*(1-t))
        inset=round((self.center-14)*(1-t))
        span=width-inset-round((width-self.center-14)*(1-t))
        Gtk.Widget.set_opacity(self.orb,0 if t>0 else 1)
        if self.glass:
            bounds=(inset,top,span,height-top,top,height)
            self.glass.bell_mask(hash(w),(ct.c_int*6)(*bounds),1)
        cr.set_operator(cairo.OPERATOR_CLEAR)
        cr.paint()
        cr.set_operator(cairo.OPERATOR_OVER)
        # Match control-surface.h panel_tint independently of app opacity.
        body=self.menu_level/100 if self.glass else .96
        footer=min(1.,body+.05) if self.glass else .97
        tint=cairo.LinearGradient(0,height-38,0,height-26)
        for stop,alpha in enumerate((body,footer)):
            tint.add_color_stop_rgba(stop,30/255,30/255,46/255,.585+(alpha-.585)*t)
        cr.new_path()
        for i,(x,y) in enumerate(((inset+span-14,top+14),(inset+span-14,height-14),
                                  (inset+14,height-14),(inset+14,top+14))):
            cr.arc(x,y,14,(i-1)*math.pi/2,i*math.pi/2)
        cr.close_path()
        cr.set_source(tint)
        cr.fill_preserve()
        cr.save()
        cr.clip_preserve()
        cr.set_source_rgb(69/255,71/255,90/255)
        cr.set_line_width(2)
        cr.stroke()
        cr.restore()
        def content():
            self.root.propagate_draw(self.body,cr)
            self.root.propagate_draw(self.reset,cr)
            cr.set_source_rgba(.42,.44,.55,.48)
            cr.rectangle(13,height-28,width-26,1)
            cr.fill()
        if t>=1:
            content()
        elif t>.2:
            cr.save()
            cr.rectangle(inset+3,top+3,span-6,height-top-6)
            cr.clip()
            cr.translate(0,7*(1-t))
            cr.push_group()
            content()
            cr.pop_group_to_source()
            cr.paint_with_alpha((t-.2)/.8)
            cr.restore()
        self.root.propagate_draw(self.anchor,cr)
        return True

    def animate(self,opening):
        self.opened=opening
        self.origin=self.progress
        self.start=None
        self.win.input_shape_combine_region(None if opening else cairo.Region())
        if not self.tick:
            self.tick=self.win.add_tick_callback(self.frame)

    def frame(self,w,clock):
        now=clock.get_frame_time()
        if self.start is None:self.start=now
        duration=225000 if self.opened else 175000
        t=min(1.,(now-self.start)/duration)
        eased=1-(1-t)**3 if self.opened else t*t*(3-2*t)
        self.progress=self.origin+(int(self.opened)-self.origin)*eased
        w.queue_draw()
        if t<1:return True
        self.tick=0
        if self.opened:
            self.progress=1.
            w.input_shape_combine_region(None)
        else:
            self.progress=0.
            Gtk.Widget.set_opacity(self.orb,1)
            w.hide()
        return False

    def paint(self):
        get=lambda k:dict(base='#1e1e2e',surface0='#313244',surface1='#45475a',text='#cdd6f4',blue='#89b4fa')[k]
        self.style.load_from_data(f"""
        window {{background:transparent;}}
        #orb {{background:alpha({get('base')},.82);}}
        #orb,#panel {{border-radius:14px;box-shadow:inset 0 0 0 1px {get('surface1')};}}
        * {{color:{get('text')};font: 500 12px 'SF Pro Text','JetBrainsMonoNL Nerd Font Propo';}}
        button {{border:none;box-shadow:none;background:none;min-width:24px;min-height:26px;padding:2px 6px;border-radius:13px;}}
        button:hover {{background:alpha({get('surface1')},.55);}}
        #orb button {{background:{get('surface0')};color:{get('blue')};min-height:22px;min-width:22px;margin:3px;padding:0;}}
        #orb button label {{color:{get('blue')};font:12px 'JetBrainsMonoNL Nerd Font Propo';}}
        #orb button:hover {{background:{get('surface1')};}}
        #panel stack,viewport,scrolledwindow {{background:transparent;border:0;}}
        scrollbar.vertical, scrollbar.vertical contents, scrollbar.vertical trough {{
            background:none;border:none;box-shadow:none;min-width:3px;margin:0;padding:0;
        }}
        scrollbar.vertical {{-GtkScrollbar-has-backward-stepper:false;-GtkScrollbar-has-forward-stepper:false;}}
        scrollbar.vertical button {{min-width:0;min-height:0;padding:0;margin:0;border:0;background:none;}}
        scrollbar.vertical slider {{background:alpha(#a6adc8,.52);min-width:3px;min-height:22px;
            margin:0;padding:0;border:0;box-shadow:none;border-radius:2px;}}
        scrollbar.vertical slider:disabled {{background:transparent;}}
        scrollbar.vertical slider:hover {{background:#a6adc8;}}
        #active {{box-shadow:inset 0 0 0 2px {get('blue')};}}
        scale highlight {{background:{get('blue')};}}
        #anchor {{background:#313244;min-width:22px;min-height:22px;padding:0;border-radius:50%;}}
        #anchor label {{color:#89b4fa;font:12px 'JetBrainsMonoNL Nerd Font Propo';}}
        #reset {{padding:0 8px;min-height:22px;}}
        #reset label {{color:#89b4fa;font-size:10.5px;}}
        #heading {{font:500 10.5px "SF Pro Text";color:#a6adc8;min-height:22px;}}
        #key-search {{background:alpha(#585b70,.24);color:#cdd6f4;caret-color:#89b4fa;border:0;box-shadow:none;border-radius:14px;padding:0 10px;min-height:26px;font-size:11px;}}
        #key-search image {{color:#a6adc8;}}
        #key-group {{color:#89b4fa;font:600 10.5px 'SF Pro Text';padding:7px 0 3px;}}
        #key-label {{font:500 11.5px 'SF Pro Text';}}
        #key-cap {{background:alpha(#585b70,.36);border-radius:10px;color:#cdd6f4;font:600 10.5px 'SF Pro Text';min-height:20px;padding:0 8px;}}
        #nav,#sliders {{background:transparent;border-radius:16px;}}
        #nav {{min-height:22px;padding:3px 9px 3px 3px;border-radius:14px;transition:background-color 140ms ease;}}
        #nav:hover {{background:alpha(#585b70,.28);}}
        #sliders {{padding:5px 9px 3px;}}
        #value {{font:500 10.5px "SF Pro Text";color:#bac2de;}}
        #module {{background:transparent;border-radius:14px;padding:1px 12px;min-height:26px;}}
        #module:hover {{background:alpha(#585b70,.28);}}
        #nav label {{font-weight:500;}}
        #glyph {{font:12px "JetBrainsMonoNL Nerd Font Propo";color:#cdd6f4;background:alpha(#585b70,.56);min-width:22px;min-height:22px;border-radius:50%;}}
        #chevron {{font:10px "JetBrainsMonoNL Nerd Font Propo";color:#a6adc8;}}
        #action {{background:transparent;min-height:28px;min-width:28px;padding:0;margin:0;border-radius:50%;transition:background-color 140ms ease;}}
        #action label {{font:12px 'JetBrainsMonoNL Nerd Font Propo';}}
        #action:disabled {{opacity:.48;}}
        #action:hover {{background:alpha(#585b70,.3);}}
        scale {{padding:5px 7px 7px;min-height:10px;}}
        scale trough, scale highlight {{min-height:5px;border-radius:5px;border:none;box-shadow:none;}}
        scale trough {{background:#45475a;}}
        scale highlight {{background:#89b4fa;}}
        scale slider {{background:#cdd6f4;border:0;box-shadow:none;min-width:13px;min-height:13px;margin:-4px;}}
        scale slider:hover {{background:#89b4fa;}}
        """.encode())
    def position(self,b,s,p,i,m,args):
        x,margin,width,height=args.unpack()
        if not 14<=x<=width-14:return
        left=max(4,min(width-292,x-144))
        self.center=x-left
        self.root.move(self.anchor,self.center-11,375)
        for win,left,bottom in [(self.orb,x-14,margin),(self.win,left,margin)]:
            L.set_margin(win,EDGE.LEFT,left)
            L.set_margin(win,EDGE.BOTTOM, bottom)
        self.orb.show_all()
    def press(self,widget,event):
        if event.button==1:
            self.press_owner=widget
        return True

    def release_click(self,widget,event):
        if event.button!=1:return True
        owner,self.press_owner=self.press_owner,None
        if owner is not widget:return True
        if widget is self.dismiss:
            if self.opened:self.toggle()
        elif 0<=event.x<widget.get_allocated_width() and 0<=event.y<widget.get_allocated_height():
            self.toggle()
        return True

    def key(self,w,e):
        if e.keyval==Gdk.KEY_Escape:self.toggle()
    def cancel(self):
        for job in self.jobs:job.cancel()
        self.jobs.clear()
        self.tiles.clear()
    def toggle(self):
        self.press_owner=None
        if self.chooser:return
        if self.opened:
            if self.drag:
                a.atomic(a.NIRI,self.drag[1])
                self.drag=None
            if self.pending:
                GLib.source_remove(self.pending)
                self.pending=0
            self.cancel()
            self.dismiss.hide()
            L.set_keyboard_mode(self.win,L.KeyboardMode.NONE)
            self.animate(False)
        else:
            self.present('Appearance')

    def present(self,title):
        if not self.win.get_visible() or self.title!=title:self.page(title)
        self.dismiss.show()
        L.set_keyboard_mode(self.win,L.KeyboardMode.EXCLUSIVE)
        self.win.show_all()
        self.animate(True)

    def page(self,title):
        self.cancel()
        same_page=getattr(self,"title",None)==title
        self.title=title
        self.status.hide()
        home=title=='Appearance'
        for w in self.head.get_children():w.destroy()
        if not home:self.head.add(circle('',lambda:self.page('Appearance'),'Back'))
        heading=Gtk.Label(label='Desktop' if home else title,xalign=0)
        heading.set_name('heading')
        heading.set_margin_start(9 if home else 4)
        self.head.pack_start(heading,True,True,0)
        scroll=Gtk.ScrolledWindow()
        scroll.set_overlay_scrolling(False)
        scroll.set_policy(Gtk.PolicyType.NEVER,Gtk.PolicyType.ALWAYS if title=='Keybinds' else Gtk.PolicyType.AUTOMATIC)
        content=box(True)
        content.set_spacing(9 if home else 6)
        content.set_margin_top(0 if home else 4)
        scroll.add(content)
        def link(icon,name):
            item=button('',lambda:self.page(name))
            item.set_name('nav')
            item.remove(item.get_child())
            row=box()
            row.set_spacing(10)
            symbol=Gtk.Label(label=icon)
            if icon=='':
                symbol.set_text('')
                symbol.connect_after('draw',draw_sliders)
            symbol.set_name('glyph')
            symbol.set_valign(Gtk.Align.CENTER)
            row.add(symbol)
            row.pack_start(Gtk.Label(label=name,xalign=0),True,True,0)
            arrow=Gtk.Label(label='')
            arrow.set_name('chevron')
            row.add(arrow)
            item.add(row)
            content.add(item)
        if home:
            link('','Wallpaper')
            sliders=box(True)
            sliders.set_name('sliders')
            sliders.set_spacing(3)
            content.add(sliders)
            for key,name,lo,hi,step in [('gaps','Window gaps',0,28,1),('width','Border width',.5,5,.5),('blur','Blur passes',1,5,1),('opacity','App opacity',65,100,1),('menu_opacity','Menu opacity',35,100,1)]:
                row=box()
                row.pack_start(Gtk.Label(label=name,xalign=0),True,True,0)
                suffix='%' if key in ('opacity','menu_opacity') else '' if key=='blur' else ' px'
                value=Gtk.Label(label='Auto' if self.s[key] is None else f'{self.s[key]:g}{suffix}')
                value.set_name('value')
                row.add(value)
                sliders.add(row)
                scale=DragScale(orientation=Gtk.Orientation.HORIZONTAL)
                scale.set_range(lo,hi)
                scale.set_increments(step,step*5)
                scale.set_draw_value(False)
                scale.set_round_digits(1 if key=="width" else 0)
                scale.set_value(95 if self.s[key] is None else self.s[key])
                scale.get_accessible().set_name(name)
                scale.connect('value-changed',lambda w,v=value,u=suffix:v.set_text(f'{w.get_value():g}{u}'))
                if key=='menu_opacity':
                    scale.connect('value-changed',self.menu_preview)
                    sliders.add(scale)
                    continue
                scale.connect('button-press-event',self.begin)
                scale.connect('value-changed',self.preview,key)
                scale.connect('button-release-event',self.release,key)
                sliders.add(scale)
            link('','Bar layout')
            link('','Keybinds')

        elif title=='Keybinds':
            self.show_bindings(content,scroll)

        elif title=='Wallpaper':
            folder=button('Choose folder…',self.folder)
            folder.set_name('nav')
            content.add(folder)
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
            if len(self.tiles)==1:
                grid.attach(Gtk.Box(),1,0,1,1)
            adj=scroll.get_vadjustment()
            handlers=[adj.connect(event,self.load_visible,scroll) for event in ('changed','value-changed')]
            scroll.connect('destroy',lambda *_:[adj.disconnect(h) for h in handlers if adj.handler_is_connected(h)])
            GLib.idle_add(self.load_visible,adj,scroll)
        elif title=='Bar layout':
            content.set_spacing(3)
            config=json.loads(a.BAR.read_text())
            order=config['modules-right']
            keys=[k for k in order if k in MODULES]+[k for k in MODULES if k not in order]
            for key in keys:
                row=box()

                content.add(row)
                item=button(('   ' if key in order else '   ')+MODULES[key],lambda k=key:self.module(k,0))
                item.get_child().set_xalign(0)
                item.set_name('module')
                row.pack_start(item,True,True,0)
                if key in order:
                    for d in (-1,1):
                        row.add(circle('' if d<0 else '',lambda k=key,d=d:self.module(k,d),'Move left' if d<0 else 'Move right'))
        old=self.stack.get_children()
        scroll.show_all()
        self.stack.add(scroll)
        self.stack.set_transition_type(Gtk.StackTransitionType.NONE if not self.opened else Gtk.StackTransitionType.CROSSFADE if same_page else Gtk.StackTransitionType.SLIDE_RIGHT if home else Gtk.StackTransitionType.SLIDE_LEFT)
        self.stack.set_visible_child(scroll)
        self.head.show_all()
        GLib.timeout_add(185,lambda:self.cleanup(old))
    def show_bindings(self,content,scroll):
        search=Gtk.SearchEntry()
        search.set_name('key-search')
        search.set_placeholder_text('Search')
        search.set_width_chars(19)
        search.set_max_width_chars(19)
        search.set_margin_end(0)
        self.head.add(search)
        content.set_margin_start(9)
        content.set_margin_end(6)
        content.set_spacing(3)
        groups={}
        try:
            for group,label,keys,chord,action in bindings(a.NIRI):
                groups.setdefault(group,[]).append((label,keys,chord,action))
        except OSError:
            content.add(Gtk.Label(label='Could not read Niri shortcuts'))
            return
        sections=[]
        for group,entries in groups.items():
            heading=Gtk.Label(label=group,xalign=0)
            heading.set_name('key-group')
            content.add(heading)
            rows=[]
            for label,keys,chord,action in entries:
                row=box()
                row.set_spacing(8)
                row.set_size_request(-1,26)
                name=Gtk.Label(label=label,xalign=0)
                name.set_name('key-label')
                name.set_line_wrap(True)
                name.set_max_width_chars(17)
                cap=Gtk.Label(label=keys)
                cap.set_name('key-cap')
                cap.set_valign(Gtk.Align.CENTER)
                row.pack_start(name,True,True,0)
                row.add(cap)
                content.add(row)
                rows.append((row,' '.join((group,label,keys,chord,action)).casefold()))
            sections.append((heading,rows))
        empty=Gtk.Label(label='No matching shortcuts' if sections else 'No shortcuts found')
        empty.set_name('heading')
        content.add(empty)
        empty.set_no_show_all(True)
        empty.set_visible(not sections)
        def filter_rows(entry):
            words=entry.get_text().casefold().replace('+',' ').split()
            found=False
            for heading,rows in sections:
                visible=False
                for row,text in rows:
                    show=all(word in text for word in words)
                    row.set_visible(show)
                    visible|=show
                heading.set_visible(visible)
                found|=visible
            empty.set_visible(not found)
            scroll.get_vadjustment().set_value(0)
        search.connect('changed',filter_rows)
        search.connect('map',lambda entry:entry.grab_focus())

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
        if j not in self.jobs:return
        self.jobs.remove(j)
        if not j.cancelled() and not j.exception():
            b.set_image(Gtk.Image.new_from_pixbuf(j.result()))
            b.set_always_show_image(True)
    def folder(self):
        self.press_owner=None
        if self.chooser:return
        self.cancel()
        self.dismiss.hide()
        L.set_keyboard_mode(self.win,L.KeyboardMode.NONE)
        Gtk.Widget.set_opacity(self.orb,1)
        self.win.hide()
        self.progress=0.
        self.opened=False
        dialog=Gtk.FileChooserNative.new('Wallpaper folder',None,Gtk.FileChooserAction.SELECT_FOLDER,'Select','Cancel')
        self.chooser=dialog
        folder=Path(self.s['folder']).expanduser()
        dialog.set_current_folder(str(folder if folder.is_dir() else a.HOME/'Pictures'))
        dialog.connect('response',self.folder_response)
        dialog.show()

    def folder_response(self,dialog,response):
        folder=dialog.get_filename() if response==Gtk.ResponseType.ACCEPT else None
        dialog.destroy()
        self.chooser=None
        if folder and Path(folder).is_dir() and folder!=self.s['folder']:
            self.apply(folder=folder)
        self.present('Wallpaper')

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
            if i==j:return
            order[i],order[j]=order[j],order[i]
        elif key in order:order.remove(key)
        else:order.append(key)
        a.commit({a.BAR:json.dumps(cfg,indent=4)+'\n'},transition=True)
        self.reload()
    def reload(self):
        if getattr(self,'reload_id',0):GLib.source_remove(self.reload_id)
        def reload_bar():
            self.reload_id=0
            subprocess.Popen(['pkill','-USR2','-u',str(os.getuid()),'-x','waybar'])
            return False
        self.reload_id=GLib.timeout_add(45,reload_bar)
        self.page(self.title)
    def menu_preview(self,w):
        self.menu_level=round(w.get_value())
        self.win.queue_draw()
        if getattr(self,'menu_timer',0):GLib.source_remove(self.menu_timer)
        self.menu_timer=GLib.timeout_add(160,self.save_menu)
    def save_menu(self):
        self.menu_timer=0
        self.apply(menu_opacity=self.menu_level)
        self.sync_menu()
        return False
    def sync_menu(self):
        self.menu_level=self.s['menu_opacity']
        self.win.queue_draw()
        self.bus.emit_signal(None,PATH,BUS,'Palette',None)
    def begin(self,w,e):
        if self.pending:
            GLib.source_remove(self.pending)
            self.pending=0
        self.drag=(w,a.NIRI.read_text())
    def preview(self,w,key):
        if self.pending:
            if self.drag:return
            GLib.source_remove(self.pending)
        self.pending=GLib.timeout_add(32 if self.drag else 95,self.flush,w,key)
    def flush(self,w,key):
        self.pending=0
        if self.drag and self.drag[0]==w:
            text=a.layout(self.drag[1],self.s|{key:w.get_value()})
            if a.NIRI.read_text()!=text:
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
        s=self.s|changes
        if s==self.s:return
        files={a.SETTINGS:json.dumps(s,indent=2)}
        if changes.keys() & {'width','gaps','blur','opacity'}:
            files[a.NIRI]=a.layout(a.NIRI.read_text(),s)
        try:
            a.commit(files,'wallpaper' in changes or original is None and a.NIRI in files,original)
            self.s=s
            if 'wallpaper' in changes:self.background()
            if 'wallpaper' in changes:self.page(self.title)
        except Exception as e:
            print(e,file=sys.stderr)
            self.status.set_text('Could not apply settings')
            self.status.show()
    def reset_defaults(self):
        if getattr(self,'menu_timer',0):
            GLib.source_remove(self.menu_timer)
            self.menu_timer=0
        if self.pending:
            GLib.source_remove(self.pending)
            self.pending=0
        updated=self.s | {k:a.DEFAULT[k] for k in ('width','blur','gaps','opacity','menu_opacity')}
        cfg=json.loads(a.BAR.read_text())
        order=cfg['modules-right']
        default=['cffi/icon-fade',*MODULES]
        default.extend(k for k in order if k not in default)
        files={a.SETTINGS:json.dumps(updated,indent=2),
               a.NIRI:a.layout(a.NIRI.read_text(),updated)}
        if order!=default:
            cfg['modules-right']=default
            files[a.BAR]=json.dumps(cfg,indent=4)+'\n'
        a.commit(files,transition=True)
        self.s=updated
        self.sync_menu()
        if a.BAR in files:self.reload()
        else:self.page(self.title)

if __name__=='__main__':
    import fcntl
    lock=open(Path(GLib.get_user_runtime_dir())/'niri-appearance.lock','a')
    try:fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
    except BlockingIOError:sys.exit(0)
    panel=Panel()
    Gtk.main()
