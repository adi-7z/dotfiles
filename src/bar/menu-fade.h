/* GTK keeps the native popup grab and item hit testing. One click-through
 * layer paints the entire transition, so unmap never swaps visible surfaces. */
static void menu_glass(GtkWidget *layer,CardBlur *blur,gboolean enabled);
typedef struct {
    GWeakRef tray;
    cairo_surface_t *image;
    gint64 start,elapsed;
    CardBlur *blur;
    double alpha,initial;
    int right,bottom,width,height;
    GtkWidget *ghost;
    gboolean exiting;
} MenuFade;

static void menu_prepare(GtkWidget *w,MenuFade *f,GtkWindow *tray);
static void menu_free(gpointer data) {
    MenuFade *f=data;
    if(f->ghost && !f->exiting) gtk_widget_destroy(f->ghost);
    GtkWidget *tray=g_weak_ref_get(&f->tray);
    if(tray && g_object_get_data(G_OBJECT(tray),"wb-menu-exit")==f->ghost)
        g_object_set_data(G_OBJECT(tray),"wb-menu-exit",NULL);
    g_clear_object(&tray);
    g_weak_ref_clear(&f->tray);
    g_clear_pointer(&f->image,cairo_surface_destroy);
    g_free(f);
}
static gboolean menu_paint(GtkWidget *w,cairo_t *cr,gpointer unused G_GNUC_UNUSED) {
    MenuFade *f=g_object_get_data(G_OBJECT(w),"wb-menu-fade");
    if(!f) return FALSE;
    int width=gtk_widget_get_allocated_width(w),height=gtk_widget_get_allocated_height(w);
    if(width<2 || height<2) return FALSE;
    GtkWidget *menu=gtk_bin_get_child(GTK_BIN(w));
    if(!GTK_IS_MENU(menu) || !gtk_widget_get_mapped(menu)) return FALSE;
    GtkWindow *tray=g_weak_ref_get(&f->tray);
    if(!tray) return FALSE;
    int x,y;
    int old_right=f->right,old_bottom=f->bottom;
    gdk_window_get_position(gtk_widget_get_window(w),&x,&y);
    f->right=gtk_layer_get_margin(tray,GTK_LAYER_SHELL_EDGE_RIGHT)+
        gtk_widget_get_allocated_width(GTK_WIDGET(tray))-x-width;
    f->bottom=gtk_layer_get_margin(tray,GTK_LAYER_SHELL_EDGE_BOTTOM)+
        gtk_widget_get_allocated_height(GTK_WIDGET(tray))-y-height;

    gboolean resized=!f->image || width!=f->width || height!=f->height;
    if(resized) {
        g_clear_pointer(&f->image,cairo_surface_destroy);
        f->width=width; f->height=height;
        int s=gtk_widget_get_scale_factor(w);
        f->image=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,width*s,height*s);
        cairo_surface_set_device_scale(f->image,s,s);
    }
    if(resized || old_right!=f->right || old_bottom!=f->bottom)menu_prepare(w,f,tray);
    g_object_unref(tray);
    cairo_t *ctx=cairo_create(f->image);
    cairo_set_operator(ctx,CAIRO_OPERATOR_CLEAR);
    cairo_paint(ctx);
    cairo_set_operator(ctx,CAIRO_OPERATOR_OVER);
    gtk_widget_draw(menu,ctx);
    cairo_destroy(ctx);
    cairo_set_operator(cr,CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr,CAIRO_OPERATOR_OVER);
    gtk_widget_queue_draw(f->ghost);
    return TRUE;
}
static gboolean ghost_draw(GtkWidget *w G_GNUC_UNUSED,cairo_t *cr,MenuFade *f) {

    cairo_set_operator(cr,CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr,CAIRO_OPERATOR_OVER);
    if(!f->image)return TRUE;
    if(!f->exiting || f->alpha<=.12)menu_glass(w,f->blur,f->alpha>.12);
    if(f->alpha<=0)return TRUE;
    cairo_set_source_surface(cr,f->image,0,0);
    cairo_paint_with_alpha(cr,f->alpha);
    return TRUE;
}
static gboolean ghost_frame(GtkWidget *w,GdkFrameClock *clock,gpointer data) {
    MenuFade *f=data;
    gint64 now=gdk_frame_clock_get_frame_time(clock);
    if(!f->start)f->start=now;
    if(!f->exiting){
        f->alpha=row_ease((now-f->start)/160000.);
        gtk_widget_queue_draw(w);
        return f->alpha<1;
    }
    // A late compositor frame should extend the tail slightly rather
    // than skip a large part of the fade in a single repaint.
    f->elapsed+=CLAMP(now-f->start,0,22000);
    f->start=MAX(f->start,now);
    double t=f->elapsed/185000.;
    if(t>=1){
        gtk_widget_destroy(w);
        return G_SOURCE_REMOVE;
    }
    f->alpha=f->initial*(1.-row_ease(t));
    gtk_widget_queue_draw(w);
    return G_SOURCE_CONTINUE;
}
static void menu_out(GtkWidget *w,gpointer unused G_GNUC_UNUSED) {
    MenuFade *f=g_object_steal_data(G_OBJECT(w),"wb-menu-fade");
    if(!f) return;
    gtk_style_context_remove_class(gtk_widget_get_style_context(w),"wb-glass");
    GtkWindow *tray=g_weak_ref_get(&f->tray);
    if(!tray || !f->ghost || !f->image || f->alpha<=0 || !gtk_widget_get_mapped(GTK_WIDGET(tray))) {
        g_clear_object(&tray);
        menu_free(f);
        return;
    }
    GtkWidget *ghost=f->ghost;
    g_object_set_data(G_OBJECT(tray),"wb-menu-exit",ghost);
    g_object_unref(tray);
    f->exiting=TRUE;
    f->start=g_get_monotonic_time();
    g_object_set_data_full(G_OBJECT(ghost),"wb-exit",f,menu_free);
    f->initial=f->alpha;
    if(f->initial>=1.)gtk_widget_add_tick_callback(ghost,ghost_frame,f,NULL);
}
/* Configure the transparent, click-through layer before GTK drops its grab.
 * No new layer negotiation is needed on the first frame of the exit. */
