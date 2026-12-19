/* Keep the clock at the bottom of the same Waybar section throughout. */
typedef struct {
    GtkWidget *face,*reveal,*button,*bar,*center;
    GtkWidget *outside;
    guint slide, dismiss_button;
    gboolean pressed;
    gint64 started;
    int direction;
    cairo_surface_t *outgoing,*incoming;
    int month;
    double delta;
    guint32 last_scroll;
} MonthCard;
/* Refresh once per style update, never read files in a frame callback. */
static struct { unsigned original; const char *name; unsigned themed; } tones[] = {
    {0xf5e0dc, "rosewater", 0},
    {0xf2cdcd, "flamingo", 0},
    {0xf5c2e7, "pink", 0},
    {0xcba6f7, "mauve", 0},
    {0xf38ba8, "red", 0},
    {0xeba0ac, "maroon", 0},
    {0xfab387, "peach", 0},
    {0xf9e2af, "yellow", 0},
    {0xa6e3a1, "green", 0},
    {0x94e2d5, "teal", 0},
    {0x89dceb, "sky", 0},
    {0x74c7ec, "sapphire", 0},
    {0x89b4fa, "blue", 0},
    {0xb4befe, "lavender", 0},
    {0xcdd6f4, "text", 0},
    {0xbac2de, "subtext1", 0},
    {0xa6adc8, "subtext0", 0},
    {0x9399b2, "overlay2", 0},
    {0x7f849c, "overlay1", 0},
    {0x6c7086, "overlay0", 0},
    {0x585b70, "surface2", 0},
    {0x45475a, "surface1", 0},
    {0x313244, "surface0", 0},
    {0x1e1e2e, "base", 0},
    {0x181825, "mantle", 0},
    {0x11111b, "crust", 0},
};
static void update_tones(GtkWidget *widget, gpointer data G_GNUC_UNUSED) {
    GtkStyleContext *ctx=gtk_widget_get_style_context(widget);
    for(size_t i=0;i<G_N_ELEMENTS(tones);i++){
        GdkRGBA c;
        tones[i].themed=tones[i].original;
        if(gtk_style_context_lookup_color(ctx,tones[i].name,&c))
            tones[i].themed=((unsigned)round(c.red*255)<<16) |
                ((unsigned)round(c.green*255)<<8) | (unsigned)round(c.blue*255);
    }
}
static void card_ink(cairo_t *cr,unsigned rgb) {
    for(size_t i=0;i<G_N_ELEMENTS(tones);i++){
        if(rgb==tones[i].original){rgb=tones[i].themed;break;}
    }
    cairo_set_source_rgb(cr,(rgb>>16)/255.,((rgb>>8)&255)/255.,(rgb&255)/255.);
}
static void card_text(cairo_t *cr,PangoLayout *l,const char *text,double x,double y,
                      unsigned ink,gboolean left) {
    pango_layout_set_text(l,text,-1);
    PangoRectangle box;
    pango_layout_get_pixel_extents(l,&box,NULL);
    card_ink(cr,ink);
    cairo_move_to(cr,round(x-box.x-(left?0:box.width*.5)),round(y-box.y-box.height*.5));
    pango_cairo_show_layout(cr,l);
}
static void card_font(PangoLayout *l,const char *desc) {
    PangoFontDescription *font=pango_font_description_from_string(desc);
    pango_layout_set_font_description(l,font);
    pango_font_description_free(font);
}
static void paint_month(cairo_t *cr,GDateTime *now,int selected) {
    int y=g_date_time_get_year(now),m=g_date_time_get_month(now),d=g_date_time_get_day_of_month(now);
    int current=y*12+m-1;
    if(selected<0) selected=current;
    y=selected/12; m=selected%12+1;
    GDateTime *start=g_date_time_new_local(y,m,1,12,0,0);
    int first=g_date_time_get_day_of_week(start)%7;
    if(selected!=current) d=0;
    int days=g_date_get_days_in_month(m,y);
    int rows=(first+days+6)/7;
    PangoLayout *l=pango_cairo_create_layout(cr);
    char *month=g_date_time_format(start,"%B"),*year=g_date_time_format(start,"%Y");
    card_font(l,"SF Pro Display Bold 19px");
    card_text(cr,l,month,13,19,0xcba6f7,TRUE);
    card_font(l,"SF Pro Text Semibold 12px");
    card_text(cr,l,year,167,20,0xa6adc8,FALSE);
    g_free(month);g_free(year);g_date_time_unref(start);
    card_font(l,"SF Pro Text Bold 10px");
    const char *week[]={"S","M","T","W","T","F","S"};
    for(int col=0;col<7;col++) card_text(cr,l,week[col],21+26*col,42,0x9399b2,FALSE);
    card_font(l,"SF Pro Text Semibold 12px");
    double step=MIN(26.,112./rows);
    for(int i=1;i<=days;i++) {
        int pos=first+i-1,col=pos%7;
        double x=21+26*col,cy=round(109+step*(pos/7+.5-rows*.5));
        char day[4];g_snprintf(day,sizeof day,"%d",i);
        if(i==d) {
            card_ink(cr,0x89b4fa);
            cairo_arc(cr,x,cy,MIN(10.,step*.48),0,2*G_PI);
            cairo_fill(cr);
        }
        /* Use actual outline bounds, independent of font bearings or pixel rounding. */
        pango_layout_set_text(l,day,-1);
        cairo_new_path(cr);
        cairo_move_to(cr,0,0);
        pango_cairo_layout_path(cr,l);
        double x1,y1,x2,y2;
        cairo_fill_extents(cr,&x1,&y1,&x2,&y2);
        cairo_path_t *glyph=cairo_copy_path(cr);
        cairo_new_path(cr);
        cairo_save(cr);
        cairo_translate(cr,x-(x1+x2)*.5,cy-(y1+y2)*.5);
        cairo_append_path(cr,glyph);
        cairo_path_destroy(glyph);
        card_ink(cr,i==d?0x1e1e2e:col==0||col==6?0xb4befe:0xcdd6f4);
        cairo_fill(cr);
        cairo_restore(cr);
    }
    g_object_unref(l);
}
static int this_month(void) {
    GDateTime *now=g_date_time_new_now_local();
    int result=g_date_time_get_year(now)*12+g_date_time_get_month(now)-1;
    g_date_time_unref(now);
    return result;
}
/* Cache both pages for the duration of a slide. Reversals start from
 * the visible frame, even when a touchpad sends multiple steps. */
