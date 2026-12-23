#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <playerctl/playerctl.h>
#include <math.h>
#include "music-blur.h"
#include "row-motion.h"
#include "menu-fade.h"
#include "popup.h"
#include "calendar.h"
#include "power-row.h"

const size_t wbcffi_version = 2;
typedef struct {
    void *obj;
    const char *version;
    GtkContainer *(*root)(void *);
    void (*update)(void *);
} InitInfo;

typedef struct Music Music;

typedef struct {
    Music *owner;
    GtkWidget *row, *title, *cover, *buttons[3];
    PlayerctlPlayer *active;
    GCancellable *request;
    char *url;
    gboolean playing;
} Card;

struct Music {
    GDBusConnection *bell_bus;
    guint locate, palette_watch;
    GtkCssProvider *menu_css;
    int bell_x,bell_bottom,bell_width,bell_height;
    gpointer finder,bluetooth,wifi,audio,display,battery;
    GFile *mode;
    GFileMonitor *mode_watch,*gap_watch;
    GtkWidget *strip;
    int bottom_margin,strip_height;
    gpointer bridge;
    PlayerctlPlayer *selected;
    GtkWidget *root, *bar, *window, *reveal, *drawer, *others, *lip;
    GtkWidget *tray_window,*tray_box,*tray_parent,*tray_view,*tray_reveal;
    guint tray_idle,tray_watch;
    gboolean tray_hover, tray_closing;
    guint tray_entry_tick, tray_exit_tick;
    gint64 tray_entry_start;
    int tray_entry_from, tray_target;
    gint64 tray_exit_start;
    int tray_exit_width, tray_exit_margin;
    cairo_surface_t *tray_snapshot;

    int tray_width, original_request;
    Card front;
    MonthCard calendar;
    PowerRow power;
    CardBlur blur, sections_blur;
    gulong popup_hook,menu_hook;
    GtkWidget *section[3];
    gboolean sections_dirty;
    GtkAllocation section_rect[3];
    GHashTable *cards;
    gboolean hovering, showing;
    PlayerctlPlayerManager *manager;
    guint idle, pause_timer, motion_tick;
    int pill_width, motion_from, motion_to, motion_width;
    int requested_width, text_width, row_height, resize_from;
    double opacity_from;
    GtkWidget *app_list;
    gint64 motion_start;
    gulong resize;
    gboolean shifted, left, right;
    int left_margin, right_margin, main_width;
};

static void bridge_notify(Music *m);
#define LEFT GTK_LAYER_SHELL_EDGE_LEFT
#define RIGHT GTK_LAYER_SHELL_EDGE_RIGHT
#define BOTTOM GTK_LAYER_SHELL_EDGE_BOTTOM

/* The task owns its cancellable and image data until the worker finishes. */
static void read_cover(GTask *task, gpointer source G_GNUC_UNUSED, gpointer uri, GCancellable *cancel) {
    GFile *file = g_file_new_for_uri(uri);
    GError *error = NULL;
    GFileInputStream *stream = g_file_read(file, cancel, &error);
    GdkPixbuf *pix = NULL;
    if (stream) {
        pix = gdk_pixbuf_new_from_stream_at_scale(G_INPUT_STREAM(stream), 64, 64, TRUE, cancel, &error);
        g_object_unref(stream);
    }
    g_object_unref(file);
    if (error) g_task_return_error(task, error);
    else g_task_return_pointer(task, pix, g_object_unref);
}

static void cover_ready(GObject *widget, GAsyncResult *result, gpointer unused G_GNUC_UNUSED) {
    GTask *task = G_TASK(result);
    if (g_cancellable_is_cancelled(g_task_get_cancellable(task))) return;
    GdkPixbuf *pix = g_task_propagate_pointer(task, NULL);
    g_object_set_data_full(widget, "cover", pix, pix ? g_object_unref : NULL);
    gtk_widget_queue_draw(GTK_WIDGET(widget));
    Music *owner=g_object_get_data(widget,"lock-owner");
    if(owner) bridge_notify(owner);
}

static void set_cover(Card *m, const char *url) {
    if (!g_strcmp0(url, m->url)) return;
    if (m->request) g_cancellable_cancel(m->request);
    g_clear_object(&m->request);
    g_free(m->url);
    m->url = g_strdup(url);
    g_object_set_data(G_OBJECT(m->cover), "cover", NULL);
    gtk_widget_queue_draw(m->cover);
    if (!url || !(g_str_has_prefix(url,"file://") || g_str_has_prefix(url,"https://") ||
                  g_str_has_prefix(url,"http://"))) return;
    m->request = g_cancellable_new();
    GTask *task = g_task_new(m->cover, m->request, cover_ready, NULL);
    g_task_set_task_data(task, g_strdup(url), g_free);
    g_task_run_in_thread(task, read_cover);
    g_object_unref(task);
}

static gboolean draw_cover(GtkWidget *w, cairo_t *cr, gpointer unused G_GNUC_UNUSED) {
    double x = gtk_widget_get_allocated_width(w)/2., y = gtk_widget_get_allocated_height(w)/2.;
    double r = MIN(x,y);
    cairo_arc(cr,x,y,r,0,2*G_PI);
    cairo_set_source_rgb(cr,0.35,0.36,0.44);
    cairo_fill(cr);
    cairo_arc(cr,x,y,MAX(0.,r-1),0,2*G_PI);
    cairo_clip(cr);
    GdkPixbuf *pix = g_object_get_data(G_OBJECT(w),"cover");
    if (pix) {
        int pw=gdk_pixbuf_get_width(pix), ph=gdk_pixbuf_get_height(pix);
        double scale=2*r/MIN(pw,ph);
        cairo_translate(cr,x-pw*scale/2,y-ph*scale/2);
        cairo_scale(cr,scale,scale);
        gdk_cairo_set_source_pixbuf(cr,pix,0,0);
        cairo_paint(cr);
    } else {
        cairo_set_source_rgb(cr,.19,.20,.27);
        cairo_paint(cr);
        cairo_select_font_face(cr,"sans",CAIRO_FONT_SLANT_NORMAL,CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr,r*1.35);
        cairo_text_extents_t e;
        cairo_text_extents(cr,"♪",&e);
        cairo_move_to(cr,x-e.width/2-e.x_bearing,y-e.height/2-e.y_bearing);
        cairo_set_source_rgb(cr,.80,.84,.96);
        cairo_show_text(cr,"♪");
    }
    return TRUE;
}

