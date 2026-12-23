#include "circle.h"
static void tray_changed(GObject *obj,GParamSpec *ps G_GNUC_UNUSED,gpointer data G_GNUC_UNUSED) {
    g_object_set_data(obj,"circle-art",NULL);
}
/* This Electron bitmap is supplied without an icon name. Match the
 * artwork only, since other apps share the same chrome_status_icon_1 ID. */
static GdkPixbuf *tray_bitmap_override(GdkPixbuf *source) {
    char *hash=g_compute_checksum_for_data(G_CHECKSUM_SHA256,
        gdk_pixbuf_read_pixels(source),gdk_pixbuf_get_byte_length(source));
    gboolean chatgpt=g_str_equal(hash,"625cae71339420880b5c17f9bea2d3c695b6ae97426b46e1071a00e5e30eb982");
    g_free(hash);
    if(!chatgpt) return NULL;
    return gtk_icon_theme_load_icon(gtk_icon_theme_get_default(),"chatgpt",48,0,NULL);
}
static gboolean tray_circle(GtkWidget *widget,cairo_t *cr,gpointer unused G_GNUC_UNUSED) {
    int w=gtk_widget_get_allocated_width(widget),h=gtk_widget_get_allocated_height(widget);
    if(w<2 || h<2 || g_object_get_data(G_OBJECT(widget),"render-source")) return FALSE;
    cairo_surface_t *art=g_object_get_data(G_OBJECT(widget),"circle-art");
    if(!art) {
        cairo_surface_t *source=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,w*2,h*2);
        cairo_surface_set_device_scale(source,2,2);
        cairo_t *ctx=cairo_create(source);
        g_object_set_data(G_OBJECT(widget),"render-source",GINT_TO_POINTER(1));
        gtk_widget_draw(widget,ctx);
        g_object_set_data(G_OBJECT(widget),"render-source",NULL);
        cairo_destroy(ctx);
        cairo_surface_set_device_scale(source,1,1);
        GdkPixbuf *pix=gdk_pixbuf_get_from_surface(source,0,0,w*2,h*2);
        cairo_surface_destroy(source);
        if(!pix) return FALSE;
        GdkPixbuf *override=tray_bitmap_override(pix);
        art=native_circle(override ? override : pix);
        g_clear_object(&override);
        g_object_unref(pix);
        if(!art) return FALSE;
        g_object_set_data_full(G_OBJECT(widget),"circle-art",art,(GDestroyNotify)cairo_surface_destroy);
    }
    const GdkRGBA ring={69./255,71./255,90./255,1.};
    paint_circle(cr,art,w,h,&ring);
    return TRUE;
}
static void style_tray_image(GtkWidget *widget,gpointer unused G_GNUC_UNUSED) {
    if(GTK_IS_CONTAINER(widget)) gtk_container_foreach(GTK_CONTAINER(widget),style_tray_image,NULL);
    if(!GTK_IS_IMAGE(widget) || g_object_get_data(G_OBJECT(widget),"styled-circle")) return;
    g_object_set_data(G_OBJECT(widget),"styled-circle",GINT_TO_POINTER(1));
    g_signal_connect(widget,"draw",G_CALLBACK(tray_circle),NULL);
    g_signal_connect(widget,"notify",G_CALLBACK(tray_changed),NULL);
}
/* Keep Waybar's tray container and its StatusNotifierItem event boxes intact.
 * A clipped viewport controls the surface size; extra items wrap upwards. */
static GtkWidget *find_tray(GtkWidget *widget) {
    if (GTK_IS_BOX(widget) && !strcmp(gtk_widget_get_name(widget),"tray")) return widget;
    if (!GTK_IS_CONTAINER(widget)) return NULL;
    GList *children=gtk_container_get_children(GTK_CONTAINER(widget));
    GtkWidget *found=NULL;
    for (GList *it=children;it && !found;it=it->next) found=find_tray(it->data);
    g_list_free(children);
    return found;
}

/* Save the painted tray while the items still exist. Waybar removes the last
 * item before the closing animation starts. */
static gboolean paint_tray(GtkWidget *view G_GNUC_UNUSED,cairo_t *cr,Music *m) {
    if (m->tray_closing && m->tray_snapshot) {
        cairo_set_source_surface(cr,m->tray_snapshot,0,0);
        cairo_paint(cr);
        return TRUE;
    }
    return FALSE;
}

