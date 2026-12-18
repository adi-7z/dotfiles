#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <string.h>

/* Keep the blank cursor on every output until the last visible frame. */
static GList *covers;
#define LOGIN_MS 700
static gint64 fading;
static gint64 deadline,stable_since;
static char *previous;
static gboolean restoring,session;
#define HELPER USER_HOME "/.local/libexec/niri-session-state"
static void restored(GPid pid,gint status,gpointer unused G_GNUC_UNUSED) {
    if(status) g_warning("Session restore exited with status %d",status);
    g_spawn_close_pid(pid);
    restoring=FALSE;
    stable_since=g_get_monotonic_time();
}
static void restore_windows(void) {
    gchar *cmd[]={"/usr/bin/timeout","-k","1","17",HELPER,"restore",NULL};
    GPid pid;
    restoring=g_spawn_async(NULL,cmd,NULL,G_SPAWN_DO_NOT_REAP_CHILD,NULL,NULL,&pid,NULL);
    if(restoring) g_child_watch_add(pid,restored,NULL);
}
static gboolean finish(gpointer unused G_GNUC_UNUSED){
    gtk_main_quit();
    return G_SOURCE_REMOVE;
}
static gboolean tick(GtkWidget *w,GdkFrameClock *clock,gpointer data) {
    (void)data;
    gtk_widget_queue_draw(w);
    return gdk_frame_clock_get_frame_time(clock)-fading<LOGIN_MS*1000;
}
static gboolean check(gpointer unused G_GNUC_UNUSED){
    gint64 now=g_get_monotonic_time();
    if(restoring && now<deadline) return G_SOURCE_CONTINUE;
    gchar *layers=NULL;
    gboolean ok=g_spawn_command_line_sync("niri msg -j layers",&layers,NULL,NULL,NULL)
        && layers && strstr(layers,"\"waybar\"") && strstr(layers,"\"wallpaper\"");
    if(!ok || g_strcmp0(previous,layers)) stable_since=now;
    g_free(previous);
    previous=layers;
    if(now<deadline && (!ok || now-stable_since<400000)) return G_SOURCE_CONTINUE;
    if(session) g_spawn_command_line_async("niri msg action spawn -- " HELPER " watch",NULL);
    g_print("Login fade: %s\n",ok?"desktop mapped":"startup timeout");
    fading=g_get_monotonic_time();
    for(GList *l=covers;l;l=l->next) gtk_widget_add_tick_callback(l->data,tick,NULL,NULL);
    g_timeout_add(LOGIN_MS+32,finish,NULL);
    return G_SOURCE_REMOVE;
}
static gboolean paint(GtkWidget *w G_GNUC_UNUSED,cairo_t *cr,gpointer unused G_GNUC_UNUSED){
    double t=fading?CLAMP((g_get_monotonic_time()-fading)/(LOGIN_MS*1000.),0.,1.):0.;
    t=t*t*(3.-2.*t);
    cairo_set_operator(cr,CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr,0,0,0,1.-t);
    cairo_paint(cr);
    return TRUE;
}
int main(int argc,char **argv) {
    session=argc>1 && !strcmp(argv[1],"--restore");
    gtk_init(&argc,&argv);
    if(!gtk_layer_is_supported()) return 1;
    GdkDisplay *d=gdk_display_get_default();
    GdkCursor *blank=gdk_cursor_new_for_display(d,GDK_BLANK_CURSOR);
    for(int i=0;i<gdk_display_get_n_monitors(d);i++){
        GtkWidget *cover=gtk_window_new(GTK_WINDOW_TOPLEVEL);
        GtkWindow *win=GTK_WINDOW(cover);
        gtk_layer_init_for_window(win);
        gtk_layer_set_monitor(win,gdk_display_get_monitor(d,i));
        gtk_layer_set_namespace(win,"login-fade");
        gtk_layer_set_layer(win,GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_exclusive_zone(win,-1);
        gtk_layer_set_keyboard_mode(win,GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        for(int e=0;e<4;e++)gtk_layer_set_anchor(win,e,TRUE);
        gtk_widget_set_visual(cover,gdk_screen_get_rgba_visual(gtk_widget_get_screen(cover)));
        gtk_widget_set_app_paintable(cover,TRUE);
        g_signal_connect(cover,"draw",G_CALLBACK(paint),NULL);
        gtk_widget_realize(cover);
        gdk_window_set_cursor(gtk_widget_get_window(cover),blank);
        gtk_widget_show(cover);
        covers=g_list_prepend(covers,cover);
    }
    g_object_unref(blank);
    deadline=g_get_monotonic_time()+(session?19500000:4000000);
    if(session) restore_windows();
    g_timeout_add(100,check,NULL);
    gtk_main();
    g_free(previous);
    g_list_free_full(covers,(GDestroyNotify)gtk_widget_destroy);
    return 0;
}