static void restore(Music *m) {
    if (!m->shifted) return;
    GtkWindow *bar=GTK_WINDOW(m->bar);
    gtk_layer_set_anchor(bar,LEFT,m->left);
    gtk_layer_set_anchor(bar,RIGHT,m->right);
    gtk_layer_set_margin(bar,LEFT,m->left_margin);
    gtk_layer_set_margin(bar,RIGHT,m->right_margin);
    int request_height;
    gtk_widget_get_size_request(m->bar,NULL,&request_height);
    gtk_widget_set_size_request(m->bar,m->original_request,request_height);
    m->shifted=FALSE;
}

static GdkRectangle geometry(Music *m) {
    GdkMonitor *mon=gtk_layer_get_monitor(GTK_WINDOW(m->bar));
    if (!mon) mon=gdk_display_get_monitor_at_window(gtk_widget_get_display(m->bar),gtk_widget_get_window(m->bar));
    GdkRectangle rect={0};
    if (mon) gdk_monitor_get_geometry(mon,&rect);
    return rect;
}

/* Keep the clock on the monitor midpoint until either neighbouring
 * section needs that space. GTK allocates all three in one coordinate space. */
static void place_clock(Music *m) {
    GtkAllocation l,c,r;
    if (!m->section[0] || !m->section[1] || !m->section[2]) return;
    gtk_widget_get_allocation(m->section[0],&l);
    gtk_widget_get_allocation(m->section[1],&c);
    gtk_widget_get_allocation(m->section[2],&r);
    int space=r.x-l.x-l.width-c.width-72;
    if (space<0) return;
    int gap=MIN(8,space/2);
    int origin=m->shifted ? gtk_layer_get_margin(GTK_WINDOW(m->bar),LEFT) : 0;
    int span=m->shifted ? geometry(m).width : gtk_widget_get_allocated_width(m->bar);
    int center=(span-c.width+1)/2-origin;
    int x=CLAMP(center,l.x+l.width+36+gap,r.x-c.width-36-gap);
    RowMotion *row=g_object_get_data(G_OBJECT(m->section[0]),"waybar-row-motion");
    if (row && row->tick) {
        int end=CLAMP(center,l.x+row->target+36+gap,r.x-c.width-36-gap);
        int start=center+row->clock_from;
        x=CLAMP((int)round(start+(end-start)*row->progress),l.x+l.width+36+gap,r.x-c.width-36-gap);
    }
    if (row) row->clock_offset=x-center;
    if (x!=c.x) {
        c.x=x;
        gtk_widget_size_allocate(m->section[1],&c);
        m->sections_dirty=TRUE;

    }
    if(m->bell_bus && c.width>1){
        GdkRectangle screen=geometry(m);
        int bx=x+c.width+22+(m->shifted?origin:(screen.width-span)/2);
        int bottom=gtk_layer_get_margin(GTK_WINDOW(m->bar),BOTTOM);
        if(bx!=m->bell_x || bottom!=m->bell_bottom || screen.width!=m->bell_width || screen.height!=m->bell_height){
            g_dbus_connection_emit_signal(m->bell_bus,NULL,"/org/waybar/Bell","org.waybar.Bell",
                "Customize",g_variant_new("(iiii)",bx-c.width-44,bottom,screen.width,screen.height),NULL);
            m->bell_x=bx;m->bell_bottom=bottom;m->bell_width=screen.width;m->bell_height=screen.height;
            g_dbus_connection_emit_signal(m->bell_bus,NULL,"/org/waybar/Bell","org.waybar.Bell",
                "Position",g_variant_new("(iiii)",bx,bottom,screen.width,screen.height),NULL);
        }
    }
}
static double menu_alpha=.69;
static void update_menu_tint(Music *m){
    g_autofree char *path=g_build_filename(g_get_user_config_dir(),"waybar","appearance.json",NULL);
    g_autofree char *json=NULL;
    int percent=69;
    if(g_file_get_contents(path,&json,NULL,NULL)){
        const char *key=strstr(json,"\"menu_opacity\"");
        const char *colon=key?strchr(key,':'):NULL;
        if(colon)percent=CLAMP(atoi(colon+1),35,100);
    }
    menu_alpha=percent/100.;
    char val[G_ASCII_DTOSTR_BUF_SIZE],cal[G_ASCII_DTOSTR_BUF_SIZE],foot[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_dtostr(val,sizeof val,menu_alpha);
    double body=MIN(1.,menu_alpha/.90);
    g_ascii_dtostr(cal,sizeof cal,body);
    g_ascii_dtostr(foot,sizeof foot,MIN(1.,.05/MAX(.001,.90-menu_alpha)));
    g_autofree char *css=g_strdup_printf(
        "window.wb-menu.wb-glass menu {background:rgba(30,30,46,%s);}"
        ".modules-center.expanded {background-color:rgba(30,30,46,%s);"
        "background-image:linear-gradient(to top,rgba(30,30,46,%s) 26px,transparent 38px);}",val,cal,foot);
    gtk_css_provider_load_from_data(m->menu_css,css,-1,NULL);
}
static void menu_changed(GDBusConnection *bus G_GNUC_UNUSED,const char *sender G_GNUC_UNUSED,
    const char *path G_GNUC_UNUSED,const char *iface G_GNUC_UNUSED,const char *member G_GNUC_UNUSED,
    GVariant *args G_GNUC_UNUSED,gpointer data){ update_menu_tint(data); }

static void bell_locate(GDBusConnection *bus G_GNUC_UNUSED,const char *sender G_GNUC_UNUSED,
    const char *path G_GNUC_UNUSED,const char *iface G_GNUC_UNUSED,const char *member G_GNUC_UNUSED,
    GVariant *args G_GNUC_UNUSED,gpointer data){
    Music *m=data;
    m->bell_x=0;place_clock(m);
}

static void position(Music *m, int pill_width) {
    GdkRectangle rect=geometry(m);
    if (!m->shifted) m->main_width=gtk_widget_get_allocated_width(m->bar);
    int right_space=m->tray_width+MIN(8,m->tray_width);
    int edge=m->strip?0:m->bottom_margin;
    int main_width=MIN(m->main_width,MAX(1,rect.width-2*edge-pill_width-MIN(8,pill_width)-right_space));
    int requested_height;
    gtk_widget_get_size_request(m->bar,NULL,&requested_height);
    gtk_widget_set_size_request(m->bar,main_width,requested_height);
    int gap=MIN(8,pill_width);
    int left=MAX(0,(rect.width-main_width-pill_width-gap-right_space)/2);
    if (m->tray_window && !m->tray_closing) gtk_layer_set_margin(GTK_WINDOW(m->tray_window),RIGHT,MAX(edge,rect.width-left-pill_width-gap-main_width-right_space));
    /* Keep the layer full-sized. Its right edge follows the space reserved
     * by the main bar, even when a tray transition is running too. */
    gtk_layer_set_margin(GTK_WINDOW(m->window),LEFT,left+pill_width-m->pill_width);
    gtk_layer_set_margin(GTK_WINDOW(m->bar),LEFT,left+pill_width+gap);
    gtk_layer_set_margin(GTK_WINDOW(m->bar),RIGHT,MAX(0,rect.width-main_width-left-pill_width-gap));
    gtk_layer_set_anchor(GTK_WINDOW(m->bar),RIGHT,TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(m->bar),LEFT,TRUE);
    m->shifted=TRUE;
    place_clock(m);
    month_hole(&m->calendar);
}

static void size_cards(Music *m,int width,int height) {
    m->pill_width=width;
    m->row_height=height;
    gtk_widget_set_size_request(m->front.row,width,height);
    gtk_widget_set_size_request(m->front.cover,MAX(12,height-8),MAX(12,height-8));
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter,m->cards);
    while(g_hash_table_iter_next(&iter,NULL,&value)) {
        Card *card=value;
        gtk_widget_set_size_request(card->row,width-20,height);
        gtk_widget_set_size_request(card->cover,MAX(12,height-8),MAX(12,height-8));
    }
}

