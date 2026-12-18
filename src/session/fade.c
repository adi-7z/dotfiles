#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <gio/gunixfdlist.h>
#include <unistd.h>
#include <glib-unix.h>
#include <fcntl.h>
#include "../lock/include/lock-row.h"
#include "../lock/include/clock-outline.h"
#define LOGIN "org.freedesktop.login1"
#define PATH "/org/freedesktop/login1"
#define MANAGER LOGIN ".Manager"
static GDBusConnection *bus;
static int lockfd=-1;
static GList *windows;
static guint release_timer, recovery_timer, hide_timer;
static gint64 start;
static double from, to;
static gboolean preview,oneshot,unlocking,paired;
#define LOCK_MS 250
#define POWER_MS 550

static void inhibit(void){
    if(preview || oneshot || lockfd>=0) return;
    GUnixFDList *fds=NULL;
    GError *err=NULL;
    GVariant *v=g_dbus_connection_call_with_unix_fd_list_sync(bus,LOGIN,PATH,MANAGER,
        "Inhibit",g_variant_new("(ssss)","sleep:shutdown","Desktop fade","Fade screen to black","delay"),
        G_VARIANT_TYPE("(h)"),0,1500,NULL,&fds,NULL,&err);
    if(!v) g_error("%s",err->message);
    gint handle;
    g_variant_get(v,"(h)",&handle);
    lockfd=g_unix_fd_list_get(fds,handle,&err);
    if(lockfd<0) g_error("%s",err->message);
    g_variant_unref(v);
    g_object_unref(fds);
}
static double alpha(void){
    double duration=(unlocking || !to)?LOCK_MS*1000.:POWER_MS*1000.;
    double t=CLAMP((g_get_monotonic_time()-start)/duration,0.,1.);
    return from+(to-from)*t*t*(3-2*t);
}
static gboolean preview_row,confirmed;
static struct lock_view snapshot;
static int bridge=-1;

static void start_row(void){
    struct sockaddr_un addr={0};
    preview_row=TRUE;
    if(!lock_address(&addr))return;
    bridge=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(bridge>=0 && connect(bridge,(void*)&addr,sizeof addr)){
        close(bridge);
        bridge=-1;
    }
}
static void update_row(void){
    if(bridge<0)return;
    struct lock_view v;
    if(recv(bridge,&v,sizeof v,MSG_DONTWAIT)==sizeof v){
        sanitize_row(&v);
        snapshot=v;
    }
}