static void month_frame(MonthCard *c,cairo_t *cr,int width) {
    if(c->incoming) {
        gint64 now=gdk_frame_clock_get_frame_time(gtk_widget_get_frame_clock(c->face));
        double t=row_ease((now-c->started)/220000.);
        double dx=round(c->direction*t*width);
        cairo_set_source_surface(cr,c->outgoing,-dx,0);
        cairo_paint(cr);
        cairo_set_source_surface(cr,c->incoming,c->direction*width-dx,0);
        cairo_paint(cr);
    } else {
        GDateTime *now=g_date_time_new_now_local();
        cairo_save(cr);
        cairo_translate(cr,(width-198)*.5,0);
        paint_month(cr,now,c->month);
        cairo_restore(cr);
        g_date_time_unref(now);
    }
}
static cairo_surface_t *month_image(MonthCard *c) {
    int width=gtk_widget_get_allocated_width(c->face);
    int scale=gtk_widget_get_scale_factor(c->face);
    cairo_surface_t *im=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,width*scale,172*scale);
    cairo_surface_set_device_scale(im,scale,scale);
    cairo_t *cr=cairo_create(im);
    month_frame(c,cr,width);
    cairo_destroy(cr);
    return im;
}
static void month_release(MonthCard *c) {
    g_clear_pointer(&c->incoming,cairo_surface_destroy);
    g_clear_pointer(&c->outgoing,cairo_surface_destroy);
}
static gboolean month_draw(GtkWidget *w,cairo_t *cr,MonthCard *c) {
    month_frame(c,cr,gtk_widget_get_allocated_width(w));
    return TRUE;
}
static gboolean month_tick(GtkWidget *w,GdkFrameClock *clock,gpointer data) {
    MonthCard *c=data;
    gtk_widget_queue_draw(w);
    if(gdk_frame_clock_get_frame_time(clock)-c->started<220000) return G_SOURCE_CONTINUE;
    c->slide=0;
    month_release(c);
    return G_SOURCE_REMOVE;
}
static void month_stop(MonthCard *c) {
    if(c->slide) gtk_widget_remove_tick_callback(c->face,c->slide);
    c->slide=0;
    month_release(c);
}
static void month_height(MonthCard *c,int height) {
    int width;
    gtk_widget_get_size_request(c->bar,&width,NULL);
    gtk_widget_set_size_request(c->bar,width,height);
}
static void month_settled(GtkRevealer *reveal,GParamSpec *pspec G_GNUC_UNUSED,MonthCard *c) {
    if(!gtk_revealer_get_reveal_child(reveal) && !gtk_revealer_get_child_revealed(reveal))
        month_height(c,-1);
}
static void month_close(MonthCard *c) {
    c->pressed=FALSE;
    c->dismiss_button=0;
    if(c->outside) {
        GtkWidget *outside=c->outside;
        c->outside=NULL;
        gtk_widget_destroy(outside);
    }
    month_stop(c);
    gtk_style_context_remove_class(gtk_widget_get_style_context(c->center),"expanded");
    gtk_revealer_set_reveal_child(GTK_REVEALER(c->reveal),FALSE);
}
static gboolean month_dismiss(GtkWidget *w,GdkEventButton *ev,MonthCard *c) {
    // Finish the pointer grab before removing the dismiss layer.
    if(w!=c->outside) return TRUE;
    if(ev->type==GDK_BUTTON_PRESS) c->dismiss_button=ev->button;
    if(ev->type==GDK_BUTTON_RELEASE && c->dismiss_button==ev->button) month_close(c);
    return TRUE;
}
/* A non-keyboard layer catches a dismissal without stealing app focus.
 * Cut the actual clock allocation out of its input region. */