/* One timeline for the music surface and the main bar. No zero-width
 * layer configure or revealer completion callback can restore a stale frame. */
static gboolean move_frame(GtkWidget *bar G_GNUC_UNUSED, GdkFrameClock *clock, gpointer data) {
    Music *m=data;
    double t=CLAMP((gdk_frame_clock_get_frame_time(clock)-m->motion_start)/220000.,0.,1.);
    double eased=row_ease(t);
    int width=(int)round(m->motion_from+(m->motion_to-m->motion_from)*eased);
    int row=m->showing ? (int)round(m->resize_from+(m->motion_to-m->resize_from)*eased) : m->pill_width;
    /* Resizing an already visible title should never change its opacity. */
    double opacity=m->showing ? 1. : 0.;
    gtk_widget_set_opacity(m->reveal,m->opacity_from+(opacity-m->opacity_from)*eased);
    if (width!=m->motion_width || row!=m->pill_width) {
        if(row!=m->pill_width) size_cards(m,row,m->row_height);
        m->motion_width=width;
        position(m,width);
    }
    if (!m->showing && !width) {
        gtk_widget_hide(m->window);
        set_cover(&m->front,NULL);
    } else if (t<1.) return G_SOURCE_CONTINUE;
    bridge_notify(m);
    m->motion_tick=0;
    return G_SOURCE_REMOVE;
}

static void move_to(Music *m,int width) {
    if (m->motion_to==width) return;
    m->resize_from=m->pill_width;
    m->opacity_from=gtk_widget_get_opacity(m->reveal);
    m->motion_from=m->motion_width;
    m->motion_to=width;
    m->motion_start=g_get_monotonic_time();
    if (!m->motion_tick)
        m->motion_tick=gtk_widget_add_tick_callback(m->bar,move_frame,m,NULL);
}

static gboolean collapse(gpointer data) {
    Music *m=data;
    m->pause_timer=0;
    if (!m->showing) return G_SOURCE_REMOVE;
    m->showing=FALSE;
    bridge_notify(m);
    m->hovering=FALSE;
    g_clear_object(&m->selected);
    gtk_revealer_set_reveal_child(GTK_REVEALER(m->drawer),FALSE);
    move_to(m,0);
    return G_SOURCE_REMOVE;
}

/* Measure the full label without changing the ellipsized GTK layout. */
static int music_text_width(GtkWidget *label) {
    PangoLayout *layout=pango_layout_copy(gtk_label_get_layout(GTK_LABEL(label)));
    pango_layout_set_ellipsize(layout,PANGO_ELLIPSIZE_NONE);
    pango_layout_set_width(layout,-1);
    int width;
    pango_layout_get_pixel_size(layout,&width,NULL);
    g_object_unref(layout);
    return width;
}
static int music_room(Music *m,int screen) {
    int fixed=0,clock=0,right=0,apps=0;
    if(!m->section[0] || !m->section[1] || !m->section[2]) return MAX(150,screen-32-m->main_width);
    gtk_widget_get_preferred_width(m->section[0],&fixed,NULL);
    gtk_widget_get_preferred_width(m->section[1],NULL,&clock);
    clock+=72;
    gtk_widget_get_preferred_width(m->section[2],NULL,&right);
    if(m->app_list) gtk_widget_get_preferred_width(m->app_list,NULL,&apps);
    /* Use the unscrolled list, never the current viewport size. Otherwise
     * shrinking the bar could feed back into another increase in title width. */
    int normal=m->shifted ? m->main_width : gtk_widget_get_allocated_width(m->bar);
    int left=MIN(fixed+apps,MAX(fixed,normal-clock-right-16));
    int tray=m->tray_target ? m->tray_target+8 : 0;
    int total=screen-2*(m->strip?0:m->bottom_margin)-tray-8-(left+clock+right+16);
    return MAX(150,total);
}
static void fit_bar(Music *m) {
    int height=gtk_widget_get_allocated_height(m->section[2]);
    if (height<8 || !gtk_widget_get_window(m->bar)) return;
    /* Row border and padding, cover, title insets, transport buttons. */
    int chrome=6+MAX(12,height-8)+12;
    for(int i=0;i<3;i++) {
        int button=0;
        gtk_widget_get_preferred_width(m->front.buttons[i],NULL,&button);
        chrome+=button;
    }
    int desired=MAX(150,chrome+m->text_width+2);
    int screen=geometry(m).width;
    /* Cap long titles at 24% of the output while preserving the transport controls. */
    int limit=MAX(150,(int)lround(screen*.24));
    m->requested_width=MIN(desired,MIN(limit,music_room(m,screen)));
    if(!gtk_widget_get_visible(m->window)){
        if(m->pill_width!=m->requested_width || height!=m->row_height)
            size_cards(m,m->requested_width,height);
    }
    else if(height!=m->row_height) size_cards(m,m->pill_width,height);
    if(m->showing) move_to(m,m->requested_width);
    gtk_layer_set_margin(GTK_WINDOW(m->window),BOTTOM,gtk_layer_get_margin(GTK_WINDOW(m->bar),BOTTOM));
}

