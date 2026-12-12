#include "light-ipc.h"
/* Keep the native range and its hardware callbacks independent of animation. */
typedef enum {SPEAKER, INPUT_MIC, LIGHT} MeterKind;
typedef struct {
    GtkWidget *widget;
    MeterKind kind;
    double start, target, shown;
    gint64 when;
    guint tick;
    gboolean dragging;
    cairo_surface_t *symbol;
} Smooth;

static double light_position(double raw) {
    return CLAMP((sqrt(MAX(0.,raw))-.1)/.9,0.,1.);
}
static double light_level(double fraction) {
    double level=.1+.9*CLAMP(fraction,0.,1.);
    return level*level;
}
static double meter_value(Smooth *s) {
    GtkAdjustment *a=gtk_range_get_adjustment(GTK_RANGE(s->widget));
    double max=gtk_adjustment_get_upper(a);
    double value=gtk_adjustment_get_value(a)/MAX(1.,max);
    if(s->kind==LIGHT) return light_position(value);
    if(gtk_style_context_has_class(gtk_widget_get_style_context(s->widget),"muted")) return 0;
    return CLAMP(value,0.,1.);
}
static gboolean meter_frame(GtkWidget *w,GdkFrameClock *clock,gpointer data) {
    Smooth *s=data;
    double t=CLAMP((gdk_frame_clock_get_frame_time(clock)-s->when)/165000.,0.,1.);
    s->shown=s->target+(s->start-s->target)*pow(1.-t,3.);
    gtk_widget_queue_draw(w);
    if(t<1.) return G_SOURCE_CONTINUE;
    s->tick=0;
    return G_SOURCE_REMOVE;
}
static void meter_change(GtkWidget *w,Smooth *s) {
    double value=meter_value(s);
    if(fabs(value-s->target)<.00001) return;
    /* The panel is already easing, so draw its measured level directly. */
    if(s->kind==LIGHT) {
        s->shown=s->target=value;
        gtk_widget_queue_draw(w);
        return;
    }
    s->start=s->shown;
    s->target=value;
    s->when=g_get_monotonic_time();
    if(!s->tick) s->tick=gtk_widget_add_tick_callback(w,meter_frame,s,NULL);
}
static cairo_surface_t *meter_icon(MeterKind kind) {
    const char *name=kind==INPUT_MIC?"mic-fill-icon.svg":
                     kind==LIGHT?"light-nerd-fill.svg":"volume-nerd-fill.svg";
    int width=kind==LIGHT?28:kind==INPUT_MIC?30:40;
    int height=kind==SPEAKER?32:width;
    char *path=g_build_filename(g_get_user_config_dir(),"waybar",name,NULL);
    GdkPixbuf *p=gdk_pixbuf_new_from_file_at_scale(path,width,height,FALSE,NULL);
    g_free(path);
    if(!p) return NULL;
    cairo_surface_t *icon=gdk_cairo_surface_create_from_pixbuf(p,2,NULL);
    g_object_unref(p);
    return icon;
}
static gboolean meter_draw(GtkWidget *w,cairo_t *cr,Smooth *s) {
    if(s->shown<=0) return FALSE;
    const double width=40,height=22,r=11;
    double x=(gtk_widget_get_allocated_width(w)-width)/2.;
    double y=(gtk_widget_get_allocated_height(w)-height)/2.;
    cairo_save(cr);
    cairo_translate(cr,x,y);
    cairo_rectangle(cr,0,0,width*s->shown,height);
    cairo_clip(cr);
    cairo_arc(cr,width-r,r,r,-G_PI_2,G_PI_2);
    cairo_arc(cr,r,r,r,G_PI_2,3*G_PI_2);
    cairo_close_path(cr);
    cairo_clip(cr);
    const char *accent=s->kind==LIGHT?"control_brightness":
                       s->kind==INPUT_MIC?"control_teal":"control_volume";
    GdkRGBA fill={.8,.8,.85,1};
    gtk_style_context_lookup_color(gtk_widget_get_style_context(w),accent,&fill);
    gdk_cairo_set_source_rgba(cr,&fill);
    cairo_paint(cr);
    cairo_surface_t *icon=s->symbol;
    if(icon) {
        cairo_set_source_surface(cr,icon,(width-cairo_image_surface_get_width(icon)/2.)*.5,
                                (height-cairo_image_surface_get_height(icon)/2.)*.5);
        cairo_paint(cr);
    }
    cairo_restore(cr);
    return FALSE;
}
static void request_light(double level,gboolean relative) {
    char arg[G_ASCII_DTOSTR_BUF_SIZE+2];
    g_ascii_dtostr(arg+(relative && level>=0),G_ASCII_DTOSTR_BUF_SIZE,level);
    if(relative && level>=0) arg[0]='+';
    if(light_send(arg)==0) return;
    char *path=g_build_filename(g_get_home_dir(),".local","libexec","smooth-backlight",NULL);
    char *argv[]={path,arg,NULL};
    g_spawn_async(NULL,argv,NULL,G_SPAWN_DEFAULT,NULL,NULL,NULL,NULL);
    g_free(path);
}
static void light_set(Smooth *s,double x) {
    double left=(gtk_widget_get_allocated_width(s->widget)-40)*.5;
    request_light(sqrt(light_level((x-left)/40.)),FALSE);
}
static gboolean light_press(GtkWidget *w,GdkEventButton *ev,Smooth *s) {
    if(ev->button!=1 || ev->type!=GDK_BUTTON_PRESS) return FALSE;
    s->dragging=TRUE;
    gtk_grab_add(w);
    light_set(s,ev->x);
    return TRUE;
}
static gboolean light_drag(GtkWidget *w G_GNUC_UNUSED,GdkEventMotion *ev,Smooth *s) {
    if(!s->dragging) return FALSE;
    light_set(s,ev->x);
    return TRUE;
}
static gboolean light_release(GtkWidget *w,GdkEventButton *ev,Smooth *s) {
    if(ev->button!=1 || !s->dragging) return FALSE;
    s->dragging=FALSE;
    gtk_grab_remove(w);
    return TRUE;
}
static gboolean light_scroll(GtkWidget *w G_GNUC_UNUSED,GdkEventScroll *ev,Smooth *s G_GNUC_UNUSED) {
    double step=ev->direction==GDK_SCROLL_SMOOTH?-ev->delta_y:
        (ev->direction==GDK_SCROLL_UP?1.:-1.);
    if(step!=0.) request_light(step*.08,TRUE);
    return TRUE;
}
static void meter_attach(Smooth *s,GtkWidget *w,MeterKind kind) {
    if(s->widget) return;
    s->widget=g_object_ref(w);
    s->kind=kind;
    s->shown=s->target=meter_value(s);
    s->symbol=meter_icon(kind);
    if(!s->symbol) return;
    g_signal_connect(w,"value-changed",G_CALLBACK(meter_change),s);
    g_signal_connect(w,"style-updated",G_CALLBACK(meter_change),s);
    g_signal_connect_after(w,"draw",G_CALLBACK(meter_draw),s);
    gtk_style_context_add_class(gtk_widget_get_style_context(w),"smooth");
    if(kind==LIGHT) {
        gtk_widget_add_events(w,GDK_POINTER_MOTION_MASK|GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|GDK_SCROLL_MASK);
        g_signal_connect(w,"button-press-event",G_CALLBACK(light_press),s);
        g_signal_connect(w,"motion-notify-event",G_CALLBACK(light_drag),s);
        g_signal_connect(w,"button-release-event",G_CALLBACK(light_release),s);
        g_signal_connect(w,"scroll-event",G_CALLBACK(light_scroll),s);
    }
}
static void meter_clear(Smooth *s) {
    if(!s->widget) return;
    if(s->tick) gtk_widget_remove_tick_callback(s->widget,s->tick);
    if(s->dragging && gtk_widget_has_grab(s->widget)) gtk_grab_remove(s->widget);
    g_signal_handlers_disconnect_by_data(s->widget,s);
    if(s->symbol) cairo_surface_destroy(s->symbol);
    g_object_unref(s->widget);
}
