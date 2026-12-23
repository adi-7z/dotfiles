#!/usr/bin/python
"""Session notification agent and Waybar-anchored GTK renderer."""
import os, time, sqlite3, re, html, math, signal
from pathlib import Path
import gi, cairo, ctypes as ct
gi.require_version('Gtk','3.0')
gi.require_version('GtkLayerShell','0.1')
gi.require_version("PangoCairo","1.0")
from gi.repository import GLibUnix
from gi.repository import Gio, GLib, Gtk, Gdk, GdkPixbuf, GtkLayerShell as Layer, Pango, PangoCairo

NAME='org.freedesktop.Notifications'
PATH='/org/freedesktop/Notifications'
ANCHOR='org.waybar.Bell'
XML=f"""<node><interface name="{NAME}">
<method name="GetCapabilities"><arg type="as" direction="out"/></method>
<method name="GetServerInformation">{'<arg type="s" direction="out"/>'*4}</method>
<method name="Notify">{''.join(f'<arg type="{t}" direction="in"/>' for t in ('s','u','s','s','s','as','a{sv}','i'))}<arg type="u" direction="out"/></method>
<method name="CloseNotification"><arg type="u" direction="in"/></method>
<signal name="NotificationClosed"><arg type="u"/><arg type="u"/></signal>
<signal name="ActionInvoked"><arg type="u"/><arg type="s"/></signal>
</interface></node>"""
now=time.monotonic
def image_data(hints,icon):
    raw=hints.get('image-data') or hints.get('image_data') or hints.get('icon_data')
    try:
        if raw:
            w,h,stride,alpha,bits,ch,data=raw
            if not (0<w<=4096 and 0<h<=4096 and bits==8 and ch==3+int(alpha)
                    and stride>=w*ch and len(data)>=stride*(h-1)+w*ch):return
            pix=GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(bytes(data)),GdkPixbuf.Colorspace.RGB,alpha,8,w,h,stride)
            pix=pix.scale_simple(88,88,GdkPixbuf.InterpType.BILINEAR)
        elif icon.startswith(('/','file:')):
            path=Gio.File.new_for_commandline_arg(icon).get_path()
            if not path or not os.path.isfile(path):return
            pix=GdkPixbuf.Pixbuf.new_from_file_at_scale(path,88,88,True)
        else:return
        return pix.save_to_bufferv('png',[],[])[1]
    except (ValueError,GLib.Error,TypeError,OverflowError):return