static void month_hole(MonthCard *c) {
    if(!c->outside || !gtk_widget_get_realized(c->outside)) return;
    GtkWindow *bar=GTK_WINDOW(c->bar);
    int width=gtk_widget_get_allocated_width(c->outside);
    int height=gtk_widget_get_allocated_height(c->outside);
    int bx=gtk_layer_get_anchor(bar,GTK_LAYER_SHELL_EDGE_LEFT)?
        gtk_layer_get_margin(bar,GTK_LAYER_SHELL_EDGE_LEFT):
        (width-gtk_widget_get_allocated_width(c->bar))/2;
    GtkAllocation center;
    gtk_widget_get_allocation(c->center,&center);
    cairo_rectangle_int_t screen={0,0,width,height};
    cairo_region_t *mask=cairo_region_create_rectangle(&screen);
    cairo_rectangle_int_t gap={bx+center.x,height-gtk_layer_get_margin(bar,GTK_LAYER_SHELL_EDGE_BOTTOM)-center.height,center.width,center.height};
    cairo_region_subtract_rectangle(mask,&gap);
    gdk_window_input_shape_combine_region(gtk_widget_get_window(c->outside),mask,0,0);
    /* Wayland applies input changes on the next surface commit. */
    gtk_widget_queue_draw_area(c->outside,0,0,1,1);
    cairo_region_destroy(mask);
}
static void month_outside(MonthCard *c) {
    c->outside=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *win=GTK_WINDOW(c->outside);
    gtk_widget_set_name(c->outside,"month-dismiss");
    gtk_layer_init_for_window(win);
    gtk_layer_set_namespace(win,"month-dismiss");
    gtk_layer_set_monitor(win,gtk_layer_get_monitor(GTK_WINDOW(c->bar)));
    gtk_layer_set_exclusive_zone(win,-1);
    gtk_layer_set_keyboard_mode(win,GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_layer(win,GTK_LAYER_SHELL_LAYER_TOP);
    for(int i=0;i<4;i++) gtk_layer_set_anchor(win,i,TRUE);
    gtk_widget_add_events(c->outside,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK);
    g_signal_connect(c->outside,"button-press-event",G_CALLBACK(month_dismiss),c);
    g_signal_connect(c->outside,"button-release-event",G_CALLBACK(month_dismiss),c);
    g_signal_connect_swapped(c->outside,"size-allocate",G_CALLBACK(month_hole),c);
    g_signal_connect_swapped(c->outside,"map",G_CALLBACK(month_hole),c);
    gtk_widget_show(c->outside);
}
static gboolean month_click(GtkWidget *w G_GNUC_UNUSED,GdkEvent *ev,MonthCard *c) {
    // Intercept before Waybar's native clock gestures. GDK sends an extra
    // double/triple press at the same spot, but only one release per click.
    if(ev->type!=GDK_BUTTON_PRESS && ev->type!=GDK_BUTTON_RELEASE &&
       ev->type!=GDK_2BUTTON_PRESS && ev->type!=GDK_3BUTTON_PRESS) return FALSE;
    if(ev->button.button!=GDK_BUTTON_PRIMARY) return FALSE;
    if(ev->type!=GDK_BUTTON_RELEASE) {
        c->pressed=TRUE;
        return TRUE;
    }
    if(!c->pressed) return TRUE;
    c->pressed=FALSE;
    if(gtk_revealer_get_reveal_child(GTK_REVEALER(c->reveal))) month_close(c);
    else {
        month_height(c,172+gtk_widget_get_allocated_height(c->button));
        gtk_style_context_add_class(gtk_widget_get_style_context(c->center),"expanded");
        c->month=-1;
        c->delta=0;
        gtk_widget_queue_draw(c->face);
        gtk_revealer_set_reveal_child(GTK_REVEALER(c->reveal),TRUE);
        month_outside(c);
    }
    return TRUE;
}
static gboolean month_scroll(GtkWidget *w G_GNUC_UNUSED,GdkEventScroll *ev,MonthCard *c) {
    if(!gtk_revealer_get_reveal_child(GTK_REVEALER(c->reveal))) return FALSE;
    int change=0;
    if(ev->direction==GDK_SCROLL_SMOOTH) {
        if(ev->is_stop || ev->time-c->last_scroll>240 || ev->delta_y*c->delta<0) c->delta=0;
        c->last_scroll=ev->time;
        c->delta+=ev->delta_y;
        if(fabs(c->delta)<1.) return TRUE;
        change=c->delta>0?1:-1;
        c->delta=0;
    } else if(ev->direction==GDK_SCROLL_UP) change=-1;
    else if(ev->direction==GDK_SCROLL_DOWN) change=1;
    if(change) {
        int now=this_month();
        int from=c->month<0?now:c->month;
        int to=CLAMP(from+change,12,119999);
        if(to==from) return TRUE;
        cairo_surface_t *frame=month_image(c);
        month_release(c);
        c->month=to==now?-1:to;
        c->outgoing=frame;
        c->incoming=month_image(c);
        c->direction=change;
        c->started=g_get_monotonic_time();
        if(!c->slide) c->slide=gtk_widget_add_tick_callback(c->face,month_tick,c,NULL);
        gtk_widget_queue_draw(c->face);
    }
    return TRUE;
}
static void month_attach(MonthCard *c,GtkWidget *bar,GtkWidget **sections) {
    GtkWidget *center=sections[1];
    if(!GTK_IS_BOX(center)) return;
    GList *kids=gtk_container_get_children(GTK_CONTAINER(center));
    if(!kids) return;
    GtkWidget *clock=kids->data;
    g_list_free(kids);
    if(gtk_layer_auto_exclusive_zone_is_enabled(GTK_WINDOW(bar)))
        gtk_layer_set_exclusive_zone(GTK_WINDOW(bar),gtk_widget_get_allocated_height(bar));
    for(int i=0;i<3;i++) gtk_widget_set_valign(sections[i],GTK_ALIGN_END);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(center),GTK_ORIENTATION_VERTICAL);
    gtk_box_set_homogeneous(GTK_BOX(center),FALSE);
    gtk_box_set_spacing(GTK_BOX(center),0);
    gtk_box_set_child_packing(GTK_BOX(center),clock,FALSE,TRUE,0,GTK_PACK_END);
    c->bar=bar; c->center=center;
    c->button=g_object_ref(clock);
    c->reveal=g_object_ref_sink(gtk_revealer_new());
    gtk_revealer_set_transition_type(GTK_REVEALER(c->reveal),GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
    gtk_revealer_set_transition_duration(GTK_REVEALER(c->reveal),220);
    gtk_box_pack_start(GTK_BOX(center),c->reveal,FALSE,TRUE,0);
    c->face=gtk_drawing_area_new();
    gtk_widget_set_size_request(c->face,198,172);
    gtk_container_add(GTK_CONTAINER(c->reveal),c->face);
    gtk_widget_add_events(c->face,GDK_SCROLL_MASK|GDK_SMOOTH_SCROLL_MASK);
    gtk_widget_add_events(clock,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|GDK_SCROLL_MASK|GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(c->face,"draw",G_CALLBACK(month_draw),c);
    g_signal_connect(c->face,"scroll-event",G_CALLBACK(month_scroll),c);
    g_signal_connect(clock,"event",G_CALLBACK(month_click),c);
    g_signal_connect(clock,"scroll-event",G_CALLBACK(month_scroll),c);
    g_signal_connect_swapped(bar,"unmap",G_CALLBACK(month_close),c);
    g_signal_connect(c->reveal,"notify::child-revealed",G_CALLBACK(month_settled),c);
    gtk_widget_show_all(c->reveal);
}
static void month_clear(MonthCard *c) {
    if(!c->button) return;
    g_signal_handlers_disconnect_by_data(c->bar,c);
    if(c->outside) gtk_widget_destroy(c->outside);
    month_stop(c);
    g_signal_handlers_disconnect_by_data(c->button,c);
    g_signal_handlers_disconnect_by_data(c->reveal,c);
    gtk_widget_destroy(c->reveal);
    g_clear_object(&c->reveal);
    g_clear_object(&c->button);
}
