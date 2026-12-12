#include <gtk/gtk.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <signal.h>
#include "taskbar-animation.h"
#include "smooth.h"
#include "pages.h"

/* Waybar CFFI ABI v2. The module has no visible widget of its own. */
const size_t wbcffi_version = 2;
typedef struct {
    void *obj;
    const char *version;
    GtkContainer *(*get_root_widget)(void *);
    void (*queue_update)(void *);
} InitInfo;
typedef struct { const char *key, *value; } ConfigEntry;

typedef struct {
    GtkWidget *label;
    PangoLayout *current, *previous;
    GdkRGBA color, previous_color;
    gint64 start;
    guint tick;
    gulong draw, speed_change;
    GtkCssProvider *meter;
    int network_percent;
} Fade;

typedef struct {
    GtkWidget *root;
    GPtrArray *labels;
    Taskbar taskbar;
    Pages pages;
    Smooth meters[3];
    GtkWidget *profile;
    guint cpu_timer;
    guint64 last_total, last_idle;
    GtkRange *speaker;
    gulong speaker_change;
    GDBusConnection *bus;
    guint bluez_signals[3], refresh;
    GtkRange *mic;
    gulong mic_change;
    guint idle;
    gulong map_hook;
} Instance;

static gboolean advance(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
    Fade *fade = data;
    gtk_widget_queue_draw(widget);
    if (gdk_frame_clock_get_frame_time(clock) - fade->start < 220000)
        return G_SOURCE_CONTINUE;
    g_clear_object(&fade->previous);
    fade->tick = 0;
    return G_SOURCE_REMOVE;
}

static void paint(cairo_t *cr, PangoLayout *layout, GdkRGBA color,
                  double x, double y, double opacity) {
    color.alpha *= opacity;
    gdk_cairo_set_source_rgba(cr, &color);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);
}

static gboolean draw_label(GtkWidget *widget, cairo_t *cr, gpointer data) {
    Fade *fade = data;
    GtkLabel *label = GTK_LABEL(widget);
    GtkStyleContext *style = gtk_widget_get_style_context(widget);
    PangoLayout *layout = gtk_label_get_layout(label);
    GdkFrameClock *clock = gtk_widget_get_frame_clock(widget);
    if (!clock) return FALSE;
    gint64 now = gdk_frame_clock_get_frame_time(clock);
    if (!fade->current || strcmp(pango_layout_get_text(fade->current),
                                 pango_layout_get_text(layout)) != 0) {
        g_clear_object(&fade->previous);
        fade->previous = fade->current;
        fade->previous_color = fade->color;
        fade->current = pango_layout_copy(layout);
        fade->start = now;
        if (fade->previous && !fade->tick)
            fade->tick = gtk_widget_add_tick_callback(widget, advance, fade, NULL);
    }
    gtk_style_context_get_color(style, gtk_style_context_get_state(style), &fade->color);
    if (!fade->previous) return FALSE;

    double t = CLAMP((now - fade->start) / 220000.0, 0.0, 1.0);
    t = t * t * (3.0 - 2.0 * t);
    int x, y, w, h, old_w, old_h;
    gtk_label_get_layout_offsets(label, &x, &y);
    pango_layout_get_pixel_size(layout, &w, &h);
    pango_layout_get_pixel_size(fade->previous, &old_w, &old_h);
    int width = gtk_widget_get_allocated_width(widget);
    int height = gtk_widget_get_allocated_height(widget);
    /* GtkLabel's CSS gadget leaves its margin outside the painted border box. */
    GtkBorder margin;
    gtk_style_context_get_margin(style, gtk_style_context_get_state(style), &margin);
    width -= margin.left + margin.right;
    height -= margin.top + margin.bottom;
    gtk_render_background(style, cr, margin.left, margin.top, width, height);
    gtk_render_frame(style, cr, margin.left, margin.top, width, height);
    paint(cr, fade->previous, fade->previous_color, x + (w-old_w)/2, y + (h-old_h)/2, 1.0-t);
    paint(cr, layout, fade->color, x, y, t);
    return TRUE;
}

/* The native format carries rates as unused font features, leaving the icon text intact. */
static int network_fill(const char *markup) {
    const char feature[]="wbtr=";
    const char *value=g_strstr_len(markup,-1,feature);
    if (!value) return 0;
    double kilobits=g_ascii_strtod(value+strlen(feature),NULL);
    if (!isfinite(kilobits)) return 0;
    kilobits=CLAMP(kilobits,0.,200000.);
    /* Reserve the last fifth for faster connections while emphasizing Wi-Fi rates. */
    return (int)round(kilobits<=50000. ? kilobits*80./50000. :
                      80.+(kilobits-50000.)*20./150000.);
}

