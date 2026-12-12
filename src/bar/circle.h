#pragma once
#include <gtk/gtk.h>

/* Trim transparent theme padding, preserving the original app artwork. */
static cairo_surface_t *native_circle(GdkPixbuf *pix) {
    int w=gdk_pixbuf_get_width(pix), h=gdk_pixbuf_get_height(pix);
    int l=w,r=-1,t=h,b=-1;
    const guchar *pixels=gdk_pixbuf_read_pixels(pix);
    int stride=gdk_pixbuf_get_rowstride(pix);
    gboolean alpha=gdk_pixbuf_get_has_alpha(pix);
    for(int y=0;y<h;y++) for(int x=0;x<w;x++) {
        if(alpha && pixels[y*stride+x*4+3]<112) continue;
        l=MIN(l,x); r=MAX(r,x); t=MIN(t,y); b=MAX(b,y);
    }
    if(r<l) return NULL;
    cairo_surface_t *art=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,44,44);
    cairo_surface_set_device_scale(art,2,2);
    cairo_t *cr=cairo_create(art);
    cairo_arc(cr,11,11,10,0,2*G_PI);
    cairo_clip(cr);
    /* A rasterized SVG disc has a partially transparent fringe. Bleed
     * its edge past the mask so it cannot widen the surrounding ring. */
    int diameter=MAX(r-l+1,b-t+1);
    gboolean disc=alpha && abs((r-l)-(b-t))<=2;
    for(int i=0;disc && i<32;i++) {
        double theta=2*G_PI*i/32;
        int x=(int)round((l+r)*.5+.44*(r-l)*cos(theta));
        int y=(int)round((t+b)*.5+.44*(b-t)*sin(theta));
        if(pixels[y*stride+x*4+3]<230) disc=FALSE;
    }
    double scale=(disc?21.5:20.)/diameter;
    cairo_translate(cr,11,11);
    cairo_scale(cr,scale,scale);
    gdk_cairo_set_source_pixbuf(cr,pix,-(l+r+1)*.5,-(t+b+1)*.5);
    cairo_pattern_set_filter(cairo_get_source(cr),CAIRO_FILTER_BEST);
    cairo_paint(cr);
    cairo_destroy(cr);
    return art;
}


/* Both layers use the very same centre and device transform. */
static void paint_circle(cairo_t *cr, cairo_surface_t *art, int w, int h, const GdkRGBA *ring) {
    cairo_save(cr);
    cairo_translate(cr,w*.5,h*.5);
    cairo_arc(cr,0,0,10.5,0,2*G_PI);
    cairo_set_line_width(cr,1.);
    gdk_cairo_set_source_rgba(cr,ring);
    cairo_stroke(cr);
    cairo_set_source_surface(cr,art,-11,-11);
    cairo_paint(cr);
    cairo_restore(cr);
}