static void main_resized(GtkWidget *w G_GNUC_UNUSED, GtkAllocation *a G_GNUC_UNUSED, Music *m) {
    m->sections_dirty=TRUE;
    place_clock(m);
    month_hole(&m->calendar);
    fit_bar(m);
    bridge_notify(m);

}

static void select_card(Card *card) {
    if (card->active && card->owner->hovering)
        g_set_object(&card->owner->selected,card->active);
}

static void focus_title(GtkButton *button G_GNUC_UNUSED, Card *m) {
    if (!m->active) return;
    select_card(m);
    char *instance=NULL;
    g_object_get(m->active,"player-instance",&instance,NULL);
    char *title=playerctl_player_get_title(m->active,NULL);
    char *path=g_build_filename(g_get_user_config_dir(),"waybar","scripts","focus-player.py",NULL);
    char *argv[]={path,instance,title ? title : "",NULL};
    if (instance) g_spawn_async(NULL,argv,NULL,0,NULL,NULL,NULL,NULL);
    g_free(path); g_free(title); g_free(instance);
}

static void triangle(cairo_t *cr,double x,double direction) {
    cairo_move_to(cr,x,-4);
    cairo_line_to(cr,x+direction*5,0);
    cairo_line_to(cr,x,4);
    cairo_close_path(cr);
}

typedef struct {
    guint tick;
    gint64 pressed, changed;
    double from, pause;
    gboolean target;
} TransportMotion;

static gboolean transport_frame(GtkWidget *area,GdkFrameClock *clock,gpointer data) {
    TransportMotion *motion=data;
    gint64 now=gdk_frame_clock_get_frame_time(clock);
    double t=row_ease((now-motion->changed)/175000.);
    motion->pause=motion->from+(motion->target-motion->from)*t;
    gtk_widget_queue_draw(area);
    if(t<1 || now-motion->pressed<220000) return G_SOURCE_CONTINUE;
    motion->tick=0;
    return G_SOURCE_REMOVE;
}

static void animate_transport(GtkWidget *button,int state) {
    GtkWidget *area=gtk_bin_get_child(GTK_BIN(button));
    TransportMotion *motion=g_object_get_data(G_OBJECT(area),"motion");
    gint64 now=g_get_monotonic_time();
    if(state<0) motion->pressed=now;
    else {
        motion->changed=now;
        motion->from=motion->pause;
        motion->target=state;
        if(!gtk_widget_get_mapped(area)){
            motion->pause=motion->from=state;
            return;
        }
    }
    if(!motion->tick)
        motion->tick=gtk_widget_add_tick_callback(area,transport_frame,motion,NULL);
}

static gboolean transport_icon(GtkWidget *area,cairo_t *cr,Card *m G_GNUC_UNUSED) {
    int index=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(area),"index"));
    cairo_translate(cr,gtk_widget_get_allocated_width(area)/2.,gtk_widget_get_allocated_height(area)/2.);
    GtkStyleContext *style=gtk_widget_get_style_context(area);
    GdkRGBA color;
    gtk_style_context_get_color(style,gtk_style_context_get_state(style),&color);
    gdk_cairo_set_source_rgba(cr,&color);
    TransportMotion *motion=g_object_get_data(G_OBJECT(area),"motion");
    double t=CLAMP((g_get_monotonic_time()-motion->pressed)/220000.,0.,1.);
    double pulse=t<.28 ? row_ease(t/.28) : 1-row_ease((t-.28)/.72);
    double scale=1-.18*pulse+.045*sin(G_PI*t);
    cairo_scale(cr,scale,scale);
    if(index==1){
        double pause=motion->pause;
        cairo_save(cr);
        cairo_scale(cr,1-.32*pause,1-.32*pause);
        triangle(cr,-2,1.3);
        color.alpha=1-pause;
        gdk_cairo_set_source_rgba(cr,&color);
        cairo_fill(cr);
        cairo_restore(cr);
        cairo_scale(cr,.68+.32*pause,.68+.32*pause);
        cairo_rectangle(cr,-3.5,-4,2.5,8);
        cairo_rectangle(cr,1,-4,2.5,8);
        color.alpha=pause;
        gdk_cairo_set_source_rgba(cr,&color);
        cairo_fill(cr);
    } else {
        double d=index==2 ? 1 : -1;
        double travel=row_ease(t);
        // The leading arrow exits as a new one takes its place.
        for(int i=-1;i<=1;i++){
            color.alpha=i<0?travel:i>0?1-travel:1;
            if(color.alpha<=0)continue;
            gdk_cairo_set_source_rgba(cr,&color);
            triangle(cr,(-4.5+6*(i+travel))*d,d);
            cairo_fill(cr);
        }
    }
    return TRUE;
}

static void control(GtkWidget *w, Card *m) {
    if (!m->active) return;
    animate_transport(w,-1);
    select_card(m);
    if (w==m->buttons[0]) playerctl_player_previous(m->active,NULL);
    else if (w==m->buttons[2]) playerctl_player_next(m->active,NULL);
    else playerctl_player_play_pause(m->active,NULL);
}

static void highlight_title(GtkWidget *button, GtkStateFlags previous G_GNUC_UNUSED, Card *card) {
    GtkStyleContext *style=gtk_widget_get_style_context(card->row);
    if (gtk_widget_get_state_flags(button) & (GTK_STATE_FLAG_PRELIGHT | GTK_STATE_FLAG_ACTIVE))
        gtk_style_context_add_class(style,"title-hover");
    else
        gtk_style_context_remove_class(style,"title-hover");
}

static void make_card(Card *m,Music *owner) {
    m->owner=owner;
    m->row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0);
    gtk_widget_set_name(m->row,"music-row");
    m->cover=gtk_drawing_area_new();
    gtk_box_pack_start(GTK_BOX(m->row),m->cover,FALSE,FALSE,0);
    g_signal_connect(m->cover,"draw",G_CALLBACK(draw_cover),NULL);
    m->title=gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(m->title),0);
    gtk_label_set_ellipsize(GTK_LABEL(m->title),PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(m->title),1);
    GtkWidget *title_button=gtk_button_new();
    gtk_widget_set_name(title_button,"music-title");
    gtk_container_add(GTK_CONTAINER(title_button),m->title);
    gtk_box_pack_start(GTK_BOX(m->row),title_button,TRUE,TRUE,0);
    g_signal_connect(title_button,"state-flags-changed",G_CALLBACK(highlight_title),m);
    g_signal_connect(title_button,"clicked",G_CALLBACK(focus_title),m);
    const char *tips[]={"Previous track","Pause","Next track"};
    for (int i=0;i<3;i++) {
        m->buttons[i]=gtk_button_new();
        gtk_widget_set_valign(m->buttons[i],GTK_ALIGN_CENTER);
        gtk_style_context_add_class(gtk_widget_get_style_context(m->buttons[i]),"transport");
        GtkWidget *area=gtk_drawing_area_new();
        gtk_container_add(GTK_CONTAINER(m->buttons[i]),area);
        g_object_set_data(G_OBJECT(area),"index",GINT_TO_POINTER(i));
        g_object_set_data_full(G_OBJECT(area),"motion",g_new0(TransportMotion,1),g_free);
        g_signal_connect(area,"draw",G_CALLBACK(transport_icon),m);
        atk_object_set_name(gtk_widget_get_accessible(m->buttons[i]),tips[i]);
        gtk_box_pack_start(GTK_BOX(m->row),m->buttons[i],FALSE,FALSE,0);
        g_signal_connect(m->buttons[i],"clicked",G_CALLBACK(control),m);
    }
}