static void update_network_fill(GtkWidget *widget, GParamSpec *property G_GNUC_UNUSED, Fade *fade) {
    const char *markup=gtk_label_get_label(GTK_LABEL(widget));
    int percent=network_fill(markup);
    if (percent==fade->network_percent) return;
    fade->network_percent=percent;
    char *css=g_strdup_printf("#network { background-size: %d%% 100%%; }",percent);
    gtk_css_provider_load_from_data(fade->meter,css,-1,NULL);
    g_free(css);
}

static void release_label(gpointer data) {
    Fade *fade = data;
    if (fade->tick) gtk_widget_remove_tick_callback(fade->label, fade->tick);
    if (fade->meter) {
        g_signal_handler_disconnect(fade->label,fade->speed_change);
        gtk_style_context_remove_provider(gtk_widget_get_style_context(fade->label),
                                          GTK_STYLE_PROVIDER(fade->meter));
        g_object_unref(fade->meter);
    }
    if (g_signal_handler_is_connected(fade->label, fade->draw))
        g_signal_handler_disconnect(fade->label, fade->draw);
    g_clear_object(&fade->previous);
    g_clear_object(&fade->current);
    g_object_unref(fade->label);
    g_free(fade);
}

static void update_mic_zero(GtkRange *range, gpointer data G_GNUC_UNUSED) {
    GtkStyleContext *style = gtk_widget_get_style_context(GTK_WIDGET(range));
    if (gtk_range_get_value(range) <= 0)
        gtk_style_context_add_class(style, "zero");
    else
        gtk_style_context_remove_class(style, "zero");
}

static void update_speaker(GtkRange *range, gpointer unused G_GNUC_UNUSED) {
    GtkStyleContext *style = gtk_widget_get_style_context(GTK_WIDGET(range));
    double level = gtk_range_get_value(range);
    if (level <= 0) gtk_style_context_add_class(style, "zero");
    else gtk_style_context_remove_class(style, "zero");
}

/* Refresh custom/bluetooth once after a burst of related BlueZ signals. */
static gboolean refresh_bluetooth(gpointer data) {
    Instance *instance = data;
    instance->refresh = 0;
    kill(getpid(), SIGRTMIN + 8);
    return G_SOURCE_REMOVE;
}

static void bluez_event(GDBusConnection *bus G_GNUC_UNUSED, const gchar *sender G_GNUC_UNUSED,
                        const gchar *path G_GNUC_UNUSED, const gchar *iface G_GNUC_UNUSED,
                        const gchar *member, GVariant *args, gpointer data) {
    Instance *instance = data;
    if (instance->refresh) return;
    if (g_str_equal(member, "PropertiesChanged")) {
        const char *name;
        g_variant_get_child(args, 0, "&s", &name);
        if (!g_str_equal(name, "org.bluez.Adapter1") && !g_str_equal(name, "org.bluez.Device1")
            && !g_str_equal(name, "org.bluez.Battery1")) return;
        const char *keys[] = {"Powered", "Connected", "Alias", "Name", "Icon", "Percentage", NULL};
        GVariant *changed = g_variant_get_child_value(args, 1);
        GVariant *invalid = g_variant_get_child_value(args, 2);
        GVariantIter iter;
        const char *key;
        gboolean relevant = FALSE;
        g_variant_iter_init(&iter, changed);
        while (g_variant_iter_next(&iter, "{&sv}", &key, NULL))
            relevant |= g_strv_contains(keys, key);
        g_variant_iter_init(&iter, invalid);
        while (g_variant_iter_next(&iter, "&s", &key))
            relevant |= g_strv_contains(keys, key);
        g_variant_unref(changed);
        g_variant_unref(invalid);
        if (!relevant) return;
    }
    instance->refresh = g_timeout_add(150, refresh_bluetooth, instance);
}

static void watch_bluetooth(Instance *instance) {
    instance->bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    if (!instance->bus) return;
    instance->bluez_signals[0] = g_dbus_connection_signal_subscribe(instance->bus, "org.bluez",
        "org.freedesktop.DBus.Properties", "PropertiesChanged", NULL, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, bluez_event, instance, NULL);
    instance->bluez_signals[1] = g_dbus_connection_signal_subscribe(instance->bus, "org.bluez",
        "org.freedesktop.DBus.ObjectManager", NULL, "/", NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, bluez_event, instance, NULL);
    instance->bluez_signals[2] = g_dbus_connection_signal_subscribe(instance->bus,
        "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
        "/org/freedesktop/DBus", "org.bluez", G_DBUS_SIGNAL_FLAGS_NONE, bluez_event, instance, NULL);
}

