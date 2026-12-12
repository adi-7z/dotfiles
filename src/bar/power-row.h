/* Paint in the original section so its size and blur mask never change. */
typedef struct {
    GtkWidget *bar,*row,*trigger,*shield;
    guint tick;
    gint64 started;
    double fraction,origin;
    int hover,down;
    guint dismiss_button;
    GdkCursor *pointer;
    double tint[5],initial[5];
    gint64 hover_start;
    gboolean *dirty;
} PowerRow;
static const char *power_actions[]={"logout","lock","sleep","restart","shutdown"};
static const char *power_glyphs[]={"󰍃","","󰤄","",""};
static const unsigned power_colors[]={0xcba6f7,0x89b4fa,0x94e2d5,0xfab387,0xf38ba8};
static int power_inset(PowerRow *p) {
    return lround(MAX(0,gtk_widget_get_allocated_width(p->row)-222)*p->fraction);
}
static unsigned power_mix(unsigned a,unsigned b,double t) {
    unsigned out=0;
    for(int k=0;k<=16;k+=8)
        out|=(unsigned)lround(((a>>k)&255)*(1-t)+((b>>k)&255)*t)<<k;
    return out;
}
static void power_child(GtkWidget *child,gpointer data) {
    gtk_container_propagate_draw(GTK_CONTAINER(gtk_widget_get_parent(child)),child,data);
}
static gboolean power_paint(GtkWidget *row,cairo_t *cr,PowerRow *p) {
    if(p->fraction<=0) return FALSE;
    int w=gtk_widget_get_allocated_width(row),h=gtk_widget_get_allocated_height(row);
    int inset=power_inset(p);
    w-=inset;
    double step=(w-2.)/5.,height=h-6,r=height/2.;
    GtkStyleContext *ctx=gtk_widget_get_style_context(row);
    gtk_render_background(ctx,cr,inset,0,w,h);
    gtk_render_frame(ctx,cr,inset,0,w,h);
    if(p->fraction<1) {
        cairo_save(cr);
        cairo_arc(cr,inset+r+3,h/2.,r+3,G_PI_2,3*G_PI_2);
        cairo_line_to(cr,inset+w,0);
        cairo_line_to(cr,inset+w,h);
        cairo_clip(cr);
        cairo_rectangle(cr,inset,0,w*(1-p->fraction),h);
        cairo_clip(cr);
        gtk_container_foreach(GTK_CONTAINER(row),power_child,cr);
        cairo_restore(cr);
    }
    cairo_translate(cr,inset,0);
    PangoLayout *layout=pango_cairo_create_layout(cr);
    double sx,sy;
    cairo_surface_get_device_scale(cairo_get_target(cr),&sx,&sy);
    for(int i=0;i<5;i++) {
        double x=1+(i+.5)*step;
        double t=CLAMP((p->fraction*w-(w-x-step/2))/step,0.,1.);
        if(t<=0) continue;
        double left=round(x-step/2)+2,right=round(x+step/2)-2;
        left=right-(right-left)*t;
        double radius=MIN(r,(right-left)/2.);
        cairo_save(cr);
        cairo_new_path(cr);
        cairo_arc(cr,left+radius,h/2.,radius,G_PI_2,3*G_PI_2);
        cairo_arc(cr,right-radius,h/2.,radius,-G_PI_2,G_PI_2);
        cairo_close_path(cr);
        card_ink(cr,power_mix(0x313244,power_colors[i],p->tint[i]));
        cairo_fill(cr);
        if(t>.55) {
            cairo_push_group(cr);
            card_font(layout,i==2?"JetBrainsMonoNL Nerd Font Propo 16px":
                                  "JetBrainsMonoNL Nerd Font Propo 15px");
            pango_layout_set_text(layout,power_glyphs[i],-1);
            PangoRectangle ink;
            pango_layout_get_extents(layout,&ink,NULL);
            double tx=(left+right)/2.-(ink.x+ink.width*.5)/PANGO_SCALE;
            double ty=h/2.-(ink.y+ink.height*.5)/PANGO_SCALE;
            card_ink(cr,power_mix(power_colors[i],0x1e1e2e,p->tint[i]));
            cairo_move_to(cr,round(tx*sx)/sx,round(ty*sy)/sy);
            pango_cairo_show_layout(cr,layout);
            cairo_pop_group_to_source(cr);
            cairo_paint_with_alpha(cr,(t-.55)/.45);
        }
        cairo_restore(cr);
    }
    g_object_unref(layout);
    return TRUE;
}
static gboolean power_frame(GtkWidget *row,GdkFrameClock *clock,gpointer data) {
    PowerRow *p=data;
    double t=CLAMP((gdk_frame_clock_get_frame_time(clock)-p->started)/220000.,0.,1.);
    int old=power_inset(p);
    p->fraction=p->origin+((p->shield?1.:0.)-p->origin)*t*t*(3-2*t);
    if(old!=power_inset(p)) *p->dirty=TRUE;
    double fade=CLAMP((gdk_frame_clock_get_frame_time(clock)-p->hover_start)/145000.,0.,1.);
    for(int i=0;i<5;i++) p->tint[i]=p->initial[i]+((p->hover==i)-p->initial[i])*row_ease(fade);
    gtk_widget_queue_draw(row);
    if(t<1 || fade<1) return G_SOURCE_CONTINUE;
    p->tick=0;
    return G_SOURCE_REMOVE;
}
static void power_transition(PowerRow *p) {
    p->hover=p->down=-1;
    p->dismiss_button=0;
    memcpy(p->initial,p->tint,sizeof p->initial);
    p->hover_start=g_get_monotonic_time();
    p->origin=p->fraction;
    p->started=g_get_monotonic_time();
    if(!p->tick) p->tick=gtk_widget_add_tick_callback(p->row,power_frame,p,NULL);
}
static void power_close(PowerRow *p) {
    if(!p->shield) return;
    GtkWidget *shield=p->shield;
    p->shield=NULL;
    gtk_widget_destroy(shield);
    power_transition(p);
}
static int power_hit(PowerRow *p,double x,double y) {
    GtkWindow *bar=GTK_WINDOW(p->bar);
    int bx=gtk_layer_get_anchor(bar,GTK_LAYER_SHELL_EDGE_LEFT)?
        gtk_layer_get_margin(bar,GTK_LAYER_SHELL_EDGE_LEFT):
        (gtk_widget_get_allocated_width(p->shield)-gtk_widget_get_allocated_width(p->bar))/2;
    int dx,dy;
    if(!gtk_widget_translate_coordinates(p->row,p->bar,0,0,&dx,&dy)) return -1;
    x-=bx+dx+1+power_inset(p);
    y-=gtk_widget_get_allocated_height(p->shield)-gtk_layer_get_margin(bar,GTK_LAYER_SHELL_EDGE_BOTTOM)
        -gtk_widget_get_allocated_height(p->bar)+dy;
    double step=(gtk_widget_get_allocated_width(p->row)-power_inset(p)-2.)/5.;
    if(x<0 || x>=step*5 || y<3 || y>=gtk_widget_get_allocated_height(p->row)-3 ||
       fmod(x,step)<2 || fmod(x,step)>=step-2) return -1;
    return (int)(x/step);
}
static gboolean power_motion(GtkWidget *w,GdkEventMotion *e,PowerRow *p) {
    int i=power_hit(p,e->x,e->y);
    if(i!=p->hover) {
        gdk_window_set_cursor(gtk_widget_get_window(w),i>=0?p->pointer:NULL);
        memcpy(p->initial,p->tint,sizeof p->initial);
        p->hover_start=g_get_monotonic_time();
        p->hover=i;
        if(!p->tick) p->tick=gtk_widget_add_tick_callback(p->row,power_frame,p,NULL);
    }
    return TRUE;
}
static gboolean power_click(GtkWidget *w,GdkEventButton *e,PowerRow *p) {
    if(w!=p->shield) return TRUE;
    int i=power_hit(p,e->x,e->y);
    /* Let the dismissal surface finish its pointer sequence before unmapping.
     * Never pass the release through to the bar or the window underneath. */
    if(e->type==GDK_BUTTON_PRESS) {
        p->down=-1;
        if(i<0 || e->button!=1) p->dismiss_button=e->button;
        else if(p->fraction>=1 && (i!=4 || g_get_monotonic_time()-p->started>400000)) p->down=i;
    } else if(e->type==GDK_BUTTON_RELEASE) {
        if(p->dismiss_button) {
            if(e->button==p->dismiss_button) power_close(p);
            return TRUE;
        }
        int down=p->down;
        p->down=-1;
        if(i>=0 && down==i && e->button==1) {
            power_close(p);
            char *script=g_build_filename(g_get_user_config_dir(),"waybar","scripts","power-menu.sh",NULL);
            char *argv[]={script,(char *)power_actions[i],NULL};
            GError *err=NULL;
            if(!g_spawn_async(NULL,argv,NULL,0,NULL,NULL,NULL,&err)) {
                g_warning("Power action: %s",err->message);
                g_error_free(err);
            }
            g_free(script);
        }
    }
    return TRUE;
}
/* Each press on the power event box is independent of previous releases
 * and of gesture state on the other layer surface. */