// Browsers recycle one MPRIS player for every short video. Wait for a
// stable title before changing the artwork, measuring text or moving bars.
typedef struct {
    Music *owner;
    guint timer;
    char *identity;
} BrowserTrack;

static void refresh(Music *m);
static BrowserTrack *browser_track(PlayerctlPlayer *player) {
    return g_object_get_data(G_OBJECT(player),"waybar-browser-track");
}
static void free_browser_track(gpointer data) {
    BrowserTrack *track=data;
    if(track->timer)g_source_remove(track->timer);
    g_free(track->identity);
    g_free(track);
}
static gboolean browser_settled(gpointer data) {
    BrowserTrack *track=data;
    track->timer=0;
    refresh(track->owner);
    return G_SOURCE_REMOVE;
}
static gboolean defer_browser(PlayerctlPlayer *player) {
    BrowserTrack *track=browser_track(player);
    if(!track)return FALSE;
    g_autofree char *title=playerctl_player_get_title(player,NULL);
    g_autofree char *artist=playerctl_player_get_artist(player,NULL);
    g_autofree char *key=g_strdup_printf("%s\n%s",title?title:"",artist?artist:"");
    if(g_strcmp0(track->identity,key)){
        g_free(track->identity);
        track->identity=g_steal_pointer(&key);
        if(track->timer)g_source_remove(track->timer);
        track->timer=g_timeout_add(2000,browser_settled,track);
    }
    return track->timer!=0;
}
static void update_card(Card *m, PlayerctlPlayer *chosen) {
    BrowserTrack *track=browser_track(chosen);
    gboolean hold=track && track->timer && chosen==m->active;
    g_set_object(&m->active,chosen);
    GVariant *meta=NULL;
    PlayerctlPlaybackStatus state;
    gboolean prev,next,play,pause;
    g_object_get(chosen,"metadata",&meta,"playback-status",&state,"can-go-previous",&prev,
                 "can-go-next",&next,"can-play",&play,"can-pause",&pause,NULL);
    if(!hold){
        char *artist=playerctl_player_get_artist(chosen,NULL), *title=playerctl_player_get_title(chosen,NULL);
        char *line=artist && *artist && title && *title ? g_strdup_printf("%s - %s",title,artist)
            : g_strdup(title && *title ? title : artist && *artist ? artist : "Now playing");
        gtk_label_set_single_line_mode(GTK_LABEL(m->title),TRUE);
        gtk_label_set_text(GTK_LABEL(m->title),line);
        if(m==&m->owner->front) m->owner->text_width=music_text_width(m->title);
        g_free(line); g_free(artist); g_free(title);
        const char *url=NULL;
        if (meta) g_variant_lookup(meta,"mpris:artUrl","&s",&url);
        set_cover(m,url);
    }
    if (meta) g_variant_unref(meta);
    gboolean playing=state==PLAYERCTL_PLAYBACK_STATUS_PLAYING;
    if(m->playing!=playing) animate_transport(m->buttons[1],playing);
    m->playing=playing;
    gtk_widget_set_sensitive(m->buttons[0],prev);
    gtk_widget_set_sensitive(m->buttons[1],playing ? pause : play);
    gtk_widget_set_sensitive(m->buttons[2],next);
    for(int i=0;i<3;i++) hand_widget(m->buttons[i],NULL);
    atk_object_set_name(gtk_widget_get_accessible(m->buttons[1]),playing ? "Pause" : "Play");
}

static void clear_card(Card *c) {
    if (c->request) g_cancellable_cancel(c->request);
    g_clear_object(&c->request);
    g_clear_object(&c->active);
    g_free(c->url);
    gtk_widget_destroy(c->row);
}

static void free_card(gpointer data) {
    clear_card(data);
    g_free(data);
}

static void show_stack(Music *m) {
    gboolean multiple=g_hash_table_size(m->cards)>0;
    gtk_widget_set_visible(m->lip,multiple && !m->hovering);
    gtk_revealer_set_reveal_child(GTK_REVEALER(m->drawer),multiple && m->hovering);
}



static gboolean crossing(GtkWidget *w G_GNUC_UNUSED,GdkEventCrossing *e,Music *m) {
    if (!m->showing) return FALSE;
    if (e->detail!=GDK_NOTIFY_INFERIOR && e->mode==GDK_CROSSING_NORMAL) {
        m->hovering=e->type==GDK_ENTER_NOTIFY;
        show_stack(m);
        if (!m->hovering && m->manager &&
            m->showing) {
            refresh(m);
            g_clear_object(&m->selected);
        }
    }
    return FALSE;
}

static void sync_stack(Music *m,GList *players,PlayerctlPlayer *front) {
    GHashTableIter iter;
    gpointer key;
    g_hash_table_iter_init(&iter,m->cards);
    while (g_hash_table_iter_next(&iter,&key,NULL))
        if (key==front || !g_list_find(players,key)) g_hash_table_iter_remove(&iter);
    int height=gtk_widget_get_allocated_height(m->section[2]);
    for (GList *it=players;it;it=it->next) {
        PlayerctlPlayer *player=it->data;
        if (player==front) continue;
        Card *card=g_hash_table_lookup(m->cards,player);
        if (!card) {
            card=g_new0(Card,1);
            make_card(card,m);
            gtk_widget_set_halign(card->row,GTK_ALIGN_CENTER);
            gtk_box_pack_start(GTK_BOX(m->others),card->row,FALSE,FALSE,0);
            g_hash_table_insert(m->cards,player,card);
        }
        update_card(card,player);
        char *instance=NULL;
        g_object_get(player,"player-instance",&instance,NULL);
        if (instance) {
            if (!*gtk_label_get_text(GTK_LABEL(card->title)) ||
                !strcmp(gtk_label_get_text(GTK_LABEL(card->title)),"Now playing"))
                gtk_label_set_text(GTK_LABEL(card->title),instance);
            g_free(instance);
        }
        gtk_widget_set_size_request(card->row,MAX(1,m->pill_width-20),height);
        gtk_widget_set_size_request(card->cover,MAX(12,height-8),MAX(12,height-8));
        gtk_widget_show_all(card->row);
    }
    show_stack(m);
}

