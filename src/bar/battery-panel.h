// Samples are owned by the open panel. No permanent polling or subprocesses.
#include <sys/sysmacros.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#define PROFILE_BUS "org.freedesktop.UPower.PowerProfiles"
#define PROFILE_PATH "/org/freedesktop/UPower/PowerProfiles"
enum { BAT_MODE=500,BAT_HEIGHT=288,BAT_ROWS=7 };
struct BatteryStats {
    BtPanel *panel;
    int refs,mode,previous,direction;
    gint64 mode_at;
    guint timer;
    GDBusProxy *profiles;
    gboolean pending,error;
    char *battery,*disk,*rc6;
    guint64 gpu_idle;
    gint64 gpu_stamp;
    char status[48],eta[64],value[BAT_ROWS][48];
    double start[BAT_ROWS],target[BAT_ROWS],rate;
    guint64 total,idle,busy;
    gint64 stamp,animation;
};
static const char *modes[]={"power-saver","balanced","performance"};
static const char *mode_icons[]={"","󰚀",""};
static const unsigned mode_colors[]={0xa6e3a1,0xf9e2af,0xfab387};
static void battery_unref(BatteryStats *s){
    if(--s->refs)return;
    g_clear_object(&s->profiles);
    g_free(s->battery);g_free(s->disk);g_free(s->rc6);g_free(s);
}
static void battery_mode(GDBusProxy *proxy,GVariant *changes,const char **invalid,BatteryStats *s){
    (void)changes;(void)invalid;
    g_autoptr(GVariant) v=g_dbus_proxy_get_cached_property(proxy,"ActiveProfile");
    int old=s->mode;
    s->mode=-1;
    if(v)for(int i=0;i<3;i++)if(g_str_equal(g_variant_get_string(v,NULL),modes[i]))s->mode=i;
    if(old!=s->mode && old>=0){
        s->previous=old;
        s->mode_at=s->panel->changed_at=g_get_monotonic_time();
    }
    s->error=FALSE;bt_animate(s->panel);
}
static void battery_ready(GObject *obj,GAsyncResult *res,gpointer data){
    (void)obj;
    BatteryStats *s=data;
    s->profiles=g_dbus_proxy_new_for_bus_finish(res,NULL);
    if(s->panel && s->profiles){
        g_signal_connect(s->profiles,"g-properties-changed",G_CALLBACK(battery_mode),s);
        battery_mode(s->profiles,NULL,NULL,s);
    }
    battery_unref(s);
}
static void battery_switched(GObject *obj,GAsyncResult *res,gpointer data){
    BatteryStats *s=data;
    g_autoptr(GVariant) reply=g_dbus_proxy_call_finish(G_DBUS_PROXY(obj),res,NULL);
    s->pending=FALSE;s->error=!reply;
    if(s->panel)bt_animate(s->panel);
    battery_unref(s);
}
static void battery_cycle(BatteryStats *s){
    if(!s->profiles || s->pending || s->mode<0)return;
    g_autoptr(GVariant) list=g_dbus_proxy_get_cached_property(s->profiles,"Profiles");
    for(int j=1;j<3;j++){
        int next=(s->mode+j)%3;
        gboolean supported=!list;
        for(gsize i=0;list && i<g_variant_n_children(list);i++){
            g_autoptr(GVariant) item=g_variant_get_child_value(list,i);
            const char *name;
            if(g_variant_lookup(item,"Profile","&s",&name)&&g_str_equal(name,modes[next]))supported=TRUE;
        }
        if(!supported)continue;
        s->pending=TRUE;s->error=FALSE;s->refs++;
        g_dbus_proxy_call(s->profiles,"org.freedesktop.DBus.Properties.Set",
            g_variant_new("(ssv)",PROFILE_BUS,"ActiveProfile",g_variant_new_string(modes[next])),
            G_DBUS_CALL_FLAGS_NONE,5000,NULL,battery_switched,s);
        return;
    }
}
static double battery_prop(const char *raw,const char *key){
    const char *p=strstr(raw,key);
    return p?g_ascii_strtod(p+strlen(key),NULL):-1.;
}
static void battery_percent(BatteryStats *s,int i,double fraction){
    s->target[i]=CLAMP(fraction,0.,1.);
    g_snprintf(s->value[i],48,"%.0f%%",100*fraction);
}
static void battery_supply(BatteryStats *s){
    g_autofree char *raw=NULL;
    g_strlcpy(s->status,"Battery",48);g_strlcpy(s->eta,"Unavailable",64);
    if(!s->battery || !g_file_get_contents(s->battery,&raw,NULL,NULL))return;
    gboolean energy=strstr(raw,"POWER_SUPPLY_ENERGY_FULL=")!=NULL;
    double full=battery_prop(raw,energy?"ENERGY_FULL=":"CHARGE_FULL=");
    double design=battery_prop(raw,energy?"ENERGY_FULL_DESIGN=":"CHARGE_FULL_DESIGN=");
    double now=battery_prop(raw,energy?"ENERGY_NOW=":"CHARGE_NOW=");
    double voltage=battery_prop(raw,"VOLTAGE_NOW=")/1e6;
    double current=battery_prop(raw,"CURRENT_NOW=")/1e6;
    double watts=battery_prop(raw,"POWER_NOW=")/1e6;
    if(watts<0 && current>=0 && voltage>0)watts=current*voltage;
    if(full>0 && design>0)battery_percent(s,0,full/design);
    int dir=strstr(raw,"STATUS=Charging")?1:strstr(raw,"STATUS=Discharging")?-1:0;
    if(dir!=s->direction)s->rate=0;
    s->direction=dir;
    double capacity=battery_prop(raw,"CAPACITY=");
    if(capacity>=0)g_snprintf(s->status,48,"%.0f%%",capacity);
    if(watts>=0){
        // A 1C reference (one full design charge per hour) scales with the pack.
        double nominal=energy?1:battery_prop(raw,"VOLTAGE_MIN_DESIGN=")/1e6;
        double reference=design*nominal/1e6;
        s->target[1]=MIN(1.,watts/(reference>0?reference:50.));
        g_snprintf(s->value[1],48,"%.1f W",watts);
    }
    if(!dir){g_strlcpy(s->eta,strstr(raw,"STATUS=Full")?"Fully charged":"Plugged in",64);return;}
    double rate=energy?watts:current>=0?current:voltage>0?watts/voltage:0;
    g_strlcpy(s->eta,dir>0?"Charging":"On battery",64);
    if(rate<=0 || now<0 || full<=0)return;
    s->rate=s->rate>0?.8*s->rate+.2*rate:rate;
    double mins=60.*(dir>0?full-now:now)/1e6/s->rate;
    if(mins<0 || mins>6000)return;
    int m=MAX(1,(int)round(mins));
    const char *suffix=dir>0?"to full":"left";
    if(m<60)g_snprintf(s->eta,64,"~%dm %s",m,suffix);
    else g_snprintf(s->eta,64,"~%dh %02dm %s",m/60,m%60,suffix);
}
static gboolean battery_sample(gpointer data){
    BatteryStats *s=data;
    if(s->panel->closing)return G_SOURCE_CONTINUE;
    gint64 now=g_get_monotonic_time();
    double progress=row_ease((now-s->animation)/150000.);
    for(int i=0;i<BAT_ROWS;i++){
        s->start[i]+=(s->target[i]-s->start[i])*progress;
        s->target[i]=0;g_strlcpy(s->value[i],"—",48);
    }
    battery_supply(s);
    FILE *fp=fopen("/proc/stat","r");
    if(fp){
        unsigned long long u,n,k,id,wait,irq,soft,steal;
        if(fscanf(fp,"cpu %llu %llu %llu %llu %llu %llu %llu %llu",&u,&n,&k,&id,&wait,&irq,&soft,&steal)==8){
            guint64 total=u+n+k+id+wait+irq+soft+steal,idle=id+wait;
            if(s->total && total>s->total && idle>=s->idle)
                battery_percent(s,2,CLAMP(1.-(double)(idle-s->idle)/(total-s->total),0.,1.));
            s->total=total;s->idle=idle;
        }
        fclose(fp);
    }
    // i915 RC6 residency measures sleep time, not individual engine load.
    if(s->rc6){
        FILE *gpu=fopen(s->rc6,"r");
        unsigned long long idle;
        if(gpu && fscanf(gpu,"%llu",&idle)==1){
            gint64 stamp=g_get_monotonic_time();
            if(s->gpu_stamp && stamp>s->gpu_stamp && idle>=s->gpu_idle)
                battery_percent(s,3,CLAMP(1.-1000.*(idle-s->gpu_idle)/(stamp-s->gpu_stamp),0.,1.));
            s->gpu_stamp=stamp;s->gpu_idle=idle;
        }
        if(gpu)fclose(gpu);
    }
    g_autofree char *mem=NULL;
    if(g_file_get_contents("/proc/meminfo",&mem,NULL,NULL)){
        double total=battery_prop(mem,"MemTotal:"),avail=battery_prop(mem,"MemAvailable:");
        if(total>0 && avail>=0)battery_percent(s,4,1-avail/total);
    }
    g_autofree char *disk=NULL;
    if(s->disk && g_file_get_contents(s->disk,&disk,NULL,NULL)){
        char *q=disk;
        guint64 busy=0;
        for(int i=0;i<10;i++)busy=g_ascii_strtoull(q,&q,10);
        if(s->stamp && now>s->stamp && busy>=s->busy)
            battery_percent(s,5,MIN(1.,1000.*(busy-s->busy)/(now-s->stamp)));
        s->busy=busy;s->stamp=now;
    }
    struct statvfs fs;
    if(!statvfs("/",&fs) && fs.f_blocks){
        double total=fs.f_blocks*(double)fs.f_frsize/1073741824.;
        s->target[6]=1.-(double)fs.f_bfree/fs.f_blocks;
        g_snprintf(s->value[6],48,"%.1f / %.0f GiB",total*s->target[6],total);
    }
    s->animation=now;
    BtPanel *p=s->panel;
    p->changed_at=now;
    int height=BAT_HEIGHT-(s->direction>0?34:0);
    if(!s->timer)p->goal=p->height=p->initial=height;
    else if(!p->closing){
        if(p->goal!=height){p->initial=p->height;p->goal=height;p->resize=now;}
        bt_animate(p);
    }
    return G_SOURCE_CONTINUE;
}
static gboolean battery_first(gpointer data){
    BatteryStats *s=data;
    battery_sample(s);
    s->timer=g_timeout_add(1000,battery_sample,s);
    return G_SOURCE_REMOVE;
}
static void battery_start(BtPanel *p){
    BatteryStats *s=p->stats=g_new0(BatteryStats,1);
    s->panel=p;s->refs=2;s->mode=-1;
    const char *base="/sys/class/power_supply";
    g_autoptr(GDir) dir=g_dir_open(base,0,NULL);
    const char *name;
    while(dir && (name=g_dir_read_name(dir))){
        g_autofree char *file=g_build_filename(base,name,"uevent",NULL),*raw=NULL;
        if(g_file_get_contents(file,&raw,NULL,NULL) && strstr(raw,"POWER_SUPPLY_TYPE=Battery") &&
            !strstr(raw,"SCOPE=Device") && !strstr(raw,"PRESENT=0")){
            s->battery=g_steal_pointer(&file);break;
        }
    }
    g_autoptr(GDir) drm=g_dir_open("/sys/class/drm",0,NULL);
    while(drm && (name=g_dir_read_name(drm))){
        if(!g_str_has_prefix(name,"card") || strchr(name,'-'))continue;
        g_autofree char *enable=g_build_filename("/sys/class/drm",name,"gt/gt0/rc6_enable",NULL),*flag=NULL;
        if(g_file_get_contents(enable,&flag,NULL,NULL) && atoi(flag)>0){
            s->rc6=g_build_filename("/sys/class/drm",name,"gt/gt0/rc6_residency_ms",NULL);
            break;
        }
    }
    struct stat st;
    if(!stat("/",&st)){
        g_autofree char *dev=g_strdup_printf("/sys/dev/block/%u:%u",major(st.st_dev),minor(st.st_dev));
        g_autofree char *part=g_build_filename(dev,"partition",NULL);
        s->disk=g_build_filename(dev,g_file_test(part,G_FILE_TEST_EXISTS)?"../stat":"stat",NULL);
    }
    g_dbus_proxy_new_for_bus(G_BUS_TYPE_SYSTEM,G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START,NULL,
        PROFILE_BUS,PROFILE_PATH,PROFILE_BUS,NULL,battery_ready,s);
    battery_sample(s);
    s->timer=g_timeout_add(240,battery_first,s);
}
static void battery_end(BtPanel *p){
    BatteryStats *s=p->stats;
    if(s->profiles)g_signal_handlers_disconnect_by_data(s->profiles,s);
    g_source_remove(s->timer);s->panel=NULL;p->stats=NULL;battery_unref(s);
}
static int battery_text_width(PangoLayout *l,const char *text){
    card_font(l,BT_SMALL);pango_layout_set_width(l,-1);pango_layout_set_text(l,text,-1);
    PangoRectangle ink;pango_layout_get_pixel_extents(l,&ink,NULL);return ink.width;
}
static void battery_body(BtPanel *p,cairo_t *cr,int h){
    BatteryStats *s=p->stats;
    int w=p->layer.width;
    g_autoptr(PangoLayout) l=pango_cairo_create_layout(cr);
    gboolean charging=s->direction>0;
    char title[80];
    if(charging && s->value[1][0]!=0 && strcmp(s->value[1],"—"))
        g_snprintf(title,sizeof title,"%s  ·  %s",s->status,s->value[1]);
    else g_strlcpy(title,s->status,sizeof title);
    int eta_width=battery_text_width(l,s->eta);
    bt_label(cr,l,BT_TEXT,title,BT_INSET,17,w-2*BT_INSET-eta_width-6,BT_WHITE,TRUE);
    bt_label(cr,l,BT_SMALL,s->eta,w-BT_INSET-eta_width,17,eta_width+3,BT_DIM,TRUE);
    const char *names[]={"Battery health",s->direction>0?"Charging power":"Power draw","CPU","GPU awake","RAM","Disk activity","Root storage"};
    const unsigned colors[]={0xa6e3a1,0xf9e2af,0xfab387,0xf5c2e7,0xcba6f7,0x89b4fa,0x94e2d5};
    double progress=row_ease((g_get_monotonic_time()-s->animation)/150000.);
    cairo_save(cr);cairo_rectangle(cr,0,0,w,h-BT_FOOT);cairo_clip(cr);
    for(int i=0;i<BAT_ROWS;i++){
        if(charging && i==1)continue;
        int y=43+34*i-(i?14:0)-(charging && i?34:0);
        double fraction=s->start[i]+(s->target[i]-s->start[i])*progress;
        bt_label(cr,l,BT_SMALL,names[i],BT_INSET,y,w/2-12,BT_DIM,TRUE);
        int tw=battery_text_width(l,s->value[i]);
        bt_label(cr,l,BT_SMALL,s->value[i],w-BT_INSET-tw,y,tw+2,i?BT_WHITE:colors[0],TRUE);
        if(!i)continue;
        double span=w-2*BT_INSET;
        bt_box(cr,BT_INSET,y+11,span,6,3,0x45475a);
        if(fraction>0){
            cairo_save(cr);find_round(cr,BT_INSET,y+11,span,6,3);cairo_clip(cr);
            bt_box(cr,BT_INSET,y+11,span*fraction,6,MIN(3.,span*fraction/2),colors[i]);
            cairo_restore(cr);
        }
    }
    cairo_restore(cr);
    bt_rule(cr,w,h-BT_FOOT);
    int y=h-BT_FOOT/2;
    int cx=w-BT_EDGE-11;
    bt_box(cr,cx-11,y-11,22,22,11,0x313244);
    if(s->mode>=0 && !s->pending)bt_hit_add(p,cr,BAT_MODE,NULL,cx-13,y-13,26,26);
    if(s->mode<0 || s->error){
        bt_label(cr,l,BT_ICON,s->error?"":"−",cx,y,20,s->error?BT_PINK:BT_DIM,FALSE);
        return;
    }
    double t=row_ease((g_get_monotonic_time()-s->mode_at)/150000.);
    for(int pass=0;pass<2;pass++){
        double alpha=pass?t:1-t;
        if(alpha<=0)continue;
        int mode=pass?s->mode:s->previous;
        if(alpha<1)cairo_push_group(cr);
        bt_label(cr,l,"JetBrainsMonoNL Nerd Font Propo 14.4px",mode_icons[mode],cx,y,20,mode_colors[mode],FALSE);
        if(alpha<1){cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,alpha);}
    }
}
