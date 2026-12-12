#include "lock-wire.h"
#include <glib-unix.h>
#include <sys/stat.h>
typedef struct {
    Music *m;
    int server,client;
    guint accept,read,update;
    struct lock_view last;
    GdkPixbuf *art;
    struct sockaddr_un addr;
} LockBridge;
static void bridge_disconnect(LockBridge *b) {
    g_clear_handle_id(&b->update,g_source_remove);
    g_clear_handle_id(&b->read,g_source_remove);
    if(b->client>=0) close(b->client);
    b->client=-1;
    g_clear_object(&b->art);
    memset(&b->last,0,sizeof b->last);
}
static gboolean bridge_send(gpointer data) {
    LockBridge *b=data;
    Music *m=b->m;
    Card *card=&m->front;
    struct lock_view v={0};
    v.screen=geometry(m).width;
    GtkAllocation clock;
    gtk_widget_get_allocation(m->section[1],&clock);
    v.clock_width=clock.width;
    v.clock_x=clock.x+(m->shifted ? gtk_layer_get_margin(GTK_WINDOW(m->bar),LEFT):
                         (v.screen-gtk_widget_get_allocated_width(m->bar))/2);
    if(m->showing && card->active) {
        v.width=m->requested_width;
        v.left=MAX(12,gtk_layer_get_margin(GTK_WINDOW(m->window),LEFT));
        v.playing=card->playing;
        for(int i=0;i<3;i++) if(gtk_widget_get_sensitive(card->buttons[i])) v.enabled|=1<<i;
        g_strlcpy(v.title,gtk_label_get_text(GTK_LABEL(card->title)),sizeof v.title);
        GdkPixbuf *art=g_object_get_data(G_OBJECT(card->cover),"cover");
        if(art && art==b->art) memcpy(v.art,b->last.art,sizeof v.art);
        else if(art) {
            cairo_surface_t *s=cairo_image_surface_create_for_data((unsigned char*)v.art,CAIRO_FORMAT_ARGB32,40,40,160);
            cairo_t *cr=cairo_create(s);
            int w=gdk_pixbuf_get_width(art),h=gdk_pixbuf_get_height(art);
            cairo_translate(cr,20,20);
            cairo_scale(cr,40./MIN(w,h),40./MIN(w,h));
            gdk_cairo_set_source_pixbuf(cr,art,-w/2.,-h/2.);
            cairo_paint(cr);
            cairo_destroy(cr);
            cairo_surface_destroy(s);
        }
        g_set_object(&b->art,art);
    } else g_clear_object(&b->art);
    if(memcmp(&v,&b->last,sizeof v) && send(b->client,&v,sizeof v,MSG_DONTWAIT|MSG_NOSIGNAL)==sizeof v)
        b->last=v;
    return G_SOURCE_CONTINUE;
}
static gboolean bridge_flush(gpointer data) {
    LockBridge *b=data;
    b->update=0;
    bridge_send(b);
    return G_SOURCE_REMOVE;
}
static void bridge_notify(Music *m) {
    LockBridge *b=m->bridge;
    if(b && b->client>=0 && !b->update) b->update=g_idle_add(bridge_flush,b);
}
static gboolean bridge_action(int fd,GIOCondition cond,gpointer data) {
    LockBridge *b=data;
    unsigned char command[2];
    ssize_t n=recv(fd,command,sizeof command,MSG_DONTWAIT);
    if(n<=0 || (cond&(G_IO_ERR|G_IO_HUP))) {
        b->read=0;
        bridge_disconnect(b);
        return G_SOURCE_REMOVE;
    }
    Card *card=&b->m->front;
    if(n==1 && command[0]<3 && b->m->showing && card->active &&
       gtk_widget_get_sensitive(card->buttons[command[0]]))
        control(card->buttons[command[0]],card);
    return G_SOURCE_CONTINUE;
}
static gboolean bridge_accept(int fd,GIOCondition cond G_GNUC_UNUSED,gpointer data) {
    LockBridge *b=data;
    int peer=accept4(fd,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
    if(peer<0) return G_SOURCE_CONTINUE;
    bridge_disconnect(b);
    b->client=peer;
    b->read=g_unix_fd_add(peer,G_IO_IN|G_IO_ERR|G_IO_HUP,bridge_action,b);
    bridge_send(b);

    return G_SOURCE_CONTINUE;
}
static void bridge_stop(gpointer data) {
    LockBridge *b=data;
    bridge_disconnect(b);
    g_clear_handle_id(&b->accept,g_source_remove);
    g_object_set_data(G_OBJECT(b->m->front.cover),"lock-owner",NULL);
    b->m->bridge=NULL;
    close(b->server);
    unlink(b->addr.sun_path);
    g_free(b);
}
static void bridge_start(Music *m) {
    LockBridge *b=g_new0(LockBridge,1);
    b->m=m; b->client=-1;
    if(!lock_address(&b->addr) || !m->section[1]) {g_free(b);return;}
    b->server=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(b->server<0){g_free(b);return;}
    unlink(b->addr.sun_path);
    if(bind(b->server,(void*)&b->addr,sizeof b->addr) || chmod(b->addr.sun_path,0600) || listen(b->server,2)){
        close(b->server);g_free(b);return;
    }
    b->accept=g_unix_fd_add(b->server,G_IO_IN,bridge_accept,b);
    m->bridge=b;
    g_object_set_data(G_OBJECT(m->front.cover),"lock-owner",m);
}
