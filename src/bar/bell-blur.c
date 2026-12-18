// One surface, with separate clipped masks for the bell and every visible card.
#include <gtk/gtk.h>
#include <math.h>
#include "music-blur.h"
static CardBlur blur;

int bell_init(GtkWidget *window) {
    init_blur(&blur,window);
    if(!blur.manager)return 0;
    wl_display_roundtrip(gdk_wayland_display_get_wl_display(gtk_widget_get_display(window)));
    return blur.capable;
}
void bell_release(void) { release_effect(&blur); }
void bell_mask(GtkWidget *window,const int *boxes,int count) {
    if(!blur.capable || !gtk_widget_get_mapped(window))return;
    if(!blur.effect){
        struct wl_surface *surface=gdk_wayland_window_get_wl_surface(gtk_widget_get_window(window));
        if(!surface)return;
        blur.effect=ext_background_effect_manager_v1_get_background_effect(blur.manager,surface);
    }
    cairo_region_t *region=cairo_region_create();
    for(int i=0;i<count;i++,boxes+=6){
        int x=boxes[0],y=boxes[1],w=boxes[2],h=boxes[3];
        double r=MIN(14.,MIN(w,h)*.5);
        for(int j=MAX(0,boxes[4]-y);j<MIN(h,boxes[5]-y);j++){
            double dy=MAX(0.,r-MIN(j+.5,h-j-.5));
            int d=ceil(r-sqrt(MAX(0.,r*r-dy*dy)));
            cairo_rectangle_int_t row={x+d,y+j,w-2*d,1};
            if(row.width>0)cairo_region_union_rectangle(region,&row);
        }
    }
    if(blur.last && cairo_region_equal(blur.last,region)){cairo_region_destroy(region);return;}
    g_clear_pointer(&blur.last,cairo_region_destroy);
    blur.last=region;
    struct wl_region *mask=wl_compositor_create_region(blur.compositor);
    for(int i=0;i<cairo_region_num_rectangles(region);i++){
        cairo_rectangle_int_t rect;
        cairo_region_get_rectangle(region,i,&rect);
        wl_region_add(mask,rect.x,rect.y,rect.width,rect.height);
    }
    ext_background_effect_surface_v1_set_blur_region(blur.effect,mask);
    wl_region_destroy(mask);
}