static void menu_prepare(GtkWidget *w,MenuFade *f,GtkWindow *tray) {
    if(f->ghost) {
        GtkWindow *win=GTK_WINDOW(f->ghost);
        gtk_layer_set_margin(win,GTK_LAYER_SHELL_EDGE_RIGHT,f->right);
        gtk_layer_set_margin(win,GTK_LAYER_SHELL_EDGE_BOTTOM,f->bottom);
        gtk_widget_set_size_request(f->ghost,f->width,f->height);
        return;
    }
    GtkWidget *ghost=f->ghost=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *win=GTK_WINDOW(ghost);
    gtk_layer_init_for_window(win);
    gtk_layer_set_namespace(win,"bar-tray-menu");
    gtk_layer_set_monitor(win,gtk_layer_get_monitor(tray));

    gtk_layer_set_exclusive_zone(win,-1);
    gtk_layer_set_keyboard_mode(win,GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_layer(win,GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_anchor(win,GTK_LAYER_SHELL_EDGE_RIGHT,TRUE);
    gtk_layer_set_anchor(win,GTK_LAYER_SHELL_EDGE_BOTTOM,TRUE);
    gtk_layer_set_margin(win,GTK_LAYER_SHELL_EDGE_RIGHT,f->right);
    gtk_layer_set_margin(win,GTK_LAYER_SHELL_EDGE_BOTTOM,f->bottom);
    gtk_widget_set_size_request(ghost,f->width,f->height);
    gtk_widget_set_visual(ghost,gtk_widget_get_visual(w));
    gtk_widget_set_app_paintable(ghost,TRUE);
    cairo_region_t *empty=cairo_region_create();
    gtk_widget_input_shape_combine_region(ghost,empty);
    cairo_region_destroy(empty);
    g_signal_connect(ghost,"draw",G_CALLBACK(ghost_draw),f);
    gtk_widget_add_tick_callback(ghost,ghost_frame,f,NULL);
    gtk_widget_show(ghost);
}
static void menu_begin(GtkWidget *w,CardBlur *blur) {
    GtkWidget *tray=blur->tray;
    if(!tray || !gtk_widget_get_mapped(tray) || g_object_get_data(G_OBJECT(w),"wb-menu-fade")) return;
    GtkWidget *menu=gtk_bin_get_child(GTK_BIN(w));
    if(gtk_menu_shell_get_parent_shell(GTK_MENU_SHELL(menu))) return;
    GtkWidget *old=g_object_steal_data(G_OBJECT(tray),"wb-menu-exit");
    if(old) gtk_widget_destroy(old);
    if(!g_object_get_data(G_OBJECT(w),"wb-menu-paint")) {
        g_signal_connect(w,"draw",G_CALLBACK(menu_paint),NULL);
        g_signal_connect(w,"unmap",G_CALLBACK(menu_out),NULL);
        g_object_set_data(G_OBJECT(w),"wb-menu-paint",GINT_TO_POINTER(1));
    }
    MenuFade *f=g_new0(MenuFade,1);
    g_weak_ref_init(&f->tray,tray);
    g_object_set_data_full(G_OBJECT(w),"wb-menu-fade",f,menu_free);
    f->blur=blur;
    if(blur->capable)gtk_style_context_add_class(gtk_widget_get_style_context(w),"wb-glass");
}
