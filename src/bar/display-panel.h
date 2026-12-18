// Brightness uses the same perceptual curve and logind worker as the keys.
// Night light owns one gamma control only while enabled, including after dismissal.
#include <sys/mman.h>
#include "light-control.h"
enum { D_LIGHT=400,D_WARM,D_HEIGHT=116+BT_FOOT };
struct DisplayPanel {
    struct zwlr_gamma_control_v1 *control;
    guint size,timer;
    gboolean on,failed;
    int drag;
    double warmth,shown,from,target;
    gint64 started;
};
static void display_redraw(BtPanel *p){
    if(!p->layer.win)return;
    DisplayPanel *d=p->display;
    if(p->level_goal!=d->on){
        p->level_from=p->level;p->level_goal=d->on;p->level_at=g_get_monotonic_time();
    }
    bt_animate(p);
}
static void night_release(DisplayPanel *d){
    if(d->timer)g_source_remove(d->timer);
    d->timer=d->size=0;
    if(d->control)zwlr_gamma_control_v1_destroy(d->control);
    d->control=NULL;d->shown=0;
}
static void night_failed(void *data,struct zwlr_gamma_control_v1 *control){
    BtPanel *p=data;
    DisplayPanel *d=p->display;
    if(control!=d->control)return;
    night_release(d);d->on=FALSE;d->failed=TRUE;display_redraw(p);
}
// Approximate warm white points at 500 K intervals, normalized at daylight.
static gboolean night_ramp(DisplayPanel *d,double warmth){
    static const double gains[][2]={
        {1,1},{.965,.93},{.93,.87},{.895,.81},{.855,.735},
        {.805,.65},{.755,.555},{.695,.43},{.62,.29}
    };
    double x=CLAMP(warmth,0.,1.)*8;
    int k=MIN((int)x,7);
    double rgb[]={1,0,0};
    for(int c=1;c<3;c++)rgb[c]=gains[k][c-1]+(x-k)*(gains[k+1][c-1]-gains[k][c-1]);
    int fd=memfd_create("waybar-night-light",MFD_CLOEXEC);
    if(fd<0)return FALSE;
    size_t bytes=3*d->size*sizeof(uint16_t);
    gboolean ok=FALSE;
    if(ftruncate(fd,bytes)==0){
        uint16_t *table=mmap(NULL,bytes,PROT_WRITE,MAP_SHARED,fd,0);
        if(table!=MAP_FAILED){
            for(int c=0;c<3;c++){
                double step=65535.*rgb[c]/(d->size-1);
                for(guint i=0;i<d->size;i++)table[c*d->size+i]=(uint16_t)(step*i+.5);
            }
            munmap(table,bytes);
            zwlr_gamma_control_v1_set_gamma(d->control,fd);ok=TRUE;
        }
    }
    close(fd);return ok;
}
static gboolean night_step(gpointer data){
    BtPanel *p=data;
    DisplayPanel *d=p->display;
    double t=row_ease((g_get_monotonic_time()-d->started)/185000.);
    d->shown=d->from+(d->target-d->from)*t;
    if(t>=1)d->timer=0;
    if(!d->on && t>=1){night_release(d);return G_SOURCE_REMOVE;}
    if(!night_ramp(d,d->shown)){
        d->timer=0;night_failed(p,d->control);return G_SOURCE_REMOVE;
    }
    return t<1;
}
static void night_animate(BtPanel *p){
    DisplayPanel *d=p->display;
    if(!d->size)return;
    d->from=d->shown;d->target=d->on?d->warmth:0;
    d->started=g_get_monotonic_time();
    if(!d->timer)d->timer=g_timeout_add(16,night_step,p);
}
static void night_size(void *data,struct zwlr_gamma_control_v1 *control,uint32_t size){
    BtPanel *p=data;
    if(size<2 || size>65536){night_failed(data,control);return;}
    p->display->size=size;night_animate(p);
}
static const struct zwlr_gamma_control_v1_listener night_events={night_size,night_failed};
static void night_toggle(BtPanel *p){
    DisplayPanel *d=p->display;
    Music *m=p->layer.m;
    d->failed=FALSE;d->on=!d->on;
    if(d->on && !d->control){
        GdkWindow *window=gtk_widget_get_window(m->bar);
        GdkMonitor *monitor=gdk_display_get_monitor_at_window(gtk_widget_get_display(m->bar),window);
        struct wl_output *output=monitor?gdk_wayland_monitor_get_wl_output(monitor):NULL;
        if(!output || !m->sections_blur.gamma){night_failed(p,NULL);return;}
        d->control=zwlr_gamma_control_manager_v1_get_gamma_control(m->sections_blur.gamma,output);
        zwlr_gamma_control_v1_add_listener(d->control,&night_events,p);
    }else if(!d->on && !d->size)night_release(d);
    else night_animate(p);
    display_redraw(p);
}
static double display_light(BtPanel *p){
    GtkAdjustment *a=gtk_range_get_adjustment(GTK_RANGE(p->range));
    return light_position(gtk_adjustment_get_value(a)/MAX(1.,gtk_adjustment_get_upper(a)));
}
static void display_set(BtPanel *p,int action,double value){
    value=CLAMP(value,0.,1.);
    if(action==D_LIGHT)request_light(sqrt(light_level(value)),FALSE);
    else {
        DisplayPanel *d=p->display;
        if(fabs(value-d->warmth)<.0001)return;
        d->warmth=value;
        if(d->on)night_animate(p);
        display_redraw(p);
    }
}
static void display_drag(BtPanel *p,double x){
    double left=p->layer.center-p->layer.width/2;
    display_set(p,p->display->drag,(x-left-38)/(p->layer.width-76.));
}
static void display_body(BtPanel *p,cairo_t *cr,int h){
    DisplayPanel *d=p->display;
    int w=p->layer.width;
    g_autoptr(PangoLayout) l=pango_cairo_create_layout(cr);
    cairo_save(cr);
    cairo_rectangle(cr,0,0,w,h-BT_FOOT);cairo_clip(cr);
    for(int i=0;i<2;i++){
        int y=41+i*54;
        double level=i?d->warmth:display_light(p);
        unsigned accent=i?power_mix(0x89b4fa,0xfab387,level):0xf9e2af;
        char label[24];
        if(i)g_snprintf(label,sizeof label,"%d K",50*(int)round(130-80*level));
        else g_snprintf(label,sizeof label,"%d%%",(int)round(level*100));
        bt_label(cr,l,BT_SMALL,i?"Warmth":"Brightness",BT_INSET,y-23,w-80,BT_DIM,TRUE);
        bt_label(cr,l,BT_SMALL,label,w-38,y-23,60,BT_WHITE,FALSE);
        bt_hit_add(p,cr,i?D_WARM:D_LIGHT,NULL,25,y-13,w-50,26);
        bt_label(cr,l,BT_ICON,i?"":"󰃞",17,y,22,i?0x89b4fa:BT_DIM,FALSE);
        bt_label(cr,l,BT_ICON,i?"":"󰃠",w-17,y,22,i?0xfab387:accent,FALSE);
        // Leave identical insets at either end of the slider.
        double span=w-76;
        bt_box(cr,32,y-6,span+12,12,6,0x45475a);
        bt_box(cr,32,y-6,12+span*level,12,6,accent);
        bt_box(cr,34+span*level,y-4,8,8,4,0x1e1e2e);
    }
    cairo_restore(cr);
    gboolean supported=p->layer.m->sections_blur.gamma!=NULL;
    const char *status=!supported?"Unavailable":d->failed?"Try again":"Night Light";
    bt_label(cr,l,BT_SMALL,status,BT_INSET,h-14,w/2-40,d->failed?BT_PINK:d->on?0xfab387:BT_DIM,TRUE);
}
