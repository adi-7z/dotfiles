#include "row-motion.h"
/* Animate the taskbar at bar level so a shrinking workspace cannot clip departing icons. */
typedef struct {
    double x, y, alpha;
} IconPosition;

typedef struct {
    IconPosition start, end;
    gint64 time;
    cairo_surface_t *surface;
    int width, height, scale;
    gboolean seen;
} MovingIcon;

typedef struct {
    GtkWidget *bar, *strip, *view, *parent, *sections[3];
    RowMotion row;
    int fixed,content;
    guint focused;
    int page,focus_x,origin_x,origin_y;
    double scroll,end;
    GHashTable *icons;
    guint tick;
    gulong prepare, paint, suppress;
    gboolean initialized, moving;
    gint64 now;
} Taskbar;

#include "overflow.h"

static const gint64 motion_duration = 220000;

static IconPosition current_position(MovingIcon *icon, gint64 now) {
    double t = CLAMP((now - icon->time) / (double)motion_duration, 0., 1.);
    t = t*t*(3.-2.*t);
    return (IconPosition){
        icon->start.x + t*(icon->end.x-icon->start.x),
        icon->start.y + t*(icon->end.y-icon->start.y),
        icon->start.alpha + t*(icon->end.alpha-icon->start.alpha)
    };
}

static void free_icon(gpointer data) {
    MovingIcon *icon = data;
    cairo_surface_destroy(icon->surface);
    g_free(icon);
}

/* Waybar nests each app button inside a workspace button. Claim the primary
 * click before the outer GtkButton can grab it, then use Waybar's own action. */
static GtkWidget *taskbar_button_at(GtkWidget *widget, GtkWidget *workspace, double x, double y) {
    if (!gtk_widget_get_mapped(widget)) return NULL;
    GtkStyleContext *style=gtk_widget_get_style_context(widget);
    if (gtk_style_context_has_class(style,"niri-taskbar-btn")) {
        int left,top;
        if (gtk_widget_translate_coordinates(widget,workspace,0,0,&left,&top) &&
            x>=left && y>=top && x<left+gtk_widget_get_allocated_width(widget) &&
            y<top+gtk_widget_get_allocated_height(widget))
            return widget;
        return NULL;
    }
    if (!GTK_IS_CONTAINER(widget)) return NULL;
    GList *children=gtk_container_get_children(GTK_CONTAINER(widget));
    GtkWidget *hit=NULL;
    for (GList *child=children;child && !hit;child=child->next)
        hit=taskbar_button_at(child->data,workspace,x,y);
    g_list_free(children);
    return hit;
}

static void taskbar_press(GtkGestureMultiPress *gesture, int count G_GNUC_UNUSED,
                          double x, double y, GtkWidget *workspace) {
    GtkWidget *button=taskbar_button_at(workspace,workspace,x,y);
    g_object_set_data_full(G_OBJECT(gesture),"taskbar-pressed",
                           button ? g_object_ref(button) : NULL,button ? g_object_unref : NULL);
    if (button) gtk_gesture_set_state(GTK_GESTURE(gesture),GTK_EVENT_SEQUENCE_CLAIMED);
}

static void taskbar_release(GtkGestureMultiPress *gesture, int count G_GNUC_UNUSED,
                            double x, double y, GtkWidget *workspace) {
    GtkWidget *pressed=g_object_steal_data(G_OBJECT(gesture),"taskbar-pressed");
    if (!pressed) return;
    if (pressed==taskbar_button_at(workspace,workspace,x,y)) gtk_button_clicked(GTK_BUTTON(pressed));
    g_object_unref(pressed);
}

static void route_taskbar_clicks(GtkWidget *workspace) {
    if (g_object_get_data(G_OBJECT(workspace),"taskbar-click-router")) return;
    GtkGesture *gesture=gtk_gesture_multi_press_new(workspace);
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture),GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture),GTK_PHASE_CAPTURE);
    g_signal_connect(gesture,"pressed",G_CALLBACK(taskbar_press),workspace);
    g_signal_connect(gesture,"released",G_CALLBACK(taskbar_release),workspace);
    g_object_set_data_full(G_OBJECT(workspace),"taskbar-click-router",gesture,g_object_unref);
}

