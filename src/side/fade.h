#pragma once
#include <gtk/gtk.h>
typedef struct {gint64 start; double from; gboolean show; guint tick;} SideFade;
static gboolean side_frame(GtkWidget *w,GdkFrameClock *clock,gpointer data) {
    SideFade *f=data;
    gint64 now=gdk_frame_clock_get_frame_time(clock);
    if(!f->start) f->start=now;
    double t=CLAMP((now-f->start)/(f->show?155000.:125000.),0.,1.);
    gtk_widget_set_opacity(w,f->from+((double)f->show-f->from)*t*t*(3.-2.*t));
    if(t<1.) return G_SOURCE_CONTINUE;
    f->tick=0;
    if(!f->show) gtk_widget_set_visible(w,FALSE);
    return G_SOURCE_REMOVE;
}
static void side_display(GtkWidget *w,gboolean show) {
    SideFade *f=g_object_get_data(G_OBJECT(w),"side-fade");
    if(!f){
        f=g_new0(SideFade,1);
        g_object_set_data_full(G_OBJECT(w),"side-fade",f,g_free);
    }
    if(f->tick && f->show==show) return;
    if(!gtk_widget_get_visible(w)) {
        if(!show) return;
        gtk_widget_set_opacity(w,0.);
    }
    f->from=gtk_widget_get_opacity(w);
    f->show=show;
    f->start=0;
    if(show) gtk_window_present(GTK_WINDOW(w));
    if(!f->tick) f->tick=gtk_widget_add_tick_callback(w,side_frame,f,NULL);
}