static gboolean update_cpu(gpointer data) {
    Instance *instance = data;
    unsigned long long user, nice, system, idle, wait, irq, softirq, steal;
    FILE *stat = fopen("/proc/stat", "r");
    if (!stat) return G_SOURCE_CONTINUE;
    int fields = fscanf(stat, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                        &user, &nice, &system, &idle, &wait, &irq, &softirq, &steal);
    fclose(stat);
    if (fields != 8) return G_SOURCE_CONTINUE;
    guint64 inactive = idle + wait;
    guint64 total = user + nice + system + inactive + irq + softirq + steal;
    if (instance->last_total && total > instance->last_total && inactive >= instance->last_idle) {
        double busy = 1.0 - (double)(inactive - instance->last_idle) / (total - instance->last_total);
        int percent = (int)(CLAMP(busy, 0.0, 1.0) * 100 + 0.5);
        GtkStyleContext *style = gtk_widget_get_style_context(instance->profile);
        char *old = g_object_get_data(G_OBJECT(instance->profile), "cpu-class");
        char *current = g_strdup_printf("charge-%d", percent);
        if (g_strcmp0(old, current)) {
            if (old) gtk_style_context_remove_class(style, old);
            gtk_style_context_add_class(style, current);
            char *tip = g_strdup_printf("CPU %d%%", percent);
            gtk_widget_set_tooltip_text(instance->profile, tip);
            g_free(tip);
            g_object_set_data_full(G_OBJECT(instance->profile), "cpu-class", current, g_free);
        } else g_free(current);
    }
    instance->last_total = total;
    instance->last_idle = inactive;
    return G_SOURCE_CONTINUE;
}

static void attach_label(GtkWidget *widget, gpointer data) {
    Instance *instance = data;
    const char *name = gtk_widget_get_name(widget);
    if (!instance->profile && g_str_equal(name, "power-profiles-daemon")) {
        instance->profile = g_object_ref(widget);
        update_cpu(instance);
        instance->cpu_timer = g_timeout_add_seconds(1, update_cpu, instance);
    }
    if (!instance->speaker && GTK_IS_RANGE(widget) && g_str_equal(name, "pulseaudio-slider") &&
        !gtk_style_context_has_class(gtk_widget_get_style_context(widget), "mic")) {
        instance->speaker = GTK_RANGE(g_object_ref(widget));
        instance->speaker_change = g_signal_connect(widget, "value-changed", G_CALLBACK(update_speaker), NULL);
        update_speaker(instance->speaker, NULL);
        meter_attach(&instance->meters[SPEAKER],widget,SPEAKER);
    }
    if (!instance->mic && GTK_IS_RANGE(widget) && g_str_equal(name, "pulseaudio-slider") &&
        gtk_style_context_has_class(gtk_widget_get_style_context(widget), "mic")) {
        instance->mic = GTK_RANGE(g_object_ref(widget));
        instance->mic_change = g_signal_connect(widget, "value-changed", G_CALLBACK(update_mic_zero), NULL);
        update_mic_zero(instance->mic, NULL);
        meter_attach(&instance->meters[INPUT_MIC],widget,INPUT_MIC);
    }
    if (!instance->pages.box && g_str_equal(name,"workspaces") &&
        gtk_style_context_has_class(gtk_widget_get_style_context(widget),"pages"))
        pages_connect(&instance->pages,widget);
    if (!instance->taskbar.bar && g_str_equal(name, "workspaces") &&
        gtk_style_context_has_class(gtk_widget_get_style_context(widget), "apps"))
        connect_taskbar(&instance->taskbar, widget);
    if (GTK_IS_CONTAINER(widget))
        gtk_container_foreach(GTK_CONTAINER(widget), attach_label, instance);
    if (!GTK_IS_LABEL(widget) ||
        !(g_str_equal(name, "custom-bluetooth") || g_str_equal(name, "network")))
        return;
    Fade *fade = g_new0(Fade, 1);
    fade->label = g_object_ref(widget);
    fade->draw = g_signal_connect(widget, "draw", G_CALLBACK(draw_label), fade);
    g_ptr_array_add(instance->labels, fade);
    if (g_str_equal(name,"network")) {
        fade->meter=gtk_css_provider_new();
        gtk_style_context_add_provider(gtk_widget_get_style_context(widget),
            GTK_STYLE_PROVIDER(fade->meter),GTK_STYLE_PROVIDER_PRIORITY_USER);
        fade->speed_change=g_signal_connect(widget,"notify::label",
                                           G_CALLBACK(update_network_fill),fade);
        update_network_fill(widget,NULL,fade);
    }
}