static void collect_icons(GtkWidget *widget, gpointer data) {
    Taskbar *task = data;
    if (!gtk_widget_get_mapped(widget)) return;
    if (gtk_style_context_has_class(gtk_widget_get_style_context(widget),"niri-workspace"))
        route_taskbar_clicks(widget);
    if (!gtk_style_context_has_class(gtk_widget_get_style_context(widget), "niri-taskbar-btn")) {
        if (GTK_IS_CONTAINER(widget))
            gtk_container_foreach(GTK_CONTAINER(widget), collect_icons, task);
        return;
    }
    int x, y;
    gpointer key=icon_key(widget);
    if (!gtk_widget_translate_coordinates(widget,task->strip,0,0,&x,&y)) return;
    x+=task->origin_x;
    /* Keep Y relative to the strip when the calendar changes surface height. */
    MovingIcon *icon = g_hash_table_lookup(task->icons, key);
    IconPosition target = {x, y, 1.};
    if (!icon) {
        icon = g_new0(MovingIcon, 1);
        icon->start = icon->end = target;
        if (task->initialized) {
            icon->start.alpha = 0.;
            icon->time = task->now;
        }
        g_hash_table_insert(task->icons, key, icon);
    } else if (icon->end.x != x || icon->end.y != y || icon->end.alpha != 1.) {
        icon->start = current_position(icon, task->now);
        icon->end = target;
        icon->time = task->now;
    }
    icon->seen = TRUE;
    /* Keep a scale-aware copy for the frame after Waybar removes this button. */
    int scale = gtk_widget_get_scale_factor(widget);
    int width = gtk_widget_get_allocated_width(widget);
    int height = gtk_widget_get_allocated_height(widget);
    if (!icon->surface || icon->width != width || icon->height != height || icon->scale != scale) {
        if (icon->surface) cairo_surface_destroy(icon->surface);
        icon->width = width;
        icon->height = height;
        icon->scale = scale;
        icon->surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width * scale, height * scale);
        cairo_surface_set_device_scale(icon->surface, scale, scale);
    }
    cairo_t *ctx = cairo_create(icon->surface);
    cairo_set_operator(ctx, CAIRO_OPERATOR_CLEAR);
    cairo_paint(ctx);
    cairo_set_operator(ctx, CAIRO_OPERATOR_OVER);
    gtk_widget_draw(widget, ctx);
    cairo_destroy(ctx);
}

static gboolean animate_frame(GtkWidget *bar, GdkFrameClock *clock G_GNUC_UNUSED, gpointer data) {
    Taskbar *task = data;
    gtk_widget_queue_draw(bar);
    if (task->moving) return G_SOURCE_CONTINUE;
    task->tick = 0;
    return G_SOURCE_REMOVE;
}

static gboolean prepare_taskbar(GtkWidget *bar, cairo_t *cr G_GNUC_UNUSED, gpointer data) {
    Taskbar *task = data;
    /* Status meters can redraw frequently. Skip taskbar snapshots for
     * damage outside the strip unless an icon is still sliding out. */
    if (task->initialized && !task->moving && !task->tick) {
        GtkWidget *area=task->view?task->view:task->strip;
        int x,y;
        double x1,y1,x2,y2;
        cairo_clip_extents(cr,&x1,&y1,&x2,&y2);
        if (gtk_widget_translate_coordinates(area,bar,0,0,&x,&y) &&
            (x2<x || x1>x+gtk_widget_get_allocated_width(area) ||
             y2<y || y1>y+gtk_widget_get_allocated_height(area)))
            return FALSE;
    }
    task->now = gdk_frame_clock_get_frame_time(gtk_widget_get_frame_clock(bar));
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, task->icons);
    while (g_hash_table_iter_next(&iter, NULL, &value)) ((MovingIcon *)value)->seen = FALSE;
    /* Keep every snapshot in strip coordinates until scroll has settled. */
    prepare_view(task);
    collect_icons(task->strip, task);
    task->initialized = TRUE;
    task->moving = FALSE;
    g_hash_table_iter_init(&iter, task->icons);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        MovingIcon *icon = value;
        if (!icon->seen && icon->end.alpha > 0.) {
            icon->start = icon->end = current_position(icon, task->now);
            icon->end.alpha = 0.;
            icon->time = task->now;
        }
        if (task->now - icon->time < motion_duration) task->moving = TRUE;
        else if (!icon->seen) g_hash_table_iter_remove(&iter);
    }
    if (task->moving && !task->tick)
        task->tick = gtk_widget_add_tick_callback(bar, animate_frame, task, NULL);
    return FALSE;
}

