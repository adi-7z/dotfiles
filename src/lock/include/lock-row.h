#pragma once
#include "lock-wire.h"
#include <stdbool.h>
#include <pango/pangocairo.h>
#include <time.h>
#include <math.h>

// The transition cover and the first locked frame must use identical geometry.
static void sanitize_row(struct lock_view *v) {
    v->title[sizeof v->title-1]=0;
    if(!g_utf8_validate(v->title,-1,NULL)) v->title[0]=0;
}

static void ink(cairo_t *c,unsigned rgb) {
    cairo_set_source_rgb(c,(rgb>>16)/255.,((rgb>>8)&255)/255.,(rgb&255)/255.);
}
static void pill(cairo_t *c,double x,double width,double height,unsigned rgb,bool border) {
    double r=height/2;
    cairo_new_path(c);
    cairo_arc(c,x+width-r,14,r,-G_PI_2,G_PI_2);
    cairo_arc(c,x+r,14,r,G_PI_2,3*G_PI_2);
    cairo_close_path(c);
    ink(c,rgb);
    if(border) {
        cairo_fill_preserve(c);
        ink(c,0x45475a);
        cairo_set_line_width(c,1);
        cairo_stroke(c);
    } else cairo_fill(c);
}
static void text(cairo_t *c,const char *str,int x,int w,bool clock) {
    if(w<1) return;
    PangoLayout *l=pango_cairo_create_layout(c);
    PangoFontDescription *font=pango_font_description_from_string(
        clock?"SF Pro Display SemiBold 16px":"SF Pro Display SemiBold 13px");
    pango_layout_set_font_description(l,font);
    pango_font_description_free(font);
    pango_layout_set_single_paragraph_mode(l,TRUE);
    pango_layout_set_width(l,w*PANGO_SCALE);
    pango_layout_set_ellipsize(l,PANGO_ELLIPSIZE_END);
    if(clock) {
        pango_layout_set_alignment(l,PANGO_ALIGN_CENTER);
        PangoAttrList *attrs=pango_attr_list_new();
        pango_attr_list_insert(attrs,pango_attr_font_features_new("tnum"));
        pango_layout_set_attributes(l,attrs);
        pango_attr_list_unref(attrs);
    }
    pango_layout_set_text(l,str,-1);
    int h;
    pango_layout_get_pixel_size(l,NULL,&h);
    ink(c,0xbac2de);
    cairo_move_to(c,x,round(14-h/2.));
    pango_cairo_show_layout(c,l);
    g_object_unref(l);
}
static void triangle(cairo_t *c,double x,double d) {
    cairo_move_to(c,x,-4);
    cairo_line_to(c,x+5*d,0);
    cairo_line_to(c,x,4);
    cairo_close_path(c);
}
static void clock_face(cairo_t *c,int cx,int cw) {
    pill(c,cx+3,cw-6,22,0x313244,false);
    char stamp[96];
    time_t now=time(NULL);
    struct tm tm;
    localtime_r(&now,&tm);
    strftime(stamp,sizeof stamp,"%a, %d %b %I:%M %p",&tm);
    text(c,stamp,cx+5,cw-10,true);
}
static void paint_lock_row(cairo_t *c,int sw,const struct lock_view *data,
                           int *buttons,int *month_x,int *month_width) {
    int cw=MIN(sw,data->clock_width>=180 && data->clock_width<=350?data->clock_width:200);
    int cx=data->screen==sw?CLAMP(data->clock_x,0,sw-cw):(sw-cw)/2;
    int left=data->screen==sw?CLAMP(data->left,12,MAX(12,sw/4)):12;
    int width=MIN(data->width,cx-left-8);
    *buttons=0;
    if(sw<100) return;
    pill(c,cx+.5,cw-1,27,0x1e1e2e,true);
    *month_x=cx;*month_width=cw;
    clock_face(c,cx,cw);
    if(width<140) return;
    pill(c,left+.5,width-1,27,0x1e1e2e,true);
    int end=left+width;
    *buttons=end-73;
    cairo_save(c);
    cairo_translate(c,left+13,14);
    cairo_arc(c,0,0,10,0,2*G_PI);
    ink(c,0x585b70);
    cairo_fill(c);
    cairo_arc(c,0,0,9,0,2*G_PI);
    cairo_clip(c);
    if(data->art[820]) {
        cairo_surface_t *img=cairo_image_surface_create_for_data((unsigned char*)data->art,CAIRO_FORMAT_ARGB32,40,40,160);
        cairo_scale(c,.5,.5);
        cairo_set_source_surface(c,img,-20,-20);
        cairo_paint(c);
        cairo_surface_destroy(img);
    } else {
        ink(c,0x313244); cairo_paint(c);
        cairo_translate(c,-5,-14);
        text(c,"♪",0,12,false);
    }
    cairo_restore(c);
    text(c,data->title,left+29,width-108,false);
    for(int i=0;i<3;i++) {
        int x=end-73+i*24;
        pill(c,x,22,22,0x313244,false);
        cairo_save(c);
        cairo_translate(c,x+11,14);
        ink(c,(data->enabled&(1<<i))?0xcdd6f4:0x585b70);
        if(i==1 && data->playing) {
            cairo_rectangle(c,-3.5,-4,2.5,8);
            cairo_rectangle(c,1,-4,2.5,8);
        } else if(i==1) triangle(c,-2,1.3);
        else {
            int d=i==2?1:-1;
            triangle(c,-4.5*d,d);triangle(c,1.5*d,d);
        }
        cairo_fill(c);
        cairo_restore(c);
    }
}