class Center:
    def __init__(self):
        os.umask(0o077)
        root=Path(GLib.get_user_data_dir())/'waybar-notifications'
        root.mkdir(mode=0o700,parents=True,exist_ok=True)
        self.db=sqlite3.connect(root/'history.sqlite')
        self.db.execute('pragma secure_delete=ON')
        self.db.execute('create table if not exists alerts(id integer primary key autoincrement,app,title,body,icon,image,stamp,unread)')
        self.db.execute('create index if not exists recent on alerts(stamp desc,id desc)')
        self.db.execute('create index if not exists unseen on alerts(unread)')
        self.db.execute('create table if not exists sources(id integer primary key,desktop text)')
        self.db.execute('create trigger if not exists drop_source after delete on alerts begin delete from sources where id=old.id; end')
        self.live={}
        self.preview=[]
        self.history=self.hover=False
        self.rows=[]
        self.scroll=self.scroll_goal=0
        self.timer=self.tick=0
        self.fade_key=self.fade_mask=None
        self.clear_frame=self.last_frame=None
        self.clear_progress=1.
        self.button_alpha=self.button_goal=0.
        self.ghosts=[]
        self.offsets={}
        self.slide=1.
        self.hits=[]
        self.over=None
        self.state=(0.,0.,0.)
        self.goal=self.state
        self.anchor=None
        self.bus=Gio.bus_get_sync(Gio.BusType.SESSION,None)
        self.node=Gio.DBusNodeInfo.new_for_xml(XML)
        self.bus.register_object(PATH,self.node.interfaces[0],self.method,None,None)
        self.bus.signal_subscribe('org.freedesktop.DBus','org.freedesktop.DBus','NameOwnerChanged',None,None,0,self.lost)
        self.bus.signal_subscribe(None,ANCHOR,'Position','/org/waybar/Bell',None,0,self.position)
        self.bus.signal_subscribe(None,ANCHOR,'Palette','/org/waybar/Bell',None,0,self.palette_changed)
        self.palette_changed()
        self.ui()
        self.reload()
        self.bus.emit_signal(None,'/org/waybar/Bell',ANCHOR,'Locate',None)
        self.owner=Gio.bus_own_name_on_connection(self.bus,NAME,Gio.BusNameOwnerFlags.DO_NOT_QUEUE,None,lambda *_:Gtk.main_quit())
    def lost(self,b,s,p,i,m,args):
        name,old,new=args.unpack()
        if new or not name.startswith(':'):return
        changed=False
        for key,item in list(self.live.items()):
            if item['owner']==name:
                item['actions']={}
                if not item['end']:item['end']=now()+30
                changed=True
        if changed:self.refresh()
    def method(self,b,sender,path,iface,method,args,call):
        try:
            if method=='GetCapabilities':
                result=GLib.Variant('(as)',(['body','actions','icon-static','persistence'],))
            elif method=='GetServerInformation':
                result=GLib.Variant('(ssss)',('Waybar Notifications','Local','1.0','1.2'))
            elif method=='CloseNotification':
                key=args.unpack()[0]
                if self.live.get(key,{}).get('owner')==sender:self.close(key,3)
                result=None
            else:
                # Keep image bytes out of recursive GVariant unpacking.
                vals=[args.get_child_value(i).unpack() for i in (0,1,2,3,4,5,7)]
                d=args.get_child_value(6)
                hints={}
                for k in ('urgency','resident','image-path','image_path','desktop-entry','image-data','image_data','icon_data'):
                    v=d.lookup_value(k,None)
                    if v is None:continue
                    if v.get_type_string()=='(iiibiiay)':
                        hints[k]=[v.get_child_value(i).unpack() for i in range(6)]+[v.get_child_value(6).get_data_as_bytes().get_data()]
                    elif v.get_type_string() in ('s','b','y'):hints[k]=v.unpack()
                result=GLib.Variant('(u)',(self.notify(sender,*vals,hints),))
            call.return_value(result)
        except Exception as e:
            import traceback
            traceback.print_exc()
            call.return_dbus_error(NAME+'.Error',str(e))
    def notify(self,sender,app,key,icon,title,body,actions,timeout,hints):
        if self.live.get(key,{}).get('owner')!=sender:key=None
        icon=hints.get('image-path') or hints.get('image_path') or icon or hints.get('desktop-entry','')
        if not isinstance(icon,str):icon=''
        image=image_data(hints,icon)
        body=html.unescape(re.sub(r'</?(?:b|i|u|a|img)(?:\s[^>]*)?>','',body,flags=re.I))
        with self.db:
            key=self.db.execute('insert or replace into alerts values(?,?,?,?,?,?,?,?)',
                (key,app,title,body,icon,image,time.time(),int(not self.history))).lastrowid
            entry=hints.get('desktop-entry','')
            self.db.execute('insert or replace into sources values(?,?)',(key,entry if isinstance(entry,str) else ''))
        duration={0:5,1:7,2:10}.get(hints.get('urgency'),7)
        if app.lower()=='blueman' and 'Pairing request' in body:timeout=45000
        self.live[key]=dict(owner=sender,actions=dict(zip(actions[::2],actions[1::2])),
            resident=hints.get('resident',False),end=now()+timeout/1000 if timeout>0 else 0,
            remaining=duration,started=now())
        if key in self.preview:self.preview.remove(key)
        if not self.history:self.preview.insert(0,key)
        elif not self.live[key]['end'] and not actions:self.live[key]['end']=now()+duration
        self.refresh()
        return key
    def close(self,key,reason,update=True,delete=True):
        if key in self.preview:self.preview.remove(key)
        if self.live.pop(key,None):
            self.bus.emit_signal(None,PATH,NAME,'NotificationClosed',GLib.Variant('(uu)',(key,reason)))
        if reason==2 and delete:
            with self.db:self.db.execute('delete from alerts where id=?',(key,))
        if update:self.refresh()
    def open_card(self,key):
        item=self.live.get(key)
        if item and 'default' in item['actions'] and (not item['end'] or now()<item['end']):
            self.bus.emit_signal(None,PATH,NAME,'ActionInvoked',GLib.Variant('(us)',(key,'default')))
        else:
            row=self.db.execute('select app,desktop from alerts left join sources using(id) where id=?',(key,)).fetchone()
            if not row:return
            self.open_source(*row)
        self.dismiss(key)
        if self.history:self.toggle()
    @staticmethod
    def open_source(app,desktop):
        import json,subprocess
        # Only activate installed apps or existing windows. Never execute notification text.
        def ident(value):return (value or '').casefold().removesuffix('.desktop')
        target=ident(desktop)
        name=ident(app)
        infos=[a for a in Gio.AppInfo.get_all() if a.get_id() and not a.get_nodisplay()]
        info=next((a for a in infos if target and ident(a.get_id())==target),None)
        if not info:
            info=next((a for a in infos if name and name in (ident(a.get_name()),ident(a.get_id()))),None)
        ids={target,name}
        if info:
            ids.add(ident(info.get_id()))
            ids.add(ident(info.get_startup_wm_class()))
        ids.discard('')
        try:
            windows=json.loads(subprocess.check_output(['niri','msg','-j','windows'],timeout=.25))
            matches=[w for w in windows if ident(w.get('app_id')) in ids]
            if matches:
                window=next((w for w in matches if w.get('is_focused')),matches[0])
                subprocess.Popen(['niri','msg','action','focus-window','--id',str(window['id'])])
                return
        except (OSError,subprocess.SubprocessError,ValueError):pass
        if info:
            try:info.launch([],Gdk.Display.get_default().get_app_launch_context())
            except GLib.Error:pass
    def invoke(self,key,action):
        item=self.live.get(key)
        if not item or action not in item['actions']:return
        if item['end'] and now()>=item['end']:return self.close(key,1)
        self.bus.emit_signal(None,PATH,NAME,'ActionInvoked',GLib.Variant('(us)',(key,action)))
        if not item['resident']:self.dismiss(key)
    def schedule(self):
        if self.timer:GLib.source_remove(self.timer)
        self.timer=0
        deadlines=[v['end'] for v in self.live.values() if v['end']]
        if not self.hover:
            deadlines.extend(self.live[k]['started']+self.live[k]['remaining'] for k in self.preview)
        if deadlines:self.timer=GLib.timeout_add(max(1,math.ceil((min(deadlines)-now())*1000)),self.expire)
    def expire(self):
        self.timer=0
        for k,v in list(self.live.items()):
            if v['end'] and now()>=v['end']:self.close(k,1,False)
            elif k in self.preview and not self.hover and now()-v['started']>=v['remaining']:
                self.preview.remove(k)
                if not v['actions'] and not v['end']:self.close(k,1,False)
        self.refresh()
        return False
    def pause(self,value):
        if self.hover==value:return
        self.hover=value
        for k in self.preview:
            v=self.live[k]
            if value:v['remaining']-=now()-v['started']
            else:v['started']=now()
        self.refresh()
    def palette_changed(self,*args):
        import json,appearance
        self.menu_alpha=appearance.settings()['menu_opacity']/100
        try:self.palette=json.loads((Path(__file__).resolve().parents[1]/'palette.json').read_text())
        except (OSError,ValueError):self.palette={}
        if hasattr(self,'win'):self.win.queue_draw()
    def ui(self):
        w=self.win=Gtk.Window()
        w.set_app_paintable(True)
        w.set_visual(w.get_screen().get_rgba_visual())
        Layer.init_for_window(w)
        Layer.set_namespace(w,'bar-notifications')
        self.glass=None
        self.mask=None
        try:
            lib=ct.CDLL(str(Path(__file__).resolve().parents[1]/'icon-fade/bell-blur.so'))
            lib.bell_init.argtypes=[ct.c_void_p]
            lib.bell_mask.argtypes=[ct.c_void_p,ct.POINTER(ct.c_int),ct.c_int]
            lib.bell_mask.restype=lib.bell_release.restype=None
            if lib.bell_init(hash(w)):
                self.glass=lib
                w.connect('unmap',self.release_glass)
        except OSError:
            pass
        Layer.set_layer(w,Layer.Layer.TOP)
        Layer.set_exclusive_zone(w,-1)
        for edge in (Layer.Edge.BOTTOM,Layer.Edge.LEFT):Layer.set_anchor(w,edge,True)
        w.add_events(Gdk.EventMask.BUTTON_PRESS_MASK|Gdk.EventMask.POINTER_MOTION_MASK|
            Gdk.EventMask.LEAVE_NOTIFY_MASK|Gdk.EventMask.ENTER_NOTIFY_MASK|
            Gdk.EventMask.SCROLL_MASK|Gdk.EventMask.SMOOTH_SCROLL_MASK)
        w.connect('draw',self.draw)
        self.bell_pressed=False
        w.add_events(Gdk.EventMask.BUTTON_RELEASE_MASK)
        w.connect('button-press-event',self.click)
        w.connect('button-release-event',self.release)
        w.connect('motion-notify-event',self.motion)
        w.connect('enter-notify-event',self.motion)
        w.connect('leave-notify-event',self.leave)
        w.connect('scroll-event',self.wheel)
        w.connect('key-press-event',lambda w,e:self.toggle() if e.keyval==Gdk.KEY_Escape and self.history else False)
        self.hand=Gdk.Cursor.new_from_name(w.get_display(),'pointer')
        self.leave_id=0
        self.cx=172
        self.limit=470
    def release_glass(self,*_):
        self.mask=None
        self.glass.bell_release()
    def position(self,b,s,p,i,m,args):
        x,margin,width,height=args.unpack()
        if width<360 or x<14 or x>width-14:return
        if self.anchor==(x,margin,width,height):return
        self.anchor=(x,margin,width,height)
        self.place()
        self.win.queue_draw()
    def place(self):
        if not self.anchor:return
        x,bottom,width,height=self.anchor
        self.limit=min(488,int(height*.65)//4*4)
        left=max(0,min(x-172,width-344))
        self.cx=x-left
        w=self.win
        Layer.set_margin(w,Layer.Edge.LEFT,left)
        Layer.set_margin(w,Layer.Edge.BOTTOM,bottom)
        w.set_size_request(344,self.limit+44)
        if not w.get_visible():
            w.realize()
            w.input_shape_combine_region(cairo.Region())
            w.show_all()
    def reset_motion(self):
        self.ghosts.clear()
        self.offsets.clear()
        self.slide=1.
    def toggle(self):
        self.reset_motion()
        self.fade_key=self.fade_mask=None
        self.clear_frame=self.last_frame=None
        self.clear_progress=1.
        self.history=not self.history
        for key in self.preview[:]:
            item=self.live[key]
            if not item['end'] and not item['actions']:self.close(key,1,False)
        self.preview.clear()
        self.hover=False
        self.scroll=self.scroll_goal=0
        if self.history:
            with self.db:self.db.execute('update alerts set unread=0 where unread=1')
            self.shield=Gtk.Window()
            w=self.shield
            Layer.init_for_window(w)
            Layer.set_namespace(w,'bell-dismiss')
            Layer.set_layer(w,Layer.Layer.TOP)
            Layer.set_exclusive_zone(w,-1)
            for e in (Layer.Edge.TOP,Layer.Edge.BOTTOM,Layer.Edge.LEFT,Layer.Edge.RIGHT):Layer.set_anchor(w,e,True)
            w.set_app_paintable(True)
            w.set_visual(w.get_screen().get_rgba_visual())
            w.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
            w.add_events(Gdk.EventMask.BUTTON_RELEASE_MASK)
            self.outside_button=None
            w.connect('button-press-event',self.outside_press)
            w.connect('button-release-event',self.outside_release)
            w.show_all()
            Layer.set_layer(self.win,Layer.Layer.OVERLAY)
            Layer.set_keyboard_mode(self.win,Layer.KeyboardMode.EXCLUSIVE)
        else:
            self.shield.destroy()
            Layer.set_keyboard_mode(self.win,Layer.KeyboardMode.NONE)
            Layer.set_layer(self.win,Layer.Layer.TOP)
        self.refresh()
        return True
    def reload(self):
        self.row_cache={}
        self.unread=bool(self.db.execute('select 1 from alerts where unread=1 limit 1').fetchone())
        self.count=self.db.execute('select count(*) from alerts').fetchone()[0] if self.history else len(self.preview)
        self.scroll=max(0,min(self.scroll,max(0,self.count*88-self.limit)))
        self.scroll_goal=min(self.scroll_goal,max(0,self.count*88-self.limit))
        self.load_visible()
    def load_visible(self):
        self.first=int(self.scroll//88)
        if self.history:
            keys=[r[0] for r in self.db.execute('select id from alerts order by stamp desc,id desc limit 8 offset ?',(self.first,))]
        else:
            keys=self.preview[self.first:self.first+8]
        self.rows=[]
        for k in keys:
            if k in self.row_cache:
                self.rows.append(self.row_cache[k])
                continue
            row=self.db.execute('select * from alerts where id=?',(k,)).fetchone()
            if not row:continue
            key,app,title,body,icon,data,stamp,_=row
            pix=None
            try:
                if app.casefold()=='blueman' and icon=='battery' and 'buds' in title.casefold():
                    pix='earbuds'
                elif data:
                    pix=GdkPixbuf.Pixbuf.new_from_stream_at_scale(Gio.MemoryInputStream.new_from_bytes(GLib.Bytes.new(data)),64,64,True,None)
                elif icon and not icon.startswith(('/','file:')):
                    pix=Gtk.IconTheme.get_default().load_icon(icon,64,Gtk.IconLookupFlags.FORCE_SIZE)
            except GLib.Error:pass
            self.rows.append((key,app,title,body,pix,time.strftime('%I:%M %p',time.localtime(stamp)).lstrip('0')))
            self.row_cache[k]=self.rows[-1]
        if len(self.row_cache)>32:self.row_cache={row[0]:row for row in self.rows}
    def refresh(self):
        self.schedule()
        if not self.history and not self.hover:self.scroll=self.scroll_goal=0
        if not self.preview and not self.history:self.hover=False
        if self.history or self.preview or not self.rows:self.reload()
        else:self.unread=bool(self.db.execute('select 1 from alerts where unread=1 limit 1').fetchone())
        spread=self.history or self.hover
        height=min(self.limit,self.count*88) if spread else 88
        if self.history and not self.count:height=62
        if not self.history and not self.preview:height=self.state[2]
        target=(float(self.history or bool(self.preview)),float(spread),float(height))
        button_goal=float(self.history and self.count>0)
        if button_goal!=self.button_goal:
            self.button_from=self.button_alpha
            self.button_goal=button_goal
            self.button_start=now()
            if not self.tick:self.tick=self.win.add_tick_callback(self.animate)
        if target!=self.goal:
            self.origin=self.state
            self.goal=target
            self.since=now()
            if not self.tick:self.tick=self.win.add_tick_callback(self.animate)
        self.win.queue_draw()
    def dismiss(self,key):
        # Delete immediately. Keep only visible outgoing pixels' source data
        # for a brief fade while surviving rows settle into their new slots.
        if key is None:
            # Retain one rendered frame so the list cannot reflow or lose its
            # scroll mask during the fade. Remove only entries present now.
            self.reset_motion()
            self.clear_frame=self.last_frame
            self.clear_start=now()
            self.clear_progress=0.
            for k in list(self.live):self.close(k,2,False,False)
            with self.db:self.db.execute('delete from alerts')
            self.refresh()
            return
        old={}
        for j,row in enumerate(self.rows):
            if j and not (self.history or self.hover):break
            k=row[0]
            pos=self.scroll%88-88*j+self.offsets.get(k,0)*(1-self.slide)
            if k==key:
                self.ghosts.append((row,pos,self.live.get(k,{}).get('actions',{}),now()))
            else:old[k]=pos
        previous=self.scroll
        self.close(key,2)
        self.offsets={}
        if self.history or self.preview:
            for j,row in enumerate(self.rows):
                k=row[0]
                target=self.scroll%88-88*j
                self.offsets[k]=old.get(k,target+previous-self.scroll-(88 if j else 0))-target
        self.slide=0.
        self.slide_start=now()
        if not self.tick:self.tick=self.win.add_tick_callback(self.animate)
    def animate(self,w,clock):
        if self.scroll!=self.scroll_goal:
            stamp=clock.get_frame_time()
            dt=max(0,min(.05,(stamp-self.scroll_stamp)/1e6))
            self.scroll_stamp=stamp
            self.scroll+=(self.scroll_goal-self.scroll)*(1-math.exp(-dt/.052))
            if abs(self.scroll_goal-self.scroll)<.3:self.scroll=self.scroll_goal
            if int(self.scroll//88)!=self.first:self.load_visible()
        t=min(1,(now()-self.since)/.235)
        self.state=tuple(a+(b-a)*(1-(1-t)**3) for a,b in zip(self.origin,self.goal))
        w.queue_draw()
        if self.slide<1:
            self.slide=1-(1-max(0,min(1,(now()-self.slide_start-.045)/.18)))**3
        self.ghosts[:]=[g for g in self.ghosts if now()-g[3]<.15]
        if self.button_alpha!=self.button_goal:
            u=min(1,(now()-self.button_start)/.195)
            self.button_alpha=self.button_goal if u>=1 else self.button_from+(self.button_goal-self.button_from)*u*u*(3-2*u)
        if self.clear_progress<1:
            self.clear_progress=min(1,(now()-self.clear_start)/.34)
            if self.clear_progress>=1:self.clear_frame=None
        if self.scroll==self.scroll_goal and t>=1 and self.slide>=1 and not self.ghosts and self.clear_progress>=1 and self.button_alpha==self.button_goal:
            self.offsets.clear()
            self.tick=0
            if not self.goal[0]:self.rows=[]
            return False
        return True
    def leave(self,*_):
        self.over=None
        self.win.queue_draw()
        if self.hover and not self.leave_id:
            def done():
                self.leave_id=0
                self.pause(False)
                return False
            self.leave_id=GLib.timeout_add(95,done)
    def hit(self,e):
        for x,y,w,h,action in reversed(self.hits):
            if isinstance(action,tuple) and e.y>=self.win.get_allocated_height()-36:continue
            if x<=e.x<x+w and y<=e.y<y+h:return action
    def motion(self,w,e):
        if self.leave_id:GLib.source_remove(self.leave_id);self.leave_id=0
        if self.preview and not self.history:self.pause(True)
        action=self.hit(e)
        if action!=self.over:
            self.over=action
            w.get_window().set_cursor(self.hand if action else None)
            w.queue_draw()
    def wheel(self,w,e):
        if not (self.history or self.hover):return False
        if e.direction==Gdk.ScrollDirection.SMOOTH:dy=e.delta_y
        elif e.direction==Gdk.ScrollDirection.DOWN:dy=1
        elif e.direction==Gdk.ScrollDirection.UP:dy=-1
        else:return False
        if not dy:return True
        if self.scroll==self.scroll_goal:self.scroll_stamp=w.get_frame_clock().get_frame_time()
        self.scroll_goal=max(0,min(self.count*88-self.limit,self.scroll_goal-dy*42))
        if not self.tick and self.scroll!=self.scroll_goal:self.tick=w.add_tick_callback(self.animate)
        return True
    def outside_press(self,w,e):
        self.outside_button=e.button
        return True
    def outside_release(self,w,e):
        if self.history and w==self.shield and self.outside_button==e.button:
            self.toggle()
        return True
    def release(self,w,e):
        if e.button!=1 or not self.bell_pressed:return False
        self.bell_pressed=False
        if self.hit(e)=='bell':self.toggle()
        return True
    def click(self,w,e):
        if e.button!=1 or e.type!=Gdk.EventType.BUTTON_PRESS:return
        a=self.hit(e)
        self.bell_pressed=a=='bell'
        if self.bell_pressed:return True
        elif a=='clear':self.dismiss(None)
        elif a:
            key,op=a
            if op is None:self.dismiss(key)
            elif op=='default':self.open_card(key)
            else:self.invoke(key,op)
    def draw(self,w,c):
        c.set_operator(cairo.OPERATOR_CLEAR);c.paint();c.set_operator(cairo.OPERATOR_OVER)
        self.hits=[]
        def ink(col,a=1):
            col=self.palette.get(col,col)
            c.set_source_rgba(*[int(col[i:i+2],16)/255 for i in (0,2,4)],a)
        def shape(x,y,width,height,r):
            r=min(r,width/2,height/2)
            c.new_sub_path()
            for j,(a,b) in enumerate(((x+width-r,y+r),(x+width-r,y+height-r),(x+r,y+height-r),(x+r,y+r))):
                c.arc(a,b,r,(j-1)*math.pi/2,j*math.pi/2)
            c.close_path()
        def box(x,y,width,height,r,col,outline=False):
            shape(x+.5,y+.5,width-1,height-1,r)
            if self.glass and col in ('1e1e2e','181825'):
                tint=cairo.LinearGradient(0,y+height-38,0,y+height-26)
                level=.69 if height==28 else self.menu_alpha
                for stop,alpha in ((0,level),(1,min(1.,level+.05))):
                    if col=='181825':
                        tint.add_color_stop_rgba(stop,24/255,24/255,37/255,min(1.,level+.10))
                    else:tint.add_color_stop_rgba(stop,30/255,30/255,46/255,alpha)
                c.set_source(tint)
            else:ink(col,.98)
            c.fill_preserve()
            if outline:
                ink('45475a');c.set_line_width(1);c.stroke()
            else:c.new_path()
        layout=PangoCairo.create_layout(c)
        def label(text,x,y,width,size,col='cdd6f4',bold=False,center=False,lines=1,font='SF Pro Text'):
            desc=Pango.FontDescription.from_string(font)
            desc.set_absolute_size(size*1024)
            if bold:desc.set_weight(Pango.Weight.SEMIBOLD)
            layout.set_font_description(desc)
            layout.set_width(max(1,int(width*1024)))
            layout.set_height(-lines)
            layout.set_wrap(Pango.WrapMode.WORD_CHAR)
            layout.set_ellipsize(Pango.EllipsizeMode.END)
            layout.set_alignment(Pango.Alignment.CENTER if center else Pango.Alignment.LEFT)
            layout.set_text(' '.join(text.split()),-1)
            ink(col)
            if text=='':
                bounds=layout.get_extents()[0]
                c.move_to(x+width/2-(bounds.x+bounds.width/2)/Pango.SCALE,
                          y-(bounds.y+bounds.height/2)/Pango.SCALE)
            else:c.move_to(x,round(y-layout.get_pixel_size()[1]/2))
            PangoCairo.show_layout(c,layout)
        def button(x,y,width,height,title,action,color='89b4fa'):
            self.hits.append((x,y,width,height,action))
            box(x,y,width,height,height/2,'45475a' if self.over==action else '313244')
            if title=='×':
                mx,my=x+width/2,y+height/2
                c.save();ink(color);c.set_line_width(1.45);c.set_line_cap(cairo.LINE_CAP_ROUND)
                for sign in (-1,1):
                    c.move_to(mx-2.6,my-sign*2.6);c.line_to(mx+2.6,my+sign*2.6)
                c.stroke();c.restore()
            else:label(title,x+3,y+height/2,width-6,11,color,True,True)
        bottom=w.get_allocated_height()
        t,spread,height=self.state
        cx=self.cx
        masks=[cx-14,bottom-28,28,28,0,bottom]
        region=cairo.Region(cairo.RectangleInt(cx-14,bottom-28,28,28))
        if self.clear_frame:
            frame,old_masks=self.clear_frame
            u=min(1,self.clear_progress/.66)
            if u<.55:masks.extend(old_masks)
            c.set_source(frame)
            c.paint_with_alpha(1-u*u*(3-2*u))
        if t>.001:
            depth=min(2,max(0,self.count-1))*(1-spread)*5
            end=bottom-36
            top=end-height
            x=round((cx-14)*(1-t)+2*t)
            y=round(bottom-28+(top-bottom+28-depth)*t)
            width=round(28+312*t)
            h=max(1,round(28+(height+depth-28)*t))
            region.union(cairo.RectangleInt(x,y,width,h))
            region.union(cairo.RectangleInt(cx-14,end,28,36))
            c.save()
            if t<1:
                masks.extend((x,y,width,h,y,y+h))
                c.push_group()
                box(x,y,width,h,14,'1e1e2e',True)
                c.pop_group_to_source();c.paint_with_alpha(min(1,t*5)*(1-t**5))
            shape(x,y,width,h,14);c.clip()
            c.push_group()
            # Only the exposed caps belong to the stack. Never composite
            # another card or its bottom stroke through the front glass.
            if depth>0:
                edge=round(top+2)
                c.save()
                c.rectangle(0,y,344,max(0,edge-y));c.clip()
                c.set_operator(cairo.OPERATOR_SOURCE)
                for j in range(min(2,self.count-1),0,-1):
                    cap_y=edge-round(j*5*(1-spread))
                    if cap_y>=edge:continue
                    left=2+j*10
                    span=340-20*j
                    if t==1:masks.extend((left,cap_y,span,32,cap_y,edge))
                    box(left,cap_y,span,32,14,'181825',True)
                c.restore()
            c.save();c.rectangle(0,top,344,height);c.clip()
            if not self.count and not self.ghosts and self.clear_progress>.53:
                if t==1:masks.extend((2,round(top),340,round(height),round(top),end))
                box(2,top,340,height,14,'1e1e2e',True)
                label('No notifications',2,top+height/2,340,13,'a6adc8',center=True)
            fade=spread>.01 and self.count*88-self.scroll>self.limit+.5
            lower=spread>.01 and self.scroll>.5
            if fade or lower:c.push_group()
            cards=[(row,pos,acts,max(0,1-(now()-start)/.15)) for row,pos,acts,start in self.ghosts]
            for j,row in reversed(list(enumerate(self.rows))):
                if j and spread<.01:continue
                if not self.preview and not self.history and self.ghosts:continue
                pos=self.scroll%88-88*j+self.offsets.get(row[0],0)*(1-self.slide)
                cards.append((row,pos,self.live.get(row[0],{}).get('actions',{}),None))
            for (key,app,title,body,pix,stamp),pos,actions,alpha in cards:
                yy=round(end-88+pos)
                if yy+88<top or yy>=end:continue
                if alpha is not None:
                    nhit=len(self.hits)
                    c.push_group()
                if t==1 and alpha is None:
                    masks.extend((2,yy+2,340,85,math.ceil(top)+(36 if fade else 0),end-(30 if lower else 0)))
                # Bridge the binary compositor blur boundary with solid tint.
                for seam in ([top+36] if fade else [])+([end-30] if lower else []):
                    if yy+2<seam+14 and yy+87>seam-14:
                        fill=cairo.LinearGradient(0,seam-14,0,seam+14)
                        for stop,amount in ((0,0),(.42,1),(.58,1),(1,0)):
                            fill.add_color_stop_rgba(stop,30/255,30/255,46/255,amount)
                        shape(2.5,yy+2.5,339,84,14);c.set_source(fill);c.fill()
                box(2,yy+2,340,85,14,'1e1e2e',True)
                if pix=='earbuds':
                    # Mirrored earbuds in the same blue as the Bluetooth control.
                    c.save()
                    c.translate(30,yy+31)
                    box(-16,-16,32,32,16,'89b4fa')
                    for side in (-1,1):
                        c.save();c.scale(side,1)
                        ink('1e1e2e')
                        shape(5,-5,3.5,14,1.75);c.fill()
                        shape(1,-8,9.5,9,4.25);c.fill()
                        ink('89b4fa')
                        shape(2.8,-5.5,1.6,4,0.8);c.fill()
                        c.restore()
                    c.restore()
                elif pix:
                    c.save();shape(14,yy+15,32,32,9);c.clip()
                    c.translate(14,yy+15);c.scale(32/pix.get_width(),32/pix.get_height())
                    Gdk.cairo_set_source_pixbuf(c,pix,0,0);c.paint();c.restore()
                else:
                    box(14,yy+15,32,32,16,'313244')
                    label((app or '?')[0].upper(),14,yy+31,32,15,'b4befe',True,True)
                self.hits.append((3,yy+3,338,83,(key,'default')))
                label(title or app,56,yy+21,188,13,bold=True)
                label(stamp,249,yy+21,55,10,'a6adc8',center=True)
                button(312,yy+10,22,22,'×',(key,None),'bac2de')
                opts=[(k,v) for k,v in actions.items() if k!='default']
                label(body or app,56,yy+(43 if opts else 51),272,12,'bac2de',lines=2 if opts else 3)
                if opts:
                    # Pack from the right, preserving app action order.
                    desc=Pango.FontDescription.from_string('SF Pro Text SemiBold')
                    desc.set_absolute_size(11*1024)
                    layout.set_font_description(desc);layout.set_width(-1)
                    widths=[]
                    for _,text in opts:
                        layout.set_text(text,-1)
                        widths.append(max(44,layout.get_pixel_size()[0]+22))
                    gap=min(5,80/len(opts))
                    room=278-gap*(len(opts)-1)
                    scale=min(1,room/sum(widths))
                    right=334
                    for (action,title),size in reversed(list(zip(opts,widths))):
                        size*=scale
                        button(right-size,yy+58,size,21,title,(key,action))
                        right-=size+gap
                if alpha is not None:
                    del self.hits[nhit:]
                    c.pop_group_to_source();c.paint_with_alpha(alpha*alpha)
            if fade or lower:
                c.pop_group_to_source()
                # Nested rounded clips give the fade a softer shoulder
                # at each side instead of a straight horizontal cutoff.
                content=c.get_source()
                cache_key=(top,end,fade,lower,w.get_scale_factor())
                if self.fade_key!=cache_key:
                    scale=w.get_scale_factor()
                    surface=cairo.ImageSurface(cairo.FORMAT_A8,344*scale,bottom*scale)
                    surface.set_device_scale(scale,scale)
                    painter=cairo.Context(surface)
                    painter.set_operator(cairo.OPERATOR_ADD)
                    for step in range(48):
                        u=(step+.5)/48
                        inset=min(height*.45,52*u) if fade else 0
                        tail=min(height*.4,44*u) if lower else 0
                        shape(2,top+inset,340,height-inset-tail,22)
                        painter.append_path(c.copy_path());c.new_path()
                        painter.set_source_rgba(1,1,1,6*u*(1-u)/48);painter.fill()
                    self.fade_key=cache_key
                    self.fade_mask=cairo.SurfacePattern(surface)
                mask=self.fade_mask
                c.set_source(content);c.mask(mask)
            c.restore()
            frame=c.pop_group()
            if self.history and self.count:self.last_frame=(frame,masks[6:])
            elif not self.count:self.last_frame=None
            u=max(0,min(1,(self.clear_progress-.53)/.47)) if not self.count else 1
            c.set_source(frame);c.paint_with_alpha(t*t*u*u*(3-2*u));c.restore()
        if self.button_alpha>0:
            bx=cx+22 if cx<238 else cx-98
            c.push_group()
            button(bx,bottom-26,76,24,'Clear all','clear','f38ba8')
            c.pop_group_to_source();c.paint_with_alpha(self.button_alpha)
            if self.button_goal:region.union(cairo.RectangleInt(bx,bottom-26,76,24))
            else:self.hits.pop()
        box(cx-14,bottom-28,28,28,14,'1e1e2e',True)
        box(cx-11,bottom-25,22,22,11,'45475a' if self.over=='bell' else '313244')
        label('',cx-11,bottom-14,22,12,'89b4fa' if self.unread or self.history else 'bac2de',center=True,font='JetBrainsMonoNL Nerd Font Propo')
        if self.unread:box(cx+4,bottom-24,7,7,4,'f38ba8')
        self.hits.append((cx-14,bottom-28,28,28,'bell'))
        if self.glass and self.mask!=masks:
            self.glass.bell_mask(hash(w),(ct.c_int*len(masks))(*masks),len(masks)//6)
            self.mask=masks
        w.input_shape_combine_region(region)
        return True

if __name__=='__main__':
    service=Center()
    GLibUnix.signal_add(GLib.PRIORITY_DEFAULT,signal.SIGTERM,Gtk.main_quit)
    Gtk.main()