static gboolean paused_track_has_metadata(PlayerctlPlayer *player) {
    GVariant *metadata=NULL;
    g_object_get(player,"metadata",&metadata,NULL);
    if (!metadata) return FALSE;

    const char *title=NULL, *url=NULL, *track=NULL;
    g_variant_lookup(metadata,"xesam:title","&s",&title);
    g_variant_lookup(metadata,"xesam:url","&s",&url);
    if (!g_variant_lookup(metadata,"mpris:trackid","&o",&track))
        g_variant_lookup(metadata,"mpris:trackid","&s",&track);
    gboolean has_track=(title && *title) || (url && *url) ||
        (track && *track && strcmp(track,"/") &&
         strcmp(track,"/org/mpris/MediaPlayer2/TrackList/NoTrack"));
    g_variant_unref(metadata);
    return has_track;
}

static void refresh(Music *m) {
    GList *managed=NULL;
    g_object_get(m->manager,"players",&managed,NULL);
    GList *players=NULL;
    PlayerctlPlayer *chosen=NULL;
    gboolean paused=FALSE;
    for (GList *it=managed;it;it=it->next) {
        PlayerctlPlaybackStatus state;
        g_object_get(it->data,"playback-status",&state,NULL);
        BrowserTrack *track=browser_track(it->data);
        if(track && track->timer){
            if(it->data!=m->front.active && !g_hash_table_contains(m->cards,it->data))continue;
            // Ignore brief empty/stopped states between clips.
            if(state==PLAYERCTL_PLAYBACK_STATUS_STOPPED || !paused_track_has_metadata(it->data))
                state=PLAYERCTL_PLAYBACK_STATUS_PLAYING;
        }
        if (state==PLAYERCTL_PLAYBACK_STATUS_PLAYING) {
            if (!chosen || it->data==m->front.active) chosen=it->data;
        } else if (state==PLAYERCTL_PLAYBACK_STATUS_PAUSED && paused_track_has_metadata(it->data)) {
            if (it->data==m->front.active) paused=TRUE;
        } else {
            continue;
        }
        players=g_list_prepend(players,it->data);
    }
    players=g_list_reverse(players);
    if (!chosen && paused && m->showing) {
        chosen=m->front.active;
        if (!m->pause_timer) m->pause_timer=g_timeout_add_seconds(5 * 60,collapse,m);
    } else if (m->pause_timer) {
        g_source_remove(m->pause_timer);
        m->pause_timer=0;
    }
    if (!chosen) {
        g_clear_object(&m->front.active);
        sync_stack(m,NULL,NULL);
        g_list_free(players);
        collapse(m);
        return;
    }
    if (m->hovering && g_list_find(players,m->front.active))
        chosen=m->front.active;
    else if (!m->hovering && m->selected && g_list_find(players,m->selected))
        chosen=m->selected;
    m->sections_dirty=TRUE;
    place_clock(m);
    month_hole(&m->calendar);
    update_card(&m->front,chosen);
    fit_bar(m);
    sync_stack(m,players,chosen);
    g_list_free(players);
    m->showing=TRUE;
    bridge_notify(m);
    if (!gtk_widget_get_visible(m->window)) {
        gtk_widget_set_opacity(m->reveal,0.);
        position(m,m->motion_width);
    }
    move_to(m,m->requested_width);
    gtk_widget_show(m->window);
}

static void changed(PlayerctlPlayer *p, gpointer value G_GNUC_UNUSED, Music *m) {
    if(!defer_browser(p))refresh(m);
}
static void status_changed(PlayerctlPlayer *p, PlayerctlPlaybackStatus state, Music *m) {
    BrowserTrack *track=browser_track(p);
    if(track && state==PLAYERCTL_PLAYBACK_STATUS_STOPPED && !track->timer)
        track->timer=g_timeout_add(400,browser_settled,track);
    else refresh(m);
}
static void add_player(PlayerctlPlayerManager *manager, PlayerctlPlayerName *name, Music *m) {
    if (!g_strcmp0(name->name,"playerctld")) return;
    PlayerctlPlayer *p=playerctl_player_new_from_name(name,NULL);
    if (!p) return;
    const char *browsers[]={"brave","chromium","chrome","google-chrome","firefox","microsoft-edge","vivaldi","opera",NULL};
    if(g_strv_contains(browsers,name->name)){
        BrowserTrack *track=g_new0(BrowserTrack,1);
        track->owner=m;
        g_object_set_data_full(G_OBJECT(p),"waybar-browser-track",track,free_browser_track);
        defer_browser(p);
    }
    g_signal_connect(p,"metadata",G_CALLBACK(changed),m);
    g_signal_connect(p,"playback-status",G_CALLBACK(status_changed),m);
    playerctl_player_manager_manage_player(manager,p);
    g_object_unref(p);
    refresh(m);
}
static void vanished(PlayerctlPlayerManager *manager G_GNUC_UNUSED, PlayerctlPlayer *p, Music *m) {
    g_object_set_data(G_OBJECT(p),"waybar-browser-track",NULL);
    g_signal_handlers_disconnect_by_data(p,m);
    refresh(m);
}
static void unmap_music(GtkWidget *window G_GNUC_UNUSED, Music *m) {
    release_effect(&m->blur);
}

static void find_sections(GtkWidget *widget, gpointer data) {
    Music *m=data;
    if(gtk_style_context_has_class(gtk_widget_get_style_context(widget),"apps") &&
       !strcmp(gtk_widget_get_name(widget),"workspaces")) m->app_list=widget;
    static const char *classes[]={"modules-left","modules-center","modules-right"};
    for (int i=0;i<3;i++) {
        if (gtk_style_context_has_class(gtk_widget_get_style_context(widget),classes[i])) {
            m->section[i]=widget;
            if(i==2) return;
        }
    }
    if (GTK_IS_CONTAINER(widget)) gtk_container_foreach(GTK_CONTAINER(widget),find_sections,m);
}

