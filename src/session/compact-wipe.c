// Stretch one column of Mocha Crust pixels horizontally. Only the alpha gradient changes.
#define _GNU_SOURCE
#include <wayland-client.h>
#include <sys/mman.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "wlr-layer-shell-unstable-v1.h"
#include "viewporter.h"

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wp_viewporter *viewporter;
static struct zwlr_layer_shell_v1 *shell;
enum { HEIGHT=2048, SWEEP_MS=220 };
static int n,revealing,configured,painted;
static int64_t start;
static int64_t ms(void){
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec*1000LL+t.tv_nsec/1000000;
}
typedef struct {
    struct wl_buffer *buf;
    uint32_t *pixels;
    int busy;
} Buffer;
typedef struct {
    struct wl_output *output;
    struct wl_surface *surface;
    struct wp_viewport *viewport;
    struct zwlr_layer_surface_v1 *layer;
    int mapped,last;
    Buffer frames[3];
} Screen;
static Screen screens[16];
static void bind_global(void *data,struct wl_registry *r,uint32_t id,const char *type,uint32_t version){
#define BIND(proto,obj,v) if(!strcmp(type,proto##_interface.name) && version>=v) obj=wl_registry_bind(r,id,&proto##_interface,v)
    BIND(wl_compositor,compositor,4);
    BIND(wl_shm,shm,1);
    BIND(wp_viewporter,viewporter,1);
    BIND(zwlr_layer_shell_v1,shell,1);
    if(n<16) { BIND(wl_output,screens[n++].output,1); }
}
static void removed(void *data,struct wl_registry *r,uint32_t id){}
static const struct wl_registry_listener globals={bind_global,removed};
static void released(void *data,struct wl_buffer *b){ ((Buffer*)data)->busy=0; }
static const struct wl_buffer_listener release_listener={released};
static void alloc_buffer(Buffer *b){
    int bytes=HEIGHT*4;
    int fd=memfd_create("layout-wipe",MFD_CLOEXEC);
    if(fd<0 || ftruncate(fd,bytes)) exit(1);
    b->pixels=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if(b->pixels==MAP_FAILED) exit(1);
    struct wl_shm_pool *pool=wl_shm_create_pool(shm,fd,bytes);
    b->buf=wl_shm_pool_create_buffer(pool,0,1,HEIGHT,4,WL_SHM_FORMAT_ARGB8888);
    wl_buffer_add_listener(b->buf,&release_listener,b);
    wl_shm_pool_destroy(pool);
    close(fd);
}
static void configure(void *data,struct zwlr_layer_surface_v1 *l,uint32_t serial,uint32_t w,uint32_t h){
    Screen *s=data;
    zwlr_layer_surface_v1_ack_configure(l,serial);
    wp_viewport_set_destination(s->viewport,w,h);
    if(!s->mapped){s->mapped=1;configured++;}
}
static void closed(void *data,struct zwlr_layer_surface_v1 *l){exit(1);}
static const struct zwlr_layer_surface_v1_listener layer_events={configure,closed};
static void frame(void *data,struct wl_callback *cb,uint32_t time);
static const struct wl_callback_listener callback={frame};
static void draw(Screen *s){
    Buffer *b=NULL;
    for(int i=0;i<3;i++) if(!s->frames[i].busy){b=&s->frames[i];break;}
    if(b){
        if(!b->buf) alloc_buffer(b);
        double t=fmin(1.,(ms()-start)/(double)SWEEP_MS);
        double edge=t*t*(3-2*t)*1.34;
        for(int y=0;y<HEIGHT;y++){
            double a=fmax(0.,fmin(1.,(edge-(y+.5)/HEIGHT)/.34));
            uint32_t opacity=lround(255*a*a*(3-2*a));
            if(revealing) opacity=255-opacity;
            // Wayland ARGB8888 uses premultiplied channels. Mocha Crust #11111b.
            uint32_t rg=(17*opacity+127)/255, blue=(27*opacity+127)/255;
            b->pixels[y]=(opacity<<24)|(rg<<16)|(rg<<8)|blue;
        }
        b->busy=1;
        wl_surface_attach(s->surface,b->buf,0,0);
        wl_surface_damage_buffer(s->surface,0,0,1,HEIGHT);
        s->last=t>=1.;
    }
    wl_callback_add_listener(wl_surface_frame(s->surface),&callback,s);
    wl_surface_commit(s->surface);
}
static void frame(void *data,struct wl_callback *cb,uint32_t time){
    Screen *s=data;
    wl_callback_destroy(cb);
    // Wait for the endpoint frame before resizing or removing the layer.
    if(s->last) painted++;
    else draw(s);
}
static void wait_for(int *count){
    while(*count<n) if(wl_display_dispatch(display)<0) exit(1);
}
static void sweep(int reveal){
    revealing=reveal;
    painted=0;
    start=ms();
    for(int i=0;i<n;i++){
        screens[i].last=0;
        draw(&screens[i]);
    }
    wait_for(&painted);
}
int main(int argc,char **argv){
    if(argc!=2)return 1;
    alarm(4);
    display=wl_display_connect(NULL);
    if(!display)return 1;
    wl_registry_add_listener(wl_display_get_registry(display),&globals,NULL);
    wl_display_roundtrip(display);
    if(!n||!shm||!compositor||!viewporter||!shell)return 1;
    for(int i=0;i<n;i++){
        Screen *s=&screens[i];
        s->surface=wl_compositor_create_surface(compositor);
        s->viewport=wp_viewporter_get_viewport(viewporter,s->surface);
        s->layer=zwlr_layer_shell_v1_get_layer_surface(shell,s->surface,s->output,
            ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,"compact-wipe");
        zwlr_layer_surface_v1_add_listener(s->layer,&layer_events,s);
        zwlr_layer_surface_v1_set_anchor(s->layer,15);
        zwlr_layer_surface_v1_set_exclusive_zone(s->layer,-1);
        wl_surface_commit(s->surface);
    }
    wait_for(&configured);
    sweep(0);
    int result=rename(argv[1],"mode.kdl");
    // Reload immediately to keep the resize inside the opaque interval.
    if(!result){
        pid_t pid=fork();
        if(pid==0){execlp("niri","niri","msg","action","load-config-file",(char*)NULL);_exit(1);}
        int status;
        if(pid<0 || waitpid(pid,&status,0)<0 || status) usleep(200000);
    }
    usleep(120000);
    sweep(1);
    wl_display_disconnect(display);
    return result!=0;
}