static gboolean snapshot_tray(GtkWidget *view,cairo_t *cr G_GNUC_UNUSED,Music *m) {
    if (m->tray_closing || g_object_get_data(G_OBJECT(view),"capturing")) return FALSE;
    GList *items=gtk_container_get_children(GTK_CONTAINER(m->tray_box));
    gboolean visible=FALSE;
    for (GList *it=items;it;it=it->next) visible |= gtk_widget_get_visible(it->data);
    g_list_free(items);
    if (!visible) return FALSE;
    int w=gtk_widget_get_allocated_width(view),h=gtk_widget_get_allocated_height(view);
    int scale=gtk_widget_get_scale_factor(view);
    if (w<2 || h<2) return FALSE;
    if(!m->tray_snapshot || cairo_image_surface_get_width(m->tray_snapshot)!=w*scale ||
       cairo_image_surface_get_height(m->tray_snapshot)!=h*scale){
        g_clear_pointer(&m->tray_snapshot,cairo_surface_destroy);
        m->tray_snapshot=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,w*scale,h*scale);
    }
    cairo_surface_set_device_scale(m->tray_snapshot,scale,scale);
    cairo_t *copy=cairo_create(m->tray_snapshot);
    cairo_set_operator(copy,CAIRO_OPERATOR_CLEAR);cairo_paint(copy);
    cairo_set_operator(copy,CAIRO_OPERATOR_OVER);
    g_object_set_data(G_OBJECT(view),"capturing",GINT_TO_POINTER(1));
    gtk_widget_draw(view,copy);
    g_object_set_data(G_OBJECT(view),"capturing",NULL);
    cairo_destroy(copy);
    return FALSE;
}

static gboolean close_frame(GtkWidget *bar G_GNUC_UNUSED,GdkFrameClock *clock,gpointer data) {
    Music *m=data;
    double t=CLAMP((gdk_frame_clock_get_frame_time(clock)-m->tray_exit_start)/220000.,0.,1.);
    double progress=row_ease(t);
    int offset=(int)round(m->tray_exit_width*progress);
    m->tray_width=m->tray_exit_width-offset;
    position(m,m->motion_width);
    gtk_layer_set_margin(GTK_WINDOW(m->tray_window),RIGHT,m->tray_exit_margin-offset);
    gtk_widget_set_opacity(m->tray_view,1.-progress);
    if (t<1.) return G_SOURCE_CONTINUE;
    gtk_widget_hide(m->tray_window);
    gtk_revealer_set_reveal_child(GTK_REVEALER(m->tray_reveal),FALSE);
    m->tray_exit_tick=0;
    m->tray_closing=FALSE;
    return G_SOURCE_REMOVE;
}

/* Animate the reserved space on the main bar independently of the tray
 * surface's asynchronous configure and allocation events. */
static gboolean enter_frame(GtkWidget *bar G_GNUC_UNUSED,GdkFrameClock *clock,gpointer data) {
    Music *m=data;
    double t=CLAMP((gdk_frame_clock_get_frame_time(clock)-m->tray_entry_start)/220000.,0.,1.);
    double progress=m->tray_entry_from ? row_ease(t) : 1.-(1.-t)*(1.-t)*(1.-t);
    int width=m->tray_entry_from+(int)round((m->tray_target-m->tray_entry_from)*progress);
    if (m->tray_width!=width) {
        m->tray_width=width;
        if (m->tray_entry_from>0) {
            int height;
            gtk_widget_get_size_request(m->tray_view,NULL,&height);
            gtk_widget_set_size_request(m->tray_view,width,height);
        }
        position(m,m->motion_width);
    }
    if (t<1.) return G_SOURCE_CONTINUE;
    m->tray_entry_tick=0;
    return G_SOURCE_REMOVE;
}

