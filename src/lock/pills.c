#include "pills.h"
#include "lock-wire.h"
#include "loop.h"
#include <pango/pangocairo.h>
#include <time.h>
#include <math.h>
#include <poll.h>
#include <errno.h>

static struct lock_view view;
static int media=-1;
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
#include "month-ui.h"
static void draw_row(cairo_t *c,struct swaylock_surface *s) {
    int sw=s->width;
    int cw=MIN(sw,view.clock_width>=180 && view.clock_width<=350?view.clock_width:200);
    int cx=view.screen==sw?CLAMP(view.clock_x,0,sw-cw):(sw-cw)/2;
    int left=view.screen==sw?CLAMP(view.left,12,MAX(12,sw/4)):12;
    int width=MIN(view.width,cx-left-8);
    s->buttons=0;
    if(sw<100) return;
    pill(c,cx+.5,cw-1,27,0x1e1e2e,true);
    s->month.x=cx;s->month.width=cw;
    clock_face(c,cx,cw);
    if(width<140) return;
    pill(c,left+.5,width-1,27,0x1e1e2e,true);
    int end=left+width;
    s->buttons=end-73;
    cairo_save(c);
    cairo_translate(c,left+13,14);
    cairo_arc(c,0,0,10,0,2*G_PI);
    ink(c,0x585b70);
    cairo_fill(c);
    cairo_arc(c,0,0,9,0,2*G_PI);
    cairo_clip(c);
    if(view.art[820]) {
        cairo_surface_t *img=cairo_image_surface_create_for_data((unsigned char*)view.art,CAIRO_FORMAT_ARGB32,40,40,160);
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
    text(c,view.title,left+29,width-108,false);
    for(int i=0;i<3;i++) {
        int x=end-73+i*24;
        pill(c,x,22,22,0x313244,false);
        cairo_save(c);
        cairo_translate(c,x+11,14);
        ink(c,(view.enabled&(1<<i))?0xcdd6f4:0x585b70);
        if(i==1 && view.playing) {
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
void pills_render(struct swaylock_surface *s) {
    if(!s->created || s->width<100 || s->height<100 || s->scale<1) return;
    struct swaylock_state *st=s->state;
    if(!s->strip) {
        s->strip=wl_compositor_create_surface(st->compositor);
        s->strip_sub=wl_subcompositor_get_subsurface(st->subcompositor,s->strip,s->surface);
        wl_subsurface_set_desync(s->strip_sub);
        struct wl_region *empty=wl_compositor_create_region(st->compositor);
        wl_surface_set_input_region(s->strip,empty);
        wl_region_destroy(empty);
    }
    struct pool_buffer *buf=get_next_buffer(st->shm,s->strip_buf,s->width*s->scale,28*s->scale);
    if(!buf) return;
    cairo_t *c=buf->cairo;
    cairo_save(c);
    cairo_set_operator(c,CAIRO_OPERATOR_CLEAR);
    cairo_paint(c);
    cairo_set_operator(c,CAIRO_OPERATOR_OVER);
    cairo_scale(c,s->scale,s->scale);
    draw_row(c,s);
    cairo_restore(c);
    wl_subsurface_set_position(s->strip_sub,0,s->height-40);
    wl_surface_set_buffer_scale(s->strip,s->scale);
    wl_surface_attach(s->strip,buf->buffer,0,0);
    wl_surface_damage_buffer(s->strip,0,0,INT32_MAX,INT32_MAX);
    wl_surface_commit(s->strip);
    month_place(s);
}
void pills_destroy(struct swaylock_surface *s) {
    struct lock_month *m=&s->month;
    if(m->frame) wl_callback_destroy(m->frame);
    if(m->sub) wl_subsurface_destroy(m->sub);
    if(m->surface) wl_surface_destroy(m->surface);
    page_free(m);
    for(int i=0;i<2;i++) destroy_buffer(&m->buffers[i]);
    if(s->strip_sub) wl_subsurface_destroy(s->strip_sub);
    if(s->strip) wl_surface_destroy(s->strip);
    for(int i=0;i<2;i++) destroy_buffer(&s->strip_buf[i]);
}
static void refresh(struct swaylock_state *st) {
    struct swaylock_surface *s;
    wl_list_for_each(s,&st->surfaces,link) pills_render(s);
}
static void minute(void *data) {
    struct swaylock_state *st=data;
    struct swaylock_surface *s;
    wl_list_for_each(s,&st->surfaces,link) {
        if(s->month.open && s->month.selected<0) {
            page_free(&s->month);
            s->month.page=page_image(&s->month,s->scale,false);
        }
    }
    refresh(st);
    loop_add_timer(st->eventloop,1000*(60-time(NULL)%60),minute,st);
}
static void disconnect_media(void *data) {
    struct swaylock_state *st=data;
    loop_remove_fd(st->eventloop,media);
    close(media); media=-1;
    memset(&view,0,sizeof view);
    refresh(st);
}
static void receive(int fd,short mask,void *data) {
    struct lock_view v;
    ssize_t n=recv(fd,&v,sizeof v,MSG_DONTWAIT);
    if(n==sizeof v) {
        v.title[sizeof v.title-1]=0;
        if(!g_utf8_validate(v.title,-1,NULL)) v.title[0]=0;
        view=v;
        refresh(data);
    } else if(n==0 || (mask&(POLLERR|POLLHUP))) {
        struct swaylock_state *st=data;
        loop_add_timer(st->eventloop,0,disconnect_media,data);
    }
}
void pills_start(struct swaylock_state *st) {
    loop_add_timer(st->eventloop,1000*(60-time(NULL)%60),minute,st);
    struct sockaddr_un a={0};
    if(!lock_address(&a)) return;
    media=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(media<0) return;
    if(connect(media,(void*)&a,sizeof a)) {close(media);media=-1;return;}
    loop_add_fd(st->eventloop,media,POLLIN,receive,st);
}
static int hit(struct swaylock_seat *seat) {
    struct swaylock_surface *s;
    wl_list_for_each(s,&seat->state->surfaces,link) {
        if(s->surface!=seat->focus_surface) continue;
        struct lock_month *m=&s->month;
        double bottom=s->height-seat->py-12;
        if(seat->px>=m->x && seat->px<m->x+m->width && bottom>=0) {
            if(bottom<=28) return CLOCK_HIT;
            if(m->open && bottom<=28+172*m->progress) return PAGE_HIT;
        }
        if(!s->buttons) continue;
        double x=seat->px-s->buttons, y=seat->py-(s->height-37);
        if(y<0 || y>=22 || x<0 || x>=70 || fmod(x,24)>=22) return -1;
        int i=(int)(x/24);
        return (view.enabled&(1<<i))?i:-1;
    }
    return -1;
}
void pills_pointer(struct swaylock_seat *seat,struct wl_surface *surface,double x,double y) {
    seat->focus_surface=surface;seat->px=x;seat->py=y;
    if(!surface) {seat->down=-1;return;}
    if(seat->fade_timer) return;
    int target=hit(seat);
    int hand=target>=0 && target!=PAGE_HIT;
    if(seat->shape && hand!=seat->hand) {
        wp_cursor_shape_device_v1_set_shape(seat->shape,seat->serial,hand?
            WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER:WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
        seat->hand=hand;
    }
}
void pills_click(struct swaylock_seat *seat,bool pressed) {
    int i=hit(seat);
    if(pressed) {seat->down=i;return;}
    if(i==seat->down) {
        struct swaylock_surface *s;
        wl_list_for_each(s,&seat->state->surfaces,link) {
            bool on=s->surface==seat->focus_surface;
            if(on && i==CLOCK_HIT) month_toggle(s);
            else if(s->month.open && (!on || i!=PAGE_HIT)) month_toggle(s);
        }
    }
    if(i>=0 && i<3 && seat->down==i && media>=0) {
        unsigned char cmd=i;
        send(media,&cmd,1,MSG_NOSIGNAL|MSG_DONTWAIT);
    }
    seat->down=-1;
}
void pills_scroll(struct swaylock_seat *seat,uint32_t time,double delta) {
    if(hit(seat)<CLOCK_HIT || !delta) return;
    struct swaylock_surface *s;
    wl_list_for_each(s,&seat->state->surfaces,link) {
        struct lock_month *m=&s->month;
        if(s->surface!=seat->focus_surface || !m->open) continue;
        if(time-m->last_scroll>240 || delta*m->delta<0) m->delta=0;
        m->last_scroll=time;m->delta+=delta;
        if(fabs(m->delta)<10) return;
        int now=this_month(),from=m->selected<0?now:m->selected;
        int direction=m->delta>0?1:-1;
        m->delta=0;
        int to=CLAMP(from+direction,12,119999);
        if(to==from) return;
        cairo_surface_t *snapshot=page_image(m,s->scale,true);
        page_free(m);
        m->selected=to==now?-1:to;
        m->old=snapshot;m->direction=direction;
        m->page=page_image(m,s->scale,false);
        m->slide=g_get_monotonic_time();
        month_render(s);
    }
}
