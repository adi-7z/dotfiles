#include <gtk/gtk.h>
#include <glib-unix.h>
#include <math.h>
#include <fcntl.h>
#include "smooth.h"
const size_t wbcffi_version=2;
typedef struct {
    void *obj;
    const char *version;
    GtkContainer *(*root)(void *);
    void (*update)(void *);
} InitInfo;
typedef struct {
    Smooth meter;
    int fd;
    guint source;
} Panel;
#define SYS "/sys/class/backlight/" PANEL "/"
static int number(int fd) {
    char str[32];
    ssize_t n=pread(fd,str,sizeof(str)-1,0);
    if(n<=0) return -1;
    str[n]=0;
    return atoi(str);
}
static gboolean measured(int fd,GIOCondition cond, gpointer data) {
    Panel *panel=data;
    int level=number(fd);
    if(level<0 || (cond&(G_IO_NVAL|G_IO_HUP))) {
        panel->source=0;
        return G_SOURCE_REMOVE;
    }
    gtk_range_set_value(GTK_RANGE(panel->meter.widget),level);
    return G_SOURCE_CONTINUE;
}
void *wbcffi_init(const InitInfo *info,const void *entries G_GNUC_UNUSED,size_t count G_GNUC_UNUSED) {
    Panel *panel=g_new0(Panel,1);
    int maxfd=open(SYS "max_brightness",O_RDONLY|O_CLOEXEC);
    int max=number(maxfd);
    if(maxfd>=0) close(maxfd);
    panel->fd=open(SYS "actual_brightness",O_RDONLY|O_CLOEXEC);
    if(panel->fd<0 || max<=0) return panel;
    GtkWidget *scale=gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,0,max,1.);
    gtk_scale_set_draw_value(GTK_SCALE(scale),FALSE);
    gtk_widget_set_name(scale,"backlight-slider");
    gtk_widget_set_can_focus(scale,FALSE);
    gtk_range_set_value(GTK_RANGE(scale),number(panel->fd));
    gtk_container_add(info->root(info->obj),scale);
    meter_attach(&panel->meter,scale,LIGHT);
    gtk_widget_show(scale);
    panel->source=g_unix_fd_add(panel->fd,G_IO_PRI,measured,panel);
    return panel;
}
void wbcffi_deinit(void *data) {
    Panel *panel=data;
    if(panel->source) g_source_remove(panel->source);
    if(panel->fd>=0) close(panel->fd);
    meter_clear(&panel->meter);
    g_free(panel);
}