static gboolean resize_tray(gpointer data) {
    Music *m=data;
    m->tray_idle=0;
    GList *items=gtk_container_get_children(GTK_CONTAINER(m->tray_box));
    int count=0;
    for (GList *it=items;it;it=it->next)
        if (gtk_widget_get_visible(it->data)) count++;
    g_list_free(items);
    int height=gtk_widget_get_allocated_height(m->section[2]);
    int rows=m->tray_hover && count ? (count+2)/3 : 1;
    int width=MIN(count,3)*28;
    if (count) {
        if (m->tray_exit_tick) {
            gtk_widget_remove_tick_callback(m->bar,m->tray_exit_tick);
            m->tray_exit_tick=0;
            m->tray_closing=FALSE;
        }
        if (width!=m->tray_target) {
            m->tray_target=width;
            if(m->showing) fit_bar(m);
            m->tray_entry_from=m->tray_width;
            m->tray_entry_start=g_get_monotonic_time();
            if (!m->tray_entry_tick)
                m->tray_entry_tick=gtk_widget_add_tick_callback(m->bar,enter_frame,m,NULL);
        }
        gtk_widget_set_opacity(m->tray_view,1.);
        int visible=m->tray_entry_tick && m->tray_entry_from>0 ? m->tray_width : width;
        gtk_widget_set_size_request(m->tray_view,visible,height*rows);
        gtk_widget_show(m->tray_window);
        gtk_revealer_set_reveal_child(GTK_REVEALER(m->tray_reveal),TRUE);
    } else if (gtk_widget_get_visible(m->tray_window) && !m->tray_closing) {
        m->tray_hover=FALSE;
        if (m->tray_entry_tick) {
            gtk_widget_remove_tick_callback(m->bar,m->tray_entry_tick);
            m->tray_entry_tick=0;
        }
        m->tray_target=0;
        if(m->showing) fit_bar(m);
        m->tray_closing=TRUE;
        m->tray_exit_width=m->tray_width;
        m->tray_exit_margin=gtk_layer_get_margin(GTK_WINDOW(m->tray_window),RIGHT);
        m->tray_exit_start=g_get_monotonic_time();
        gtk_widget_queue_draw(m->tray_view);
        m->tray_exit_tick=gtk_widget_add_tick_callback(m->bar,close_frame,m,NULL);
    }
    return G_SOURCE_REMOVE;
}
static void queue_tray(Music *m) {
    if (!m->tray_idle) m->tray_idle=g_idle_add(resize_tray,m);
}
static void tray_allocated(GtkWidget *box,GtkAllocation *area,Music *m) {
    GList *items=gtk_container_get_children(GTK_CONTAINER(box));
    int height=gtk_widget_get_allocated_height(m->section[2]),i=0;
    int view_height=gtk_widget_get_allocated_height(m->tray_view);
    int count=0;
    for (GList *it=items;it;it=it->next) count+=!!gtk_widget_get_visible(it->data);
    for (GList *it=items;it;it=it->next) {
        GtkWidget *item=it->data;
        if (!gtk_widget_get_visible(item)) continue;
        int row=i/3,col=i%3;
        /* The viewport already contributes the 1px outline on all sides. */
        int row_count=MIN(3,count-row*3);
        int inset=14*(MIN(count,3)-row_count)-1;
        GtkAllocation slot={area->x+inset+28*col,area->y+view_height-1-(row+1)*height,28,height};
        style_tray_image(item,NULL);
        gtk_widget_size_allocate(item,&slot);
        i++;
    }
    g_list_free(items);
    queue_tray(m);
}
static gboolean tray_cross(GtkWidget *w G_GNUC_UNUSED,GdkEventCrossing *e,Music *m) {
    if (e->detail!=GDK_NOTIFY_INFERIOR && e->mode==GDK_CROSSING_NORMAL) {
        m->tray_hover=e->type==GDK_ENTER_NOTIFY;
        gtk_widget_queue_resize(m->tray_box);
        queue_tray(m);
    }
    return FALSE;
}
static gboolean check_tray(gpointer data) {
    Music *m=data;
    // Visible changes already trigger allocation. Only probe unmapped trays
    // where gtk_box_pack_start can bypass the container's add signal.
    if(!gtk_widget_get_visible(m->tray_window)){
        GList *items=gtk_container_get_children(GTK_CONTAINER(m->tray_box));
        for(GList *it=items;it;it=it->next)
            if(gtk_widget_get_visible(it->data)){queue_tray(m);break;}
        g_list_free(items);
    }
    return G_SOURCE_CONTINUE;
}
static void tray_visibility(GtkWidget *window,GParamSpec *pspec G_GNUC_UNUSED, Music *m) {
    if (gtk_widget_get_visible(window))
        g_clear_handle_id(&m->tray_watch,g_source_remove);
    else if (!m->tray_watch)
        m->tray_watch = g_timeout_add_seconds(1,check_tray,m);
}
static void start_tray(Music *m) {
    m->tray_box=find_tray(m->bar);
    if (!m->tray_box) return;
    m->tray_parent=g_object_ref(gtk_widget_get_parent(m->tray_box));
    m->tray_window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *w=GTK_WINDOW(m->tray_window), *bar=GTK_WINDOW(m->bar);
    gtk_widget_set_name(m->tray_window,"waybar-tray");
    gtk_layer_init_for_window(w);
    gtk_layer_set_namespace(w,"waybar-tray");
    gtk_layer_set_monitor(w,gtk_layer_get_monitor(bar));
    gtk_layer_set_layer(w,gtk_layer_get_layer(bar));
    gtk_layer_set_anchor(w,RIGHT,TRUE);
    gtk_layer_set_anchor(w,BOTTOM,TRUE);
    gtk_layer_set_margin(w,BOTTOM,gtk_layer_get_margin(bar,BOTTOM));
    gtk_layer_set_exclusive_zone(w,-1);
    gtk_window_set_resizable(w,FALSE);
    m->tray_reveal=gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(m->tray_reveal),GTK_REVEALER_TRANSITION_TYPE_SLIDE_LEFT);
    gtk_revealer_set_transition_duration(GTK_REVEALER(m->tray_reveal),220);
    gtk_container_add(GTK_CONTAINER(w),m->tray_reveal);
    m->tray_view=gtk_scrolled_window_new(NULL,NULL);
    gtk_widget_set_name(m->tray_view,"tray-panel");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(m->tray_view),GTK_POLICY_EXTERNAL,GTK_POLICY_EXTERNAL);
    gtk_scrolled_window_set_kinetic_scrolling(GTK_SCROLLED_WINDOW(m->tray_view),FALSE);
    gtk_container_add(GTK_CONTAINER(m->tray_reveal),m->tray_view);
    g_object_ref(m->tray_box);
    gtk_container_remove(GTK_CONTAINER(m->tray_parent),m->tray_box);
    gtk_container_add(GTK_CONTAINER(m->tray_view),m->tray_box);
    gtk_widget_show_all(m->tray_reveal);
    g_signal_connect(m->tray_view,"draw",G_CALLBACK(paint_tray),m);
    g_signal_connect_after(m->tray_view,"draw",G_CALLBACK(snapshot_tray),m);
    g_signal_connect_after(m->tray_box,"size-allocate",G_CALLBACK(tray_allocated),m);
    g_signal_connect_swapped(m->tray_box,"add",G_CALLBACK(queue_tray),m);
    g_signal_connect_swapped(m->tray_box,"remove",G_CALLBACK(queue_tray),m);
    /* A packed item can arrive while the entire surface is unmapped. */
    gtk_widget_add_events(m->tray_window,GDK_ENTER_NOTIFY_MASK|GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(w,"enter-notify-event",G_CALLBACK(tray_cross),m);
    g_signal_connect(w,"leave-notify-event",G_CALLBACK(tray_cross),m);
    g_signal_connect(w,"notify::visible",G_CALLBACK(tray_visibility),m);
    tray_visibility(GTK_WIDGET(w),NULL,m);
    queue_tray(m);
}
static void stop_tray(Music *m) {
    if (!m->tray_window) return;
    if (m->tray_entry_tick) gtk_widget_remove_tick_callback(m->bar,m->tray_entry_tick);
    if (m->tray_exit_tick) gtk_widget_remove_tick_callback(m->bar,m->tray_exit_tick);
    g_clear_pointer(&m->tray_snapshot,cairo_surface_destroy);
    if (m->tray_watch) g_source_remove(m->tray_watch);
    if (m->tray_idle) g_source_remove(m->tray_idle);
    g_signal_handlers_disconnect_by_data(m->tray_box,m);
    g_signal_handlers_disconnect_by_data(m->tray_reveal,m);
    g_signal_handlers_disconnect_by_data(m->tray_window,m);
    gtk_container_remove(GTK_CONTAINER(gtk_widget_get_parent(m->tray_box)),m->tray_box);
    gtk_container_add(GTK_CONTAINER(m->tray_parent),m->tray_box);
    g_object_unref(m->tray_box);
    g_object_unref(m->tray_parent);
    gtk_widget_destroy(m->tray_window);
}
