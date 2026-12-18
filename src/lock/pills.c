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
#include "lock-row.h"
#include "month-ui.h"
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <signal.h>
#include <fcntl.h>

// Return only the public row snapshot to the paired fade. A missing or
// interrupted cover must never block successful authentication.
void pills_confirm(void) {
    if (!getenv("SWAYLOCK_RETURN_ROW")) return;
    struct stat info;
    if (fstat(3,&info) || !S_ISFIFO(info.st_mode)) return;
    int flags=fcntl(3,F_GETFL);
    if (flags<0 || fcntl(3,F_SETFL,flags|O_NONBLOCK)) return;
    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked,SIGPIPE);
    sigprocmask(SIG_BLOCK,&blocked,NULL);
    (void)write(3,&view,sizeof view);
    close(3);
}

static void draw_row(cairo_t *c,struct swaylock_surface *s) {
    paint_lock_row(c,s->width,&view,&s->buttons,&s->month.x,&s->month.width);
}

// The cover publishes a complete snapshot behind its ready line. Never wait
// on it or on Waybar. The live socket takes over once the event loop starts.
static void initial_row(void) {
    if(!getenv("SWAYLOCK_ROW_STDIN") || !getenv("SWAYLOCK_PAIRED_FADE")) return;
    const int fd=STDIN_FILENO;
    struct stat info;
    if(fstat(fd,&info) || !S_ISFIFO(info.st_mode)) return;
    int n=0;
    struct lock_view snapshot;
    if(!ioctl(fd,FIONREAD,&n) && n>=(int)sizeof snapshot &&
       read(fd,&snapshot,sizeof snapshot)==sizeof snapshot) {
        sanitize_row(&snapshot);
        view=snapshot;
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
    int old_x=s->month.x,old_width=s->month.width;
    draw_row(c,s);
    cairo_restore(c);
    wl_subsurface_set_position(s->strip_sub,0,s->height-40);
    wl_surface_set_buffer_scale(s->strip,s->scale);
    wl_surface_attach(s->strip,buf->buffer,0,0);
    wl_surface_damage_buffer(s->strip,0,0,INT32_MAX,INT32_MAX);
    wl_surface_commit(s->strip);
    month_place(s);
    if(old_x!=s->month.x || old_width!=s->month.width) {
        wl_subsurface_place_above(s->subsurface,s->month.surface);
        wl_subsurface_set_position(s->subsurface,s->month.x,s->height-40);
        if(old_width && old_width!=s->month.width && !s->dirty) {
            s->dirty=true;
            render(s);
        }
    }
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
        sanitize_row(&v);
        if(memcmp(&view,&v,sizeof view)){
            view=v;
            refresh(data);
        }
    } else if(n==0 || (mask&(POLLERR|POLLHUP))) {
        struct swaylock_state *st=data;
        loop_add_timer(st->eventloop,0,disconnect_media,data);
    }
}
void pills_start(struct swaylock_state *st) {
    initial_row();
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
