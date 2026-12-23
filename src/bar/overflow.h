/* Only the application list may shrink. The viewport reports zero minimum
 * width; GTK still allocates its natural width when there is room. */
static GtkWidget *section_box(GtkWidget *w,const char *name) {
    if(gtk_style_context_has_class(gtk_widget_get_style_context(w),name)) return w;
    if(!GTK_IS_CONTAINER(w)) return NULL;
    GList *children=gtk_container_get_children(GTK_CONTAINER(w));
    GtkWidget *found=NULL;
    for(GList *it=children;it && !found;it=it->next) found=section_box(it->data,name);
    g_list_free(children);
    return found;
}

/* Report the animated width as the natural size only. A zero minimum lets
 * GTK keep the clock, controls and outer layers inside the monitor. */
typedef struct {
    GtkScrolledWindow parent;
    int width;
} AppGlideView;
typedef GtkScrolledWindowClass AppGlideViewClass;
G_DEFINE_TYPE(AppGlideView,app_glide_view,GTK_TYPE_SCROLLED_WINDOW)
static void glide_width(GtkWidget *widget,int *minimum,int *natural) {
    *minimum=0;
    *natural=((AppGlideView *)widget)->width;
}
static void glide_width_for_height(GtkWidget *widget,int height G_GNUC_UNUSED,int *minimum,int *natural) {
    glide_width(widget,minimum,natural);
}
static void app_glide_view_class_init(AppGlideViewClass *klass) {
    GTK_WIDGET_CLASS(klass)->get_preferred_width=glide_width;
    GTK_WIDGET_CLASS(klass)->get_preferred_width_for_height=glide_width_for_height;
}
static void app_glide_view_init(AppGlideView *view) { view->width=0; }

static void apply_strip_width(Taskbar *task) {
    AppGlideView *v=(AppGlideView *)task->view;
    int pixels=MAX(0,task->row.width-task->fixed);
    if(v->width==pixels) return;
    v->width=pixels;
    gtk_widget_queue_resize(task->view);
}
static gboolean glide_frame(GtkWidget *bar G_GNUC_UNUSED,GdkFrameClock *clock,gpointer data) {
    Taskbar *task=data;
    RowMotion *r=&task->row;
    double t=(gdk_frame_clock_get_frame_time(clock)-r->start)/220000.;
    r->progress=row_ease(t);
    r->width=(int)round(r->from+(r->target-r->from)*r->progress);
    apply_strip_width(task);
    if(t<1.) return G_SOURCE_CONTINUE;
    r->tick=0;
    return G_SOURCE_REMOVE;
}
static void limit_strip(GtkWidget *bar,GtkAllocation *a,Taskbar *task) {
    int fixed=0,clock=0,right=0,apps=0;
    gtk_widget_get_preferred_width(task->sections[0],&fixed,NULL);
    gtk_widget_get_preferred_width(task->sections[1],NULL,&clock);
    gtk_widget_get_preferred_width(task->sections[2],NULL,&right);
    gtk_widget_get_preferred_width(task->strip,NULL,&apps);
    int request;
    gtk_widget_get_size_request(bar,&request,NULL);
    int available=request>0?MIN(request,a->width):a->width;
    int capacity=MAX(fixed,available-clock-right-16-72);
    int target=MIN(fixed+apps,capacity);
    RowMotion *r=&task->row;
    task->fixed=fixed;
    /* A changing capacity is already eased by the music and tray frames.
     * Avoid restarting the transition at every intermediate pixel. */
    int content=fixed+apps;
    if(r->tick && content==task->content) {
        r->target=target;
    } else if(!r->ready || (content==task->content && target!=r->target)) {
        r->tick=0;
        r->from=r->target=r->width=target;
        r->progress=1.;
        r->ready=TRUE;
    } else if(target!=r->target) {
        r->clock_from=r->clock_offset;
        r->from=r->width;
        r->target=target;
        r->progress=0;
        r->start=g_get_monotonic_time();
        if(!r->tick) r->tick=gtk_widget_add_tick_callback(bar,glide_frame,task,NULL);
    }
    task->content=content;
    apply_strip_width(task);
}
static double overflow_end(Taskbar *task) {
    if(!task->view) return 0;
    GtkAdjustment *adj=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(task->view));
    return MAX(0.,gtk_adjustment_get_upper(adj)-gtk_adjustment_get_page_size(adj));
}
static gboolean scroll_apps(GtkWidget *w G_GNUC_UNUSED,GdkEventScroll *e,Taskbar *task) {
    if(overflow_end(task)<.5) return FALSE;
    double delta;
    if(e->direction==GDK_SCROLL_SMOOTH)
        delta=fabs(e->delta_x)>fabs(e->delta_y)?e->delta_x:e->delta_y;
    else delta=e->direction==GDK_SCROLL_UP || e->direction==GDK_SCROLL_LEFT?-1:1;
    GtkAdjustment *adj=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(task->view));
    gtk_adjustment_set_value(adj,round(gtk_adjustment_get_value(adj)+delta*28));
    return TRUE;
}
static gpointer icon_key(GtkWidget *button) {
    static guint serial;
    gpointer key=g_object_get_data(G_OBJECT(button),"taskbar-animation-id");
    if(!key) {
        key=GUINT_TO_POINTER(++serial);
        g_object_set_data(G_OBJECT(button),"taskbar-animation-id",key);
    }
    return key;
}

