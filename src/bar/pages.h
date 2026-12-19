/* Let native Niri buttons own events and layout. Draw a single moving selection. */
typedef struct {
    GtkWidget *box;
    GHashTable *paths;
    cairo_path_t *old, *next;
    double x, from, target, alpha, from_alpha;
    gint64 start;
    guint tick;
} Pages;

static GtkWidget *page_label(GtkWidget *w) {
    if (GTK_IS_LABEL(w)) return w;
    if (!GTK_IS_CONTAINER(w)) return NULL;
    GList *list=gtk_container_get_children(GTK_CONTAINER(w));
    GtkWidget *label=NULL;
    for(GList *it=list; it && !label; it=it->next) label=page_label(it->data);
    g_list_free(list);
    return label;
}

/* Cache the vector outlines in normalized coordinates, independent of bearings. */
static cairo_path_t *page_path(Pages *p,GtkWidget *label) {
    const char *text=gtk_label_get_text(GTK_LABEL(label));
    cairo_path_t *path=g_hash_table_lookup(p->paths,text);
    if(path || !*text) return path;
    PangoLayout *layout=gtk_widget_create_pango_layout(label,text);
    PangoFontDescription *font=pango_font_description_from_string("JetBrainsMonoNL Nerd Font Propo 64px");
    pango_layout_set_font_description(layout,font);
    pango_font_description_free(font);
    cairo_surface_t *surface=cairo_recording_surface_create(CAIRO_CONTENT_ALPHA,NULL);
    cairo_t *cr=cairo_create(surface);
    pango_cairo_layout_path(cr,layout);
    double x1,y1,x2,y2;
    cairo_fill_extents(cr,&x1,&y1,&x2,&y2);
    double span=MAX(x2-x1,y2-y1);
    if(span>0) {
        cairo_translate(cr,(x1+x2)/2.,(y1+y2)/2.);
        cairo_scale(cr,span,span);
        path=cairo_copy_path(cr);
        g_hash_table_insert(p->paths,g_strdup(text),path);
    }
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    g_object_unref(layout);
    return path;
}

#define PAGE_DURATION 220000
static gboolean page_frame(GtkWidget *box,GdkFrameClock *clock,gpointer data) {
    Pages *p=data;
    gtk_widget_queue_draw(box);
    if(gdk_frame_clock_get_frame_time(clock)-p->start<PAGE_DURATION) return G_SOURCE_CONTINUE;
    p->tick=0;
    return G_SOURCE_REMOVE;
}

static gboolean draw_pages(GtkWidget *box,cairo_t *cr,gpointer data) {
    Pages *p=data;
    GList *buttons=gtk_container_get_children(GTK_CONTAINER(box));
    GtkWidget *selected=NULL;
    double dest=0,cy=gtk_widget_get_allocated_height(box)/2.;
    cairo_save(cr);
    for(GList *it=buttons;it;it=it->next) {
        GtkWidget *b=it->data;
        int x,y;
        if(!gtk_widget_get_mapped(b) || !gtk_widget_translate_coordinates(b,box,0,0,&x,&y)) continue;
        double cx=x+gtk_widget_get_allocated_width(b)/2.;
        GtkStyleContext *style=gtk_widget_get_style_context(b);
        if(gtk_style_context_has_class(style,"active")) {
            selected=b;
            dest=cx;
        }
        gboolean hover=gtk_widget_get_state_flags(b)&GTK_STATE_FLAG_PRELIGHT;
        if(gtk_style_context_has_class(style,"urgent")) cairo_set_source_rgb(cr,0.953,0.545,0.659);
        else if(hover) cairo_set_source_rgb(cr,0.804,0.839,0.957);
        else cairo_set_source_rgb(cr,0.498,0.518,0.612);
        cairo_arc(cr,cx,cy,hover?2.3:1.75,0,2*G_PI);
        cairo_fill(cr);
    }
    g_list_free(buttons);
    GtkWidget *label=selected?page_label(selected):NULL;
    cairo_path_t *icon=label?page_path(p,label):NULL;
    if(!icon) { cairo_restore(cr); return FALSE; }
    gint64 now=gdk_frame_clock_get_frame_time(gtk_widget_get_frame_clock(box));
    if(!p->next) {
        p->x=p->target=dest;
        p->next=icon;
        p->alpha=1.;
    } else if(p->target!=dest || p->next!=icon) {
        if(!p->tick || now-p->start>=PAGE_DURATION/2) p->old=p->next;
        p->from_alpha=p->alpha;
        p->from=p->x;
        p->target=dest;
        p->next=icon;
        p->start=now;
        if(!p->tick) p->tick=gtk_widget_add_tick_callback(box,page_frame,p,NULL);
    }
    double t=p->tick?(now-p->start)/(double)PAGE_DURATION:1.;
    p->x=p->tick?p->from+(dest-p->from)*row_ease(t):dest;
    p->alpha=t<.5?p->from_alpha*(1.-row_ease(2.*t)):row_ease(2.*t-1.);
    cairo_translate(cr,p->x,cy);
    GdkRGBA accent={99./255,119./255,159./255,1};
    gtk_style_context_lookup_color(gtk_widget_get_style_context(box),"focus_accent",&accent);
    gdk_cairo_set_source_rgba(cr,&accent);
    cairo_arc(cr,0,0,11,0,2*G_PI);
    cairo_fill(cr);
    cairo_scale(cr,9.6,9.6);
    cairo_append_path(cr,t<.5?p->old:p->next);
    GdkRGBA ink={30./255,30./255,46./255,1};
    gtk_style_context_lookup_color(gtk_widget_get_style_context(box),"base",&ink);
    cairo_set_source_rgba(cr,ink.red,ink.green,ink.blue,p->alpha);
    cairo_fill(cr);
    cairo_restore(cr);
    return TRUE;
}
static void pages_connect(Pages *p,GtkWidget *box) {
    p->box=g_object_ref(box);
    p->paths=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,(GDestroyNotify)cairo_path_destroy);
    g_signal_connect(box,"draw",G_CALLBACK(draw_pages),p);
    gtk_widget_queue_draw(box);
}
static void pages_clear(Pages *p) {
    if(!p->box) return;
    if(p->tick) gtk_widget_remove_tick_callback(p->box,p->tick);
    g_signal_handlers_disconnect_by_data(p->box,p);
    g_hash_table_unref(p->paths);
    g_object_unref(p->box);
}