static void unmap_sections(GtkWidget *window G_GNUC_UNUSED,Music *m) {
    release_effect(&m->sections_blur);
    m->sections_dirty=TRUE;
}

static gboolean apply_card_blur(GtkWidget *window,cairo_t *cr G_GNUC_UNUSED,Music *m) {
    gboolean main=window==m->bar;
    if (main) {
        if (!m->sections_dirty) return FALSE;
        gboolean changed=FALSE;
        for (int i=0;i<3;i++) {
            if (!m->section[i]) continue;
            GtkAllocation a;
            gtk_widget_get_allocation(m->section[i],&a);
            if(i==2 && m->power.row) a.width-=power_inset(&m->power);
            changed |= !gdk_rectangle_equal(&a,&m->section_rect[i]);
            m->section_rect[i]=a;
        }
        if (!changed && m->sections_blur.last) {
            m->sections_dirty=FALSE;
            return FALSE;
        }
    }
    CardBlur *b=main ? &m->sections_blur : &m->blur;
    if (!b->capable) return FALSE;
    struct wl_surface *surface=gdk_wayland_window_get_wl_surface(gtk_widget_get_window(window));
    if (!surface) return FALSE;
    if (!b->effect) b->effect=ext_background_effect_manager_v1_get_background_effect(b->manager,surface);
    cairo_region_t *region=cairo_region_create();
    cairo_rectangle_int_t bounds={0,0,gtk_widget_get_allocated_width(window),gtk_widget_get_allocated_height(window)};
    if (main) {
        for (int i=0;i<3;i++)
            if (m->section[i]) add_card_region(region,m->section[i],window,&bounds,i==2 && m->power.row ? power_inset(&m->power):0);
        m->sections_dirty=FALSE;
    } else add_card_region(region,m->front.row,window,&bounds,0);
    cairo_rectangle_int_t drawer;
    if (!main && gtk_widget_translate_coordinates(m->drawer,window,0,0,&drawer.x,&drawer.y)) {
        drawer.width=gtk_widget_get_allocated_width(m->drawer);
        drawer.height=gtk_widget_get_allocated_height(m->drawer);
        GHashTableIter it;
        gpointer value;
        g_hash_table_iter_init(&it,m->cards);
        while (g_hash_table_iter_next(&it,NULL,&value))
            add_card_region(region,((Card *)value)->row,window,&drawer,0);
    }
    if (!b->last || !cairo_region_equal(b->last,region)) {
        if (main && !cairo_region_is_empty(region))
            gdk_window_input_shape_combine_region(gtk_widget_get_window(window),region,0,0);
        struct wl_region *mask=wl_compositor_create_region(b->compositor);
        for (int i=0;i<cairo_region_num_rectangles(region);i++) {
            cairo_rectangle_int_t r;
            cairo_region_get_rectangle(region,i,&r);
            wl_region_add(mask,r.x,r.y,r.width,r.height);
        }
        ext_background_effect_surface_v1_set_blur_region(b->effect,mask);
        wl_region_destroy(mask);
        g_clear_pointer(&b->last,cairo_region_destroy);
        b->last=cairo_region_reference(region);
    }
    cairo_region_destroy(region);
    return FALSE;
}

#include "tray-panel.h"
#include "compact.h"
#include "control-surface.h"
// Keep fractional input and use the same physical travel across row heights.
enum { LIST_PAN_US=115000, LIST_SCROLL_PX=44 };
static double list_pixels(const GdkEventScroll *e){
    switch(e->direction){
    case GDK_SCROLL_UP:return -LIST_SCROLL_PX;
    case GDK_SCROLL_DOWN:return LIST_SCROLL_PX;
    case GDK_SCROLL_SMOOTH:return e->delta_y*LIST_SCROLL_PX;
    default:return 0;
    }
}
static double list_pan(double from,double to,gint64 elapsed){
    double u=CLAMP((double)elapsed/LIST_PAN_US,0.,1.);
    return from+(to-from)*(1.-(1.-u)*(1.-u));
}
#include "search.h"
#include "bluez-panel.h"
#include "bluetooth-panel.h"
#include "lock-bridge.h"

