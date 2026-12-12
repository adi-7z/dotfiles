/* Local date-only view. No desktop activation, keyboard or calendar service. */
#include "month-art.h"
enum { CLOCK_HIT=3, PAGE_HIT=4 };
static double eased(gint64 now,gint64 start) {
    double t=CLAMP((now-start)/220000.,0.,1.);
    return t*t*(3-2*t);
}
static void page_free(struct lock_month *m) {
    g_clear_pointer(&m->page,cairo_surface_destroy);
    g_clear_pointer(&m->old,cairo_surface_destroy);
}
static void page_draw(struct lock_month *m,cairo_t *c,gint64 now) {
    double dx=m->old?round(eased(now,m->slide)*m->direction*198):0;
    if(m->old) {
        cairo_set_source_surface(c,m->old,-dx,0);
        cairo_paint(c);
    }
    cairo_set_source_surface(c,m->page,m->old?m->direction*198-dx:0,0);
    cairo_paint(c);
}
static cairo_surface_t *page_image(struct lock_month *m,int scale,bool snapshot) {
    cairo_surface_t *im=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,198*scale,172*scale);
    cairo_surface_set_device_scale(im,scale,scale);
    cairo_t *c=cairo_create(im);
    if(snapshot) page_draw(m,c,g_get_monotonic_time());
    else {
        GDateTime *now=g_date_time_new_now_local();
        paint_month(c,now,m->selected);
        g_date_time_unref(now);
    }
    cairo_destroy(c);
    return im;
}
static bool month_draw(struct swaylock_surface *s,cairo_t *c,gint64 now) {
    struct lock_month *m=&s->month;
    double t=eased(now,m->start);
    m->progress=m->from+((m->open?1.:0.)-m->from)*t;
    if(m->old && eased(now,m->slide)>=1) g_clear_pointer(&m->old,cairo_surface_destroy);
    int y=172-round(172*m->progress),w=m->width;
    cairo_new_path(c);
    cairo_arc(c,w-14,y+14,13.5,-G_PI_2,0);
    cairo_arc(c,w-14,186,13.5,0,G_PI_2);
    cairo_arc(c,14,186,13.5,G_PI_2,G_PI);
    cairo_arc(c,14,y+14,13.5,G_PI,3*G_PI_2);
    cairo_close_path(c);
    ink(c,0x1e1e2e);cairo_fill_preserve(c);
    ink(c,0x45475a);cairo_set_line_width(c,1);cairo_stroke(c);
    cairo_save(c);
    cairo_rectangle(c,1,y+1,w-2,MAX(0,171-y));
    cairo_clip(c);
    cairo_translate(c,(w-198)/2.,y);
    page_draw(m,c,now);
    cairo_restore(c);
    cairo_save(c);
    cairo_translate(c,0,172);
    clock_face(c,0,w);
    cairo_restore(c);
    return t<1 || m->old;
}
static void month_render(struct swaylock_surface *s);
static void month_done(void *data,struct wl_callback *cb,uint32_t time) {
    struct swaylock_surface *s=data;
    wl_callback_destroy(cb);
    s->month.frame=NULL;
    month_render(s);
}
static const struct wl_callback_listener month_listener={month_done};
static void month_render(struct swaylock_surface *s) {
    struct lock_month *m=&s->month;
    if(!m->surface || m->frame || !m->page) return;
    gint64 now=g_get_monotonic_time();
    if(!m->open && eased(now,m->start)>=1) {
        m->progress=0;
        wl_surface_attach(m->surface,NULL,0,0);
        wl_surface_commit(m->surface);
        page_free(m);
        return;
    }
    struct pool_buffer *buf=get_next_buffer(s->state->shm,m->buffers,m->width*s->scale,200*s->scale);
    bool more=true;
    if(buf) {
        cairo_t *c=buf->cairo;
        cairo_save(c);
        cairo_set_operator(c,CAIRO_OPERATOR_CLEAR);cairo_paint(c);
        cairo_set_operator(c,CAIRO_OPERATOR_OVER);cairo_scale(c,s->scale,s->scale);
        more=month_draw(s,c,now);
        cairo_restore(c);
        wl_surface_set_buffer_scale(m->surface,s->scale);
        wl_surface_attach(m->surface,buf->buffer,0,0);
        wl_surface_damage_buffer(m->surface,0,0,INT32_MAX,INT32_MAX);
    }
    if(more) {
        m->frame=wl_surface_frame(m->surface);
        wl_callback_add_listener(m->frame,&month_listener,s);
    }
    wl_surface_commit(m->surface);
}
static void month_place(struct swaylock_surface *s) {
    struct lock_month *m=&s->month;
    bool existing=m->surface!=NULL;
    if(!existing) {
        m->surface=wl_compositor_create_surface(s->state->compositor);
        m->sub=wl_subcompositor_get_subsurface(s->state->subcompositor,m->surface,s->surface);
        wl_subsurface_set_desync(m->sub);
        struct wl_region *empty=wl_compositor_create_region(s->state->compositor);
        wl_surface_set_input_region(m->surface,empty);
        wl_region_destroy(empty);
    }
    int y=(int)s->height-212;
    if(!existing || m->last_x!=m->x || m->last_y!=y) {
        wl_subsurface_set_position(m->sub,m->x,y);
        m->last_x=m->x;m->last_y=y;
        if(existing) wl_surface_commit(s->surface);
    }
    month_render(s);
}
static void month_toggle(struct swaylock_surface *s) {
    struct lock_month *m=&s->month;
    m->open=!m->open;
    m->from=m->progress;
    m->start=g_get_monotonic_time();
    m->delta=0;
    if(m->open) {
        page_free(m);
        m->selected=-1;
        m->page=page_image(m,s->scale,false);
    }
    month_render(s);
}