static gboolean power_open(GtkWidget *w G_GNUC_UNUSED,GdkEvent *event,PowerRow *p) {
    if(event->type!=GDK_BUTTON_PRESS || event->button.button!=GDK_BUTTON_PRIMARY)
        return FALSE;
    if(p->shield) return TRUE;
    p->shield=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *win=GTK_WINDOW(p->shield);
    gtk_widget_set_name(p->shield,"month-dismiss");
    gtk_layer_init_for_window(win);
    gtk_layer_set_namespace(win,"power-dismiss");
    gtk_layer_set_monitor(win,gtk_layer_get_monitor(GTK_WINDOW(p->bar)));
    gtk_layer_set_exclusive_zone(win,-1);
    gtk_layer_set_keyboard_mode(win,GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_layer(win,GTK_LAYER_SHELL_LAYER_TOP);
    for(int i=0;i<4;i++) gtk_layer_set_anchor(win,i,TRUE);
    gtk_widget_add_events(p->shield,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|GDK_POINTER_MOTION_MASK);
    g_signal_connect(win,"button-press-event",G_CALLBACK(power_click),p);
    g_signal_connect(win,"button-release-event",G_CALLBACK(power_click),p);
    g_signal_connect(win,"motion-notify-event",G_CALLBACK(power_motion),p);
    power_transition(p);
    gtk_widget_show(p->shield);
    return TRUE;
}
static void power_find(GtkWidget *w,gpointer data) {
    PowerRow *p=data;
    if(g_str_equal(gtk_widget_get_name(w),"custom-power"))
        p->trigger=gtk_widget_get_ancestor(w,GTK_TYPE_EVENT_BOX);
    else if(GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w),power_find,p);
}
static void power_cursor(GtkWidget *w,PowerRow *p) {
    if(gtk_widget_get_has_window(w) && gtk_widget_get_realized(w))
        gdk_window_set_cursor(gtk_widget_get_window(w),p->pointer);
}
static void power_attach(PowerRow *p,GtkWidget *bar,GtkWidget *row,gboolean *dirty) {
    p->dirty=dirty;
    if(!row) return;
    power_find(row,p);
    if(!p->trigger) {g_warning("Missing Waybar power trigger"); return;}
    p->bar=bar;
    p->row=g_object_ref(row);
    g_object_ref(p->trigger);
    gtk_widget_add_events(p->trigger,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK);
    gtk_widget_set_has_tooltip(p->trigger,FALSE);
    GdkDisplay *display=gtk_widget_get_display(bar);
    p->pointer=gdk_cursor_new_from_name(display,"pointer");
    if(!p->pointer) p->pointer=gdk_cursor_new_for_display(display,GDK_HAND2);
    g_signal_connect(p->trigger,"realize",G_CALLBACK(power_cursor),p);
    power_cursor(p->trigger,p);
    g_signal_connect(p->trigger,"event",G_CALLBACK(power_open),p);
    g_signal_connect(row,"draw",G_CALLBACK(power_paint),p);
    g_signal_connect_swapped(bar,"unmap",G_CALLBACK(power_close),p);
}
static void power_clear(PowerRow *p) {
    if(!p->row) return;
    if(p->shield) gtk_widget_destroy(p->shield);
    if(p->tick) gtk_widget_remove_tick_callback(p->row,p->tick);
    g_signal_handlers_disconnect_by_data(p->bar,p);
    g_signal_handlers_disconnect_by_data(p->trigger,p);
    g_signal_handlers_disconnect_by_data(p->row,p);
    g_clear_object(&p->pointer);
    power_cursor(p->trigger,p);
    g_clear_object(&p->trigger);
    g_clear_object(&p->row);
}
