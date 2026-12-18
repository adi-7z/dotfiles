#include <gdk/gdkwayland.h>
#include "music-effect.h"
#include "gamma-control.h"

typedef struct {
    struct ext_background_effect_manager_v1 *manager;
    struct ext_background_effect_surface_v1 *effect;
    struct wl_compositor *compositor;
    cairo_region_t *last;
    gboolean capable;
    GtkWidget *tray;
    gboolean bind_gamma;
    struct zwlr_gamma_control_manager_v1 *gamma;
} CardBlur;

static void capabilities(void *data, struct ext_background_effect_manager_v1 *manager G_GNUC_UNUSED, uint32_t caps) {
    ((CardBlur *)data)->capable = (caps & EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR) != 0;
}
static const struct ext_background_effect_manager_v1_listener blur_listener = {capabilities};

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version G_GNUC_UNUSED) {
    CardBlur *blur=data;
    if(blur->bind_gamma && !strcmp(interface,zwlr_gamma_control_manager_v1_interface.name))
        blur->gamma=wl_registry_bind(registry,name,&zwlr_gamma_control_manager_v1_interface,1);
    if (!strcmp(interface,ext_background_effect_manager_v1_interface.name)) {
        blur->manager=wl_registry_bind(registry,name,&ext_background_effect_manager_v1_interface,1);
        ext_background_effect_manager_v1_add_listener(blur->manager,&blur_listener,blur);
    }
}
static void registry_remove(void *data G_GNUC_UNUSED, struct wl_registry *reg G_GNUC_UNUSED,
                            uint32_t name G_GNUC_UNUSED) {}
static const struct wl_registry_listener registry_listener={registry_global,registry_remove};

static void init_blur(CardBlur *blur,GtkWidget *window) {
    GdkDisplay *display=gtk_widget_get_display(window);
    if (!GDK_IS_WAYLAND_DISPLAY(display)) return;
    struct wl_display *wl=gdk_wayland_display_get_wl_display(display);
    blur->compositor=gdk_wayland_display_get_wl_compositor(display);
    struct wl_registry *registry=wl_display_get_registry(wl);
    wl_registry_add_listener(registry,&registry_listener,blur);
    wl_display_roundtrip(wl);
    wl_registry_destroy(registry);
}

static void release_effect(CardBlur *blur) {
    if (blur->effect) ext_background_effect_surface_v1_destroy(blur->effect);
    blur->effect=NULL;
    g_clear_pointer(&blur->last,cairo_region_destroy);
}

static void add_card_region(cairo_region_t *region,GtkWidget *card,GtkWidget *window,
                            const cairo_rectangle_int_t *clip,int inset_left) {
    int x,y;
    if (!gtk_widget_get_mapped(card) || !gtk_widget_translate_coordinates(card,window,0,0,&x,&y)) return;
    int width=gtk_widget_get_allocated_width(card),height=gtk_widget_get_allocated_height(card);
    x+=inset_left; width-=inset_left;
    double radius=MIN(14.,MIN(width,height)/2.);
    for (int line=0;line<height;line++) {
        if (y+line<clip->y || y+line>=clip->y+clip->height) continue;
        double dy=MAX(0.,radius-MIN(line+.5,height-line-.5));
        int inset=(int)ceil(radius-sqrt(MAX(0.,radius*radius-dy*dy)));
        int left=MAX(x+inset,clip->x),right=MIN(x+width-inset,clip->x+clip->width);
        if (right>left) {
            cairo_rectangle_int_t span={left,y+line,right-left,1};
            cairo_region_union_rectangle(region,&span);
        }
    }
}