#include "circle.h"

static gboolean draw_taskbar_outline(GtkWidget *image, cairo_t *cr, gpointer unused G_GNUC_UNUSED) {
    GtkStyleContext *style=gtk_widget_get_style_context(image);
    GdkRGBA color;
    gtk_style_context_get_color(style,gtk_style_context_get_state(style),&color);
    cairo_surface_t *art=g_object_get_data(G_OBJECT(image),"taskbar-art");
    if(!art) return FALSE;
    paint_circle(cr,art,gtk_widget_get_allocated_width(image),
                 gtk_widget_get_allocated_height(image),&color);
    return TRUE;
}

static gboolean map_taskbar_icon(GSignalInvocationHint *hint G_GNUC_UNUSED,
                                 guint argc G_GNUC_UNUSED, const GValue *args, gpointer data) {
    Instance *instance = data;
    GtkWidget *widget = g_value_get_object(args);
    if (!GTK_IS_IMAGE(widget) ||
        gtk_widget_get_toplevel(widget) != gtk_widget_get_toplevel(instance->root))
        return TRUE;
    GtkWidget *button = gtk_widget_get_ancestor(widget, GTK_TYPE_BUTTON);
    if (!button || !gtk_style_context_has_class(gtk_widget_get_style_context(button),
                                                "niri-taskbar-btn"))
        return TRUE;
    GtkImage *image = GTK_IMAGE(widget);
    if (gtk_image_get_storage_type(image) == GTK_IMAGE_PIXBUF) {
        GdkPixbuf *pixbuf = gtk_image_get_pixbuf(image);
        if (pixbuf) {
            gtk_widget_set_halign(widget, GTK_ALIGN_CENTER);
            gtk_widget_set_valign(widget, GTK_ALIGN_CENTER);
            cairo_surface_t *surface = native_circle(pixbuf);
            if (!surface) return TRUE;
            gtk_image_set_from_surface(image, surface);
            g_signal_handlers_disconnect_by_func(widget,G_CALLBACK(draw_taskbar_outline),NULL);
            g_signal_connect(widget,"draw",G_CALLBACK(draw_taskbar_outline),NULL);
            g_object_set_data_full(G_OBJECT(widget),"taskbar-art",surface,(GDestroyNotify)cairo_surface_destroy);
        }
    }
    return TRUE;
}

static gboolean attach(gpointer data) {
    Instance *instance = data;
    attach_label(gtk_widget_get_toplevel(instance->root), instance);
    watch_bluetooth(instance);
    instance->idle = 0;
    return G_SOURCE_REMOVE;
}

void *wbcffi_init(const InitInfo *info, const ConfigEntry *entries G_GNUC_UNUSED,
                  size_t count G_GNUC_UNUSED) {
    Instance *instance = g_new0(Instance, 1);
    instance->root = GTK_WIDGET(info->get_root_widget(info->obj));
    instance->labels = g_ptr_array_new_with_free_func(release_label);
    instance->map_hook = g_signal_add_emission_hook(g_signal_lookup("map", GTK_TYPE_WIDGET),
                                                    0, map_taskbar_icon, instance, NULL);
    instance->idle = g_idle_add(attach, instance);
    return instance;
}

void wbcffi_deinit(void *data) {
    Instance *instance = data;
    if (instance->map_hook) g_signal_remove_emission_hook(g_signal_lookup("map", GTK_TYPE_WIDGET), instance->map_hook);
    if (instance->idle) g_source_remove(instance->idle);
    if (instance->mic) {
        if (g_signal_handler_is_connected(instance->mic, instance->mic_change))
            g_signal_handler_disconnect(instance->mic, instance->mic_change);
        g_object_unref(instance->mic);
    }
    if (instance->speaker) {
        g_signal_handler_disconnect(instance->speaker, instance->speaker_change);
        g_object_unref(instance->speaker);
    }
    if (instance->bus) {
        for (guint i = 0; i < G_N_ELEMENTS(instance->bluez_signals); i++)
            g_dbus_connection_signal_unsubscribe(instance->bus, instance->bluez_signals[i]);
        g_object_unref(instance->bus);
    }
    if (instance->refresh) g_source_remove(instance->refresh);
    if (instance->cpu_timer) g_source_remove(instance->cpu_timer);
    g_clear_object(&instance->profile);
    for(int i=0;i<3;i++) meter_clear(&instance->meters[i]);
    pages_clear(&instance->pages);
    disconnect_taskbar(&instance->taskbar);
    g_ptr_array_unref(instance->labels);
    g_free(instance);
}
