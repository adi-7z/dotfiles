/* Overlay coordinates are output-local logical pixels. No exclusive zone or
 * width request changes when a control expands. */
typedef struct {
    Music *m;
    GtkWidget *win;
    CardBlur blur;
    GdkRectangle last_mask;
    int center,bottom,width,anchor_width,shift;
    double meter_dx;
} PanelSurface;
static void controls_dismiss(Music *);
// On fractional outputs GDK can round the monitor size differently
// from the layer configure. Use the actual bottom edge after mapping.
static void panel_configure(GtkWidget *w,GtkAllocation *a,PanelSurface *p){
    (void)w;
    if(a->height>1)p->bottom=a->height-gtk_layer_get_margin(GTK_WINDOW(p->m->bar),BOTTOM);
}
static gboolean panel_create(PanelSurface *p,Music *m,GtkWidget *trigger,int width){
    GtkWindow *bar=GTK_WINDOW(m->bar);
    GdkRectangle screen=geometry(m);
    int x,y;
    if(!gtk_widget_translate_coordinates(trigger,m->bar,0,0,&x,&y))return FALSE;
    int bar_width=gtk_widget_get_allocated_width(m->bar);
    int gap=screen.width-bar_width;
    gboolean anchored=gtk_layer_get_anchor(bar,LEFT);
    int origin=anchored?gtk_layer_get_margin(bar,LEFT):gap/2;
    p->meter_dx=0;
    // At 125% Niri snaps a centered layer and its width independently.
    // Keep the overlay center integral, then snap the meter to the GTK
    // backing buffer's half-pixel grid when both round up.
    if(!anchored && gap>0 && (gap&1) && gtk_widget_get_scale_factor(m->bar)==2){
        origin++;
        if(origin%4==3 && bar_width%4==3)p->meter_dx=.5;
    }
    p->m=m;
    p->anchor_width=gtk_widget_get_allocated_width(trigger);
    p->center=origin+x+p->anchor_width/2;
    p->bottom=screen.height-gtk_layer_get_margin(bar,BOTTOM);
    p->width=MIN(width,screen.width-12);
    int centered=CLAMP(p->center,6+p->width/2,screen.width-6-p->width/2);
    p->shift=centered-p->center;
    p->center=centered;
    if(p->width<MIN(width,240) || p->bottom<265)return FALSE;
    p->blur.manager=m->sections_blur.manager;
    p->blur.compositor=m->sections_blur.compositor;
    p->last_mask=(GdkRectangle){0};
    p->win=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *win=GTK_WINDOW(p->win);
    gtk_widget_set_name(p->win,"bar-search");
    gtk_layer_init_for_window(win);
    gtk_layer_set_namespace(win,"bar-controls");
    gtk_layer_set_monitor(win,gtk_layer_get_monitor(bar));
    gtk_layer_set_layer(win,GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_exclusive_zone(win,-1);
    gtk_layer_set_keyboard_mode(win,GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    for(int i=0;i<4;i++)gtk_layer_set_anchor(win,i,TRUE);
    gtk_widget_set_visual(p->win,gdk_screen_get_rgba_visual(gtk_widget_get_screen(p->win)));
    gtk_widget_set_app_paintable(p->win,TRUE);
    g_signal_connect(p->win,"size-allocate",G_CALLBACK(panel_configure),p);
    gtk_widget_add_events(p->win,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|
        GDK_POINTER_MOTION_MASK|GDK_SCROLL_MASK|GDK_SMOOTH_SCROLL_MASK);
    return TRUE;
}
static void panel_glass(PanelSurface *f,int x,int y,int w,int h){
    CardBlur *b=&f->blur;
    // The compositor advertises blur support after the registry roundtrip.
    if(!f->m->sections_blur.capable)return;
    if(!b->effect){
        struct wl_surface *surface=gdk_wayland_window_get_wl_surface(gtk_widget_get_window(f->win));
        if(!surface)return;
        b->effect=ext_background_effect_manager_v1_get_background_effect(b->manager,surface);
    }
    GdkRectangle rect={x,y,w,h};
    if(gdk_rectangle_equal(&f->last_mask,&rect))return;
    f->last_mask=rect;
    struct wl_region *mask=wl_compositor_create_region(b->compositor);
    if(h>28)wl_region_add(mask,x,y+14,w,h-28);
    for(int j=0;j<14;j++){
        double dy=13.5-j;
        int d=ceil(14-sqrt(196-dy*dy));
        wl_region_add(mask,x+d,y+j,w-2*d,1);
        wl_region_add(mask,x+d,y+h-1-j,w-2*d,1);
    }
    ext_background_effect_surface_v1_set_blur_region(b->effect,mask);
    wl_region_destroy(mask);
}

// Shared Mocha glass. Slightly deepen the tint behind the footer controls.
static void panel_tint(cairo_t *cr,int bottom,gboolean glass,double progress){
    cairo_pattern_t *bg=cairo_pattern_create_linear(0,bottom-38,0,bottom-26);
    double body=glass?menu_alpha:.96,footer=glass?MIN(1.,menu_alpha+.05):.97;
    cairo_pattern_add_color_stop_rgba(bg,0,30./255,30./255,46./255,.585+(body-.585)*progress);
    cairo_pattern_add_color_stop_rgba(bg,1,30./255,30./255,46./255,.585+(footer-.585)*progress);
    cairo_set_source(cr,bg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(bg);
}