static gboolean start(gpointer data) {
    Music *m=data;
    m->bar=gtk_widget_get_toplevel(m->root);
    if (!GTK_IS_WINDOW(m->bar) || !gtk_widget_get_mapped(m->bar) ||
        gtk_widget_get_allocated_height(m->bar)<8) return G_SOURCE_CONTINUE;
    m->idle=0;
    GtkWindow *bar=GTK_WINDOW(m->bar);
    gtk_widget_get_size_request(m->bar,&m->original_request,NULL);
    m->left=gtk_layer_get_anchor(bar,LEFT);
    m->right=gtk_layer_get_anchor(bar,RIGHT);
    m->left_margin=gtk_layer_get_margin(bar,LEFT);
    m->right_margin=gtk_layer_get_margin(bar,RIGHT);
    m->window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *window=GTK_WINDOW(m->window);
    gtk_widget_set_name(m->window,"waybar-music");
    gtk_layer_init_for_window(window);
    gtk_layer_set_namespace(window,"waybar-music");
    gtk_layer_set_monitor(window,gtk_layer_get_monitor(bar));
    gtk_layer_set_layer(window,gtk_layer_get_layer(bar));
    gtk_layer_set_anchor(window,BOTTOM,TRUE);
    gtk_layer_set_anchor(window,LEFT,TRUE);
    gtk_layer_set_margin(window,BOTTOM,gtk_layer_get_margin(bar,BOTTOM));
    gtk_layer_set_exclusive_zone(window,-1);
    gtk_window_set_resizable(window,FALSE);
    GtkWidget *column=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    m->reveal=column;
    gtk_container_add(GTK_CONTAINER(window),column);
    m->drawer=gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(m->drawer),GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
    gtk_revealer_set_transition_duration(GTK_REVEALER(m->drawer),160);
    gtk_box_pack_start(GTK_BOX(column),m->drawer,FALSE,FALSE,0);
    m->others=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);
    gtk_widget_set_margin_bottom(m->others,3);
    gtk_container_add(GTK_CONTAINER(m->drawer),m->others);
    m->lip=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,0);
    gtk_widget_set_name(m->lip,"stack-lip");
    gtk_widget_set_no_show_all(m->lip,TRUE);
    gtk_box_pack_start(GTK_BOX(column),m->lip,FALSE,FALSE,0);
    make_card(&m->front,m);
    gtk_box_pack_start(GTK_BOX(column),m->front.row,FALSE,FALSE,0);
    gtk_widget_add_events(m->window,GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(m->window,"enter-notify-event",G_CALLBACK(crossing),m);
    g_signal_connect(m->window,"leave-notify-event",G_CALLBACK(crossing),m);
    m->resize=g_signal_connect(m->bar,"size-allocate",G_CALLBACK(main_resized),m);
    init_blur(&m->blur,m->window);
    find_sections(m->bar,m);
    hand_tree(m->bar,NULL);
    month_attach(&m->calendar,m->bar,m->section);
    power_attach(&m->power,m->bar,m->section[2],&m->sections_dirty);
    place_clock(m);
    month_hole(&m->calendar);
    m->sections_dirty=TRUE;
    m->sections_blur.bind_gamma=TRUE;
    init_blur(&m->sections_blur,m->bar);
    m->menu_hook=watch_menus();
    m->popup_hook=g_signal_add_emission_hook(g_signal_lookup("map",GTK_TYPE_WIDGET),
        0,popup_map,&m->sections_blur,NULL);
    g_signal_connect(m->bar,"draw",G_CALLBACK(apply_card_blur),m);
    g_signal_connect(m->bar,"unmap",G_CALLBACK(unmap_sections),m);
    gtk_widget_queue_draw(m->bar);
    g_signal_connect(m->window,"draw",G_CALLBACK(apply_card_blur),m);
    g_signal_connect(m->window,"unmap",G_CALLBACK(unmap_music),m);
    gtk_widget_show_all(m->reveal);
    update_tones(m->bar,m);
    g_signal_connect(m->bar,"style-updated",G_CALLBACK(update_tones),m);
    start_tray(m);
    compact_start(m);
    find_attach(m);
    m->menu_css=gtk_css_provider_new();
    update_menu_tint(m);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),GTK_STYLE_PROVIDER(m->menu_css),801);
    m->bell_bus=g_bus_get_sync(G_BUS_TYPE_SESSION,NULL,NULL);
    if(m->bell_bus){
        m->palette_watch=g_dbus_connection_signal_subscribe(m->bell_bus,NULL,"org.waybar.Bell","Palette",
            "/org/waybar/Bell",NULL,G_DBUS_SIGNAL_FLAGS_NONE,menu_changed,m,NULL);
        m->locate=g_dbus_connection_signal_subscribe(m->bell_bus,NULL,"org.waybar.Bell","Locate",
            "/org/waybar/Bell",NULL,G_DBUS_SIGNAL_FLAGS_NONE,bell_locate,m,NULL);
        place_clock(m);
    }
    bt_attach(m);
    bridge_start(m);
    m->sections_blur.tray=m->tray_window;
    m->manager=playerctl_player_manager_new(NULL);
    if (m->manager) {
        g_signal_connect(m->manager,"name-appeared",G_CALLBACK(add_player),m);
        g_signal_connect(m->manager,"player-vanished",G_CALLBACK(vanished),m);
        GList *names=NULL;
        g_object_get(m->manager,"player-names",&names,NULL);
        for (GList *it=names;it;it=it->next) add_player(m->manager,it->data,m);
    }
    return G_SOURCE_REMOVE;
}

void *wbcffi_init(const InitInfo *info, const void *entries G_GNUC_UNUSED, size_t count G_GNUC_UNUSED) {
    /* Scope the icon theme to Waybar, before its app modules are created. */
    GtkSettings *settings=gtk_settings_get_default();
    if (g_strcmp0(g_object_get_data(G_OBJECT(settings),"waybar-icons"),"Tela-circle")) {
        char *dir=g_build_filename(g_get_user_config_dir(),"waybar","theme",NULL);
        gtk_icon_theme_prepend_search_path(gtk_icon_theme_get_default(),dir);
        g_free(dir);
        g_object_set(settings,"gtk-icon-theme-name","Tela-circle",NULL);
        g_object_set_data(G_OBJECT(settings),"waybar-icons","Tela-circle");
    }
    Music *m=g_new0(Music,1);
    m->cards=g_hash_table_new_full(g_direct_hash,g_direct_equal,NULL,free_card);
    m->root=GTK_WIDGET(info->root(info->obj));
    m->idle=g_timeout_add(50,start,m);
    return m;
}
void wbcffi_deinit(void *data) {
    if(((Music*)data)->bridge) bridge_stop(((Music*)data)->bridge);
    Music *m=data;
    if (m->menu_hook) g_signal_remove_emission_hook(g_signal_lookup("insert",GTK_TYPE_MENU_SHELL),m->menu_hook);
    bt_detach(m);
    if(m->menu_css){
        gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(),GTK_STYLE_PROVIDER(m->menu_css));
        g_clear_object(&m->menu_css);
    }
    if(m->palette_watch)g_dbus_connection_signal_unsubscribe(m->bell_bus,m->palette_watch);
    if(m->locate)g_dbus_connection_signal_unsubscribe(m->bell_bus,m->locate);
    g_clear_object(&m->bell_bus);
    find_clear(m);
    compact_clear(m);
    power_clear(&m->power);
    month_clear(&m->calendar);
    if (m->popup_hook) g_signal_remove_emission_hook(g_signal_lookup("map",GTK_TYPE_WIDGET),m->popup_hook);
    if (m->idle) g_source_remove(m->idle);
    if (m->pause_timer) g_source_remove(m->pause_timer);

    if (m->manager) {
        GList *players=NULL;
        g_object_get(m->manager,"players",&players,NULL);
        for (GList *it=players;it;it=it->next) {
            g_object_set_data(G_OBJECT(it->data),"waybar-browser-track",NULL);
            g_signal_handlers_disconnect_by_data(it->data,m);
        }
        g_signal_handlers_disconnect_by_data(m->manager,m);
    }
    g_clear_object(&m->selected);
    g_hash_table_unref(m->cards);
    if (m->front.row) clear_card(&m->front);
    g_clear_object(&m->manager);
    if (m->motion_tick) gtk_widget_remove_tick_callback(m->bar,m->motion_tick);
    if (m->resize) g_signal_handlers_disconnect_by_data(m->bar,m);
    release_effect(&m->sections_blur);
    if (m->sections_blur.gamma) zwlr_gamma_control_manager_v1_destroy(m->sections_blur.gamma);
    if (m->sections_blur.manager) ext_background_effect_manager_v1_destroy(m->sections_blur.manager);
    stop_tray(m);
    restore(m);
    if (m->window) gtk_widget_destroy(m->window);
    release_effect(&m->blur);
    if (m->blur.manager) ext_background_effect_manager_v1_destroy(m->blur.manager);
    g_free(m);
}