static GtkWidget *focused_button(GtkWidget *w) {
    if(!gtk_widget_get_mapped(w)) return NULL;
    GtkStyleContext *style=gtk_widget_get_style_context(w);
    if(gtk_style_context_has_class(style,"niri-taskbar-btn"))
        return gtk_style_context_has_class(style,"focused") ? w : NULL;
    if(!GTK_IS_CONTAINER(w)) return NULL;
    GList *children=gtk_container_get_children(GTK_CONTAINER(w));
    GtkWidget *result=NULL;
    for(GList *it=children;it && !result;it=it->next) result=focused_button(it->data);
    g_list_free(children);
    return result;
}

/* Resolve the viewport once before collecting any icons. Never use the
 * previous GdkWindow scroll offset while the strip is being reallocated. */
static void prepare_view(Taskbar *task) {
    GtkWidget *viewport=task->view?task->view:task->strip;
    gtk_widget_translate_coordinates(viewport,task->bar,0,0,&task->origin_x,&task->origin_y);
    if(!task->view) return;
    GtkAdjustment *adj=gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(task->view));
    int page=gtk_widget_get_allocated_width(task->view);
    int content=gtk_widget_get_allocated_width(task->strip);
    task->end=MAX(0,content-page);
    double offset=CLAMP(gtk_adjustment_get_value(adj),0,task->end);
    GtkWidget *button=task->end>0 ? focused_button(task->strip):NULL;
    int x,y;
    if(button && gtk_widget_translate_coordinates(button,task->strip,0,0,&x,&y)) {
        guint id=GPOINTER_TO_UINT(icon_key(button));
        if(task->focused!=id || task->page!=page || task->focus_x!=x) {
            int pad=MIN(28,MAX(0,(page-28)/2));
            int right=x+gtk_widget_get_allocated_width(button);
            if(x<offset+pad) offset=x-pad;
            else if(right>offset+page-pad) offset=right+pad-page;
        }
        task->focused=id;
        task->focus_x=x;
    } else task->focused=0;
    task->page=page;
    task->scroll=CLAMP(round(offset),0,task->end);
    if(gtk_adjustment_get_value(adj)!=task->scroll)
        gtk_adjustment_set_value(adj,task->scroll);
    task->origin_x-=(int)task->scroll;
}
static void scroll_changed(GtkAdjustment *adj G_GNUC_UNUSED,Taskbar *task) {
    /* A shrink can expose old content outside the viewport's damage region. */
    gtk_widget_queue_draw(task->sections[0]);
}
static void install_view(Taskbar *task) {
    GtkWidget *parent=gtk_widget_get_parent(task->strip);
    if(!GTK_IS_BIN(parent) && !GTK_IS_BOX(parent)) return;
    const char *names[]={"modules-left","modules-center","modules-right"};
    for(int i=0;i<3;i++) {
        task->sections[i]=section_box(task->bar,names[i]);
        if(!task->sections[i]) return;
    }
    task->parent=g_object_ref(parent);
    /* A Waybar reload may retain the preceding plugin's registered class. */
    GType view_type=g_type_from_name("AppGlideView");
    if(!view_type) view_type=app_glide_view_get_type();
    task->view=g_object_ref_sink(g_object_new(view_type,NULL));
    g_object_set_data(G_OBJECT(task->sections[0]),"waybar-row-motion",&task->row);
    GtkScrolledWindow *sw=GTK_SCROLLED_WINDOW(task->view);
    gtk_widget_set_name(task->view,"app-overflow");
    gtk_scrolled_window_set_policy(sw,GTK_POLICY_EXTERNAL,GTK_POLICY_NEVER);
    gtk_scrolled_window_set_kinetic_scrolling(sw,FALSE);

    gtk_widget_set_hexpand(task->view,FALSE);
    gtk_container_remove(GTK_CONTAINER(parent),task->strip);
    gtk_container_add(GTK_CONTAINER(sw),task->strip);
    gtk_container_add(GTK_CONTAINER(parent),task->view);
    gtk_widget_show_all(task->view);
    gtk_widget_add_events(task->view,GDK_SCROLL_MASK|GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(task->view,"scroll-event",G_CALLBACK(scroll_apps),task);
    g_signal_connect(gtk_scrolled_window_get_hadjustment(sw),"value-changed",G_CALLBACK(scroll_changed),task);
    g_signal_connect(gtk_scrolled_window_get_hadjustment(sw),"changed",G_CALLBACK(scroll_changed),task);
    g_signal_connect(task->bar,"size-allocate",G_CALLBACK(limit_strip),task);
}
static void remove_view(Taskbar *task) {
    if(!task->view) return;
    if(task->row.tick) gtk_widget_remove_tick_callback(task->bar,task->row.tick);
    g_object_set_data(G_OBJECT(task->sections[0]),"waybar-row-motion",NULL);
    g_signal_handlers_disconnect_by_data(task->bar,task);
    g_signal_handlers_disconnect_by_data(task->view,task);
    g_signal_handlers_disconnect_by_data(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(task->view)),task);
    GtkWidget *viewport=gtk_widget_get_parent(task->strip);
    if(viewport) gtk_container_remove(GTK_CONTAINER(viewport),task->strip);
    if(gtk_widget_get_parent(task->view)==task->parent) {
        gtk_container_remove(GTK_CONTAINER(task->parent),task->view);
        gtk_container_add(GTK_CONTAINER(task->parent),task->strip);
    }
    g_object_unref(task->view);
    g_object_unref(task->parent);
}