static gboolean suppress_taskbar(GtkWidget *widget G_GNUC_UNUSED, cairo_t *cr G_GNUC_UNUSED, gpointer data) {
    Taskbar *task=data;
    return task->view!=NULL || task->moving;
}

static gboolean paint_taskbar(GtkWidget *bar G_GNUC_UNUSED, cairo_t *cr, gpointer data) {
    Taskbar *task = data;
    // This after-draw pass runs outside the left box's opacity group.
    double section_alpha=task->sections[0]?gtk_widget_get_opacity(task->sections[0]):1.;
    if(section_alpha==0)return FALSE;
    double end=task->end;
    if (!task->view && !task->moving) return FALSE;
    cairo_save(cr);
    cairo_pattern_t *fade=NULL;
    if(task->view) {
        int x,y;
        if(!gtk_widget_translate_coordinates(task->view,bar,0,0,&x,&y)) {
            cairo_restore(cr);
            return FALSE;
        }
        int width=gtk_widget_get_allocated_width(task->view);
        double offset=task->scroll;
        cairo_rectangle(cr,x,y,width,gtk_widget_get_allocated_height(task->view));
        cairo_clip(cr);
        double x1,y1,x2,y2;
        cairo_clip_extents(cr,&x1,&y1,&x2,&y2);
        if(x2<=x1 || y2<=y1){cairo_restore(cr);return FALSE;}
        if(end>.5) {
            double span=MIN(.45,30./MAX(1,width));
            fade=cairo_pattern_create_linear(x,0,x+width,0);
            cairo_pattern_add_color_stop_rgba(fade,0,0,0,0,offset>.5?0:1);
            cairo_pattern_add_color_stop_rgba(fade,span,0,0,0,1);
            cairo_pattern_add_color_stop_rgba(fade,1-span,0,0,0,1);
            cairo_pattern_add_color_stop_rgba(fade,1,0,0,0,end-offset>.5?0:1);
            cairo_push_group(cr);
        }
    }
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, task->icons);
    while (g_hash_table_iter_next(&iter, NULL, &value)) {
        MovingIcon *icon = value;
        IconPosition pos = current_position(icon, task->now);
        if(task->view && (pos.x+icon->width<=task->origin_x+task->scroll ||
            pos.x>=task->origin_x+task->scroll+task->page)) continue;
        cairo_set_source_surface(cr, icon->surface, pos.x, pos.y+task->origin_y);
        cairo_paint_with_alpha(cr, pos.alpha*section_alpha);
    }
    if(fade) {
        cairo_pop_group_to_source(cr);
        cairo_mask(cr,fade);
        cairo_pattern_destroy(fade);
    }
    cairo_restore(cr);
    return FALSE;
}

static void connect_taskbar(Taskbar *task, GtkWidget *strip) {
    task->strip = g_object_ref(strip);
    task->bar = g_object_ref(gtk_widget_get_toplevel(strip));
    task->icons = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, free_icon);
    install_view(task);
    task->prepare = g_signal_connect(task->bar, "draw", G_CALLBACK(prepare_taskbar), task);
    task->paint = g_signal_connect_after(task->bar, "draw", G_CALLBACK(paint_taskbar), task);
    task->suppress = g_signal_connect(strip, "draw", G_CALLBACK(suppress_taskbar), task);
}

static void disconnect_taskbar(Taskbar *task) {
    if (!task->bar) return;
    if (task->tick) gtk_widget_remove_tick_callback(task->bar, task->tick);
    g_signal_handler_disconnect(task->bar, task->prepare);
    g_signal_handler_disconnect(task->bar, task->paint);
    g_signal_handler_disconnect(task->strip, task->suppress);
    remove_view(task);
    g_hash_table_unref(task->icons);
    g_object_unref(task->strip);
    g_object_unref(task->bar);
}