static gboolean draw(GtkWidget *w,cairo_t *cr,gpointer data){
    (void)data;
    double opacity=alpha();
    cairo_set_operator(cr,CAIRO_OPERATOR_SOURCE);
    if(unlocking) cairo_set_source_rgba(cr,30./255,30./255,46./255,opacity);
    else cairo_set_source_rgba(cr,0,0,0,opacity);
    cairo_paint(cr);
    if((preview_row && to==1) || confirmed){
        update_row();
        int width=gtk_widget_get_allocated_width(w);
        int height=gtk_widget_get_allocated_height(w);
        int buttons,x,cw;
        cairo_save(cr);
        cairo_translate(cr,0,height-40);
        cairo_rectangle(cr,0,0,width,28);
        cairo_clip(cr);
        // Composite the entire strip at the cover opacity, including its
        // background. This avoids double-darkening the desktop underneath.
        cairo_push_group(cr);
        ink(cr,0x1e1e2e);
        cairo_paint(cr);
        cairo_set_operator(cr,CAIRO_OPERATOR_OVER);
        paint_lock_row(cr,width,&snapshot,&buttons,&x,&cw);
        if(confirmed && width>=100){
            cairo_translate(cr,x,0);
            outline(cr,cw,CLOCK_OK,1.);
            cairo_translate(cr,-x,0);
        }
        cairo_pop_group_to_source(cr);
        cairo_set_operator(cr,CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_set_operator(cr,CAIRO_OPERATOR_OVER);
        cairo_paint_with_alpha(cr,opacity);
        cairo_restore(cr);
    }
    return TRUE;
}
static gboolean tick(GtkWidget *w,GdkFrameClock *clock,gpointer data){
    (void)clock;(void)data;
    gtk_widget_queue_draw(w);
    if(alpha()!=to) return G_SOURCE_CONTINUE;
    g_object_set_data(G_OBJECT(w),"running",NULL);
    return G_SOURCE_REMOVE;
}
static void animate(double target){
    from=alpha(); to=target; start=g_get_monotonic_time();
    if(!windows && target){
        GdkDisplay *d=gdk_display_get_default();
        for(int i=0;i<gdk_display_get_n_monitors(d);i++){
            GtkWidget *w=gtk_window_new(GTK_WINDOW_TOPLEVEL);
            GtkWindow *win=GTK_WINDOW(w);
            gtk_layer_init_for_window(win);
            gtk_layer_set_namespace(win,"power-fade");
            gtk_layer_set_monitor(win,gdk_display_get_monitor(d,i));
            gtk_layer_set_layer(win,GTK_LAYER_SHELL_LAYER_OVERLAY);
            gtk_layer_set_keyboard_mode(win,paired?GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE:GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
            gtk_layer_set_exclusive_zone(win,-1);
            for(int e=0;e<4;e++) gtk_layer_set_anchor(win,e,TRUE);
            gtk_widget_set_visual(w,gdk_screen_get_rgba_visual(gtk_widget_get_screen(w)));
            gtk_widget_set_app_paintable(w,TRUE);
            g_signal_connect(w,"draw",G_CALLBACK(draw),NULL);
            gtk_widget_realize(w);
            GdkCursor *blank=gdk_cursor_new_for_display(d,GDK_BLANK_CURSOR);
            gdk_window_set_cursor(gtk_widget_get_window(w),blank);
            g_object_unref(blank);
            windows=g_list_prepend(windows,w);
            gtk_widget_show(w);
        }
    }
    for(GList *l=windows;l;l=l->next){
        if(!g_object_get_data(l->data,"running")){
            g_object_set_data(l->data,"running",GINT_TO_POINTER(1));
            gtk_widget_add_tick_callback(l->data,tick,NULL,NULL);
        }
    }
}
static gboolean release(gpointer unused){
    (void)unused;
    release_timer=0;
    if(lockfd>=0){close(lockfd);lockfd=-1;}
    return G_SOURCE_REMOVE;
}
static gboolean hide(gpointer unused){
    (void)unused;
    hide_timer=0;
    g_list_free_full(windows,(GDestroyNotify)gtk_widget_destroy);
    windows=NULL;
    if(preview || oneshot) gtk_main_quit();
    return G_SOURCE_REMOVE;
}
static gboolean resume(gpointer unused){
    (void)unused;
    recovery_timer=0;
    g_clear_handle_id(&release_timer,g_source_remove);
    animate(0);
    g_clear_handle_id(&hide_timer,g_source_remove);
    hide_timer=g_timeout_add(290,hide,NULL);
    inhibit();
    return G_SOURCE_REMOVE;
}
static void prepare(void){
    if(to==1) return;
    g_clear_handle_id(&hide_timer,g_source_remove);
    release_timer=g_timeout_add(POWER_MS+55,release,NULL);
    recovery_timer=g_timeout_add(preview?POWER_MS+250:8000,resume,NULL);
    animate(1);
}
static void signal_cb(GDBusConnection *c,const gchar *sender,const gchar *path,
    const gchar *iface,const gchar *name,GVariant *params,gpointer unused){
    (void)c;(void)sender;(void)path;(void)iface;(void)name;(void)unused;
    gboolean active;
    g_variant_get(params,"(b)",&active);
    if(active) prepare();
    else{
        g_clear_handle_id(&recovery_timer,g_source_remove);
        resume(NULL);
    }
}
static gboolean covered(gpointer unused){
    (void)unused;
    if(bridge>=0){close(bridge);bridge=-1;}
    if(to!=1)return G_SOURCE_REMOVE;
    if(preview_row){
        // One nonblocking write. A small pipe may carry just the ready
        // line, in which case the locker skips the incomplete snapshot.
        unsigned char packet[6+sizeof snapshot];
        memcpy(packet,"frame\n",6);
        memcpy(packet+6,&snapshot,sizeof snapshot);
        int flags=fcntl(STDOUT_FILENO,F_GETFL);
        if(flags>=0 && !fcntl(STDOUT_FILENO,F_SETFL,flags|O_NONBLOCK)){
            (void)write(STDOUT_FILENO,packet,sizeof packet);
            return G_SOURCE_REMOVE;
        }
    }
    (void)write(STDOUT_FILENO,"ready\n",6);
    return G_SOURCE_REMOVE;
}
static gboolean unlocked(gint fd,GIOCondition cond,gpointer unused){
    (void)unused;
    if(cond&G_IO_IN){
        // Prepaint the final lock row while Swaylock is still showing it.
        // Only closing the wrapper pipe starts the actual screen fade.
        struct lock_view v;
        ssize_t n=read(fd,&v,sizeof v);
        if(n==sizeof v){
            sanitize_row(&v);
            snapshot=v;
            confirmed=TRUE;
            for(GList *l=windows;l;l=l->next) gtk_widget_queue_draw(l->data);
        }
        if(n>0 && !(cond&(G_IO_HUP|G_IO_ERR|G_IO_NVAL))) return G_SOURCE_CONTINUE;
    }
    resume(NULL);
    return G_SOURCE_REMOVE;
}
static gboolean dispatch(gpointer data){
    gboolean logout=GPOINTER_TO_INT(data);
    GError *err=NULL;
    if(!g_spawn_command_line_async(logout ? "niri msg action quit --skip-confirmation" :
        "niri msg action power-off-monitors",&err)){
        g_warning("%s",err->message);
        g_error_free(err);
    }
    /* A failed action must never leave an opaque overlay behind. */
    g_timeout_add(logout?1750:550,resume,NULL);
    return G_SOURCE_REMOVE;
}
int main(int argc,char **argv){
    gtk_init(&argc,&argv);
    if(!gtk_layer_is_supported())return 1;
    preview=argc==2 && !g_strcmp0(argv[1],"--preview");
    paired=argc==2 && !g_strcmp0(argv[1],"--lock-pair");
    unlocking=paired || (argc==2 && !g_strcmp0(argv[1],"--unlock"));
    gboolean logout=argc==2 && !g_strcmp0(argv[1],"--logout");
    gboolean monitors=argc==2 && !g_strcmp0(argv[1],"--monitors");
    oneshot=unlocking || logout || monitors;
    if(unlocking){
        if(paired && g_getenv("FADE_LOCK_ROW"))start_row();
        if(!paired) from=to=1;
        animate(1);
        if(paired) g_timeout_add(LOCK_MS+16,covered,NULL);
        g_unix_fd_add(STDIN_FILENO,G_IO_HUP|G_IO_ERR|G_IO_NVAL|(preview_row?G_IO_IN:0),unlocked,NULL);
    } else if(logout || monitors){
        animate(1);
        g_timeout_add(POWER_MS+55,dispatch,GINT_TO_POINTER(logout));
    } else if(preview) prepare();
    else{
        bus=g_bus_get_sync(G_BUS_TYPE_SYSTEM,NULL,NULL);
        if(!bus)return 1;
        const char *signals[]={"PrepareForSleep","PrepareForShutdown"};
        for(unsigned i=0;i<G_N_ELEMENTS(signals);i++)
            g_dbus_connection_signal_subscribe(bus,LOGIN,MANAGER,signals[i],PATH,NULL,0,signal_cb,NULL,NULL);
        inhibit();
    }
    gtk_main();
    return 0;
}
