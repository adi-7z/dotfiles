/* Bluetooth is the first expandable right-hand control. Draw the trigger
 * itself in the bottom row so the live battery meter stays in place. */
enum { BT_FOOT=28, BT_INSET=13, BT_EDGE=3, BT_RADIUS=15,
       BT_ROW=2*(BT_RADIUS+BT_EDGE-1), BT_FIRST=30+BT_ROW/2 };
enum { BT_FADE_US=155000 };
enum { B_CLOSE=100,B_DETAILS,B_BACK,B_CONFIRM,B_REJECT,B_ACCEPT,B_MORE,B_WAIT };
typedef struct { int action,x,y,w,h; char *path; } BtHit;
typedef struct Wifi Wifi;
typedef struct AudioPanel AudioPanel;
typedef struct DisplayPanel DisplayPanel;
typedef struct BatteryStats BatteryStats;
struct BtPanel {
    gboolean battery;
    BatteryStats *stats;
    DisplayPanel *display;
    gboolean wireless,sound;
    AudioPanel *audio;
    GtkWidget *range;
    Wifi *wifi;
    PanelSurface layer;
    GtkWidget *trigger;
    BtSession *session;
    GdkCursor *hand;
    cairo_surface_t *meter;
    cairo_pattern_t *frame,*outgoing;
    gint64 fade_at;
    int view;
    gboolean refresh,switching;
    BtHit hits[32];
    int count,hover,hover_action,was,pressed,rows,candidates,saved;
    char *selected,*press_path;
    gboolean confirm,closing,painting;
    guint tick,close_guard;
    gint64 changed_at,start,resize,hover_at,level_at,scroll_at,content_at;
    double fraction,from,height,goal,initial,level,level_from,level_goal,scroll,scroll_from,offset;
};
static void bt_move(BtPanel *,gboolean);
static void bt_destroy(BtPanel *);
// Apply the same eased fade to every underlying control. The Bluetooth
// meter is redrawn separately on the foreground surface at full opacity.
static void bt_neighbors(BtPanel *p,double t){
    GtkWidget *row=p->layer.m->section[2];
    GList *kids=gtk_container_get_children(GTK_CONTAINER(row));
    for(GList *it=kids;it;it=it->next){
        GtkWidget *child=it->data;
        if(child==p->trigger || gtk_widget_is_ancestor(p->trigger,child))continue;
        gtk_widget_set_opacity(child,1.-.5*t);
    }
    g_list_free(kids);
}
static gboolean bt_tick(GtkWidget *w,GdkFrameClock *clock,gpointer data){
    BtPanel *p=data;
    gint64 now=gdk_frame_clock_get_frame_time(clock);
    double t=row_ease((now-p->start)/(p->closing?190000.:240000.));
    double old_fraction=p->fraction;
    p->fraction=p->from+((p->closing?0.:1.)-p->from)*t;
    if(old_fraction!=p->fraction)bt_neighbors(p,p->fraction);
    double old_height=p->height;
    p->height=p->initial+(p->goal-p->initial)*row_ease((now-p->resize)/175000.);
    p->level=p->level_from+(p->level_goal-p->level_from)*row_ease((now-p->level_at)/140000.);
    p->scroll=list_pan(p->scroll_from,p->offset,now-p->scroll_at);
    int damage=(int)ceil(MAX(old_height,p->height))+2;
    gtk_widget_queue_draw_area(w,p->layer.center-p->layer.width/2-2,p->layer.bottom-damage,
        p->layer.width+4,damage+1);
    if(t>=1 && p->closing){
        p->tick=0;bt_destroy(p);return G_SOURCE_REMOVE;
    }
    if(t<1 || p->refresh || p->outgoing || now-p->changed_at<155000 || now-p->resize<175000 || now-p->level_at<140000 || now-p->hover_at<100000 ||
       now-p->scroll_at<LIST_PAN_US || now-p->content_at<190000)return G_SOURCE_CONTINUE;
    p->tick=0;return G_SOURCE_REMOVE;
}
static void bt_animate(BtPanel *p){
    if(!p->tick)p->tick=gtk_widget_add_tick_callback(p->layer.win,bt_tick,p,NULL);
}
static gboolean bt_show_device(const BtDevice *d,const BtSession *b){
    return d->connected||d->paired||b->scanning;
}
static void panel_resize(BtPanel *p,double h,gboolean powered){
    int total=p->candidates;
    gint64 now=g_get_monotonic_time();
    if(h!=p->goal){
        p->initial=p->height;p->goal=h;p->resize=now;
    }
    double limit=MAX(0,total-p->rows);
    if(p->offset>limit || p->scroll>limit){
        p->offset=p->scroll_from=p->scroll=MIN(limit,p->offset);
    }
    if(p->frame && p->fraction>.9 && !p->closing)p->refresh=TRUE;
    double on=powered?1:0;
    if(on!=p->level_goal){
        p->level_from=p->level;p->level_goal=on;p->level_at=now;
    }
    bt_animate(p);
}
static void bt_changed(BtPanel *p){
    BtSession *b=p->session;
    if(!b || !p->layer.win)return;
    if(!b->powered || !bt_device(b,p->selected)){
        g_clear_pointer(&p->selected,g_free);p->confirm=FALSE;
    }
    int total=0;
    for(guint j=0;j<b->devices->len;j++)
        total+=bt_show_device(b->devices->pdata[j],b);
    p->saved=0;
    for(guint j=0;j<b->devices->len;j++){
        BtDevice *d=b->devices->pdata[j];
        p->saved+=d->paired||d->connected;
        p->changed_at=MAX(p->changed_at,MAX(d->change,d->charge_at));
    }
    if(b->scanning && p->saved)total+=1+(total==p->saved);
    p->candidates=total;
    p->rows=CLAMP(total,1,MIN(7,(p->layer.bottom-170)/BT_ROW));
    double h=b->prompt?146:p->selected?116:!b->ready?105:!b->adapter?75:
        !b->powered?75:30+BT_FOOT+p->rows*BT_ROW;
    panel_resize(p,h,b->powered);
}
static void bt_label(cairo_t *cr,PangoLayout *l,const char *font,const char *text,
        double x,double y,int width,unsigned color,gboolean left){
    card_font(l,font);
    pango_layout_set_width(l,width*PANGO_SCALE);
    pango_layout_set_ellipsize(l,PANGO_ELLIPSIZE_END);
    pango_layout_set_single_paragraph_mode(l,TRUE);
    card_text(cr,l,text,x,y,color,left);
}
#define BT_TITLE "SF Pro Display SemiBold 15px"
#define BT_TEXT "SF Pro Text Medium 12px"
#define BT_SMALL "SF Pro Text Medium 10.5px"
#define BT_ICON "JetBrainsMonoNL Nerd Font Propo 16px"
#define BT_ACTIVE 0x6495e8
#define BT_BLUE 0x89b4fa
#define BT_DIM 0xa6adc8
#define BT_WHITE 0xcdd6f4
#define BT_PINK 0xeba0ac
static void bt_box(cairo_t *cr,double x,double y,double w,double h,double r,unsigned color){
    find_round(cr,x,y,w,h,r);card_ink(cr,color);cairo_fill(cr);
}
static void bt_rule(cairo_t *cr,int width,int y){
    cairo_rectangle(cr,BT_INSET,y,width-2*BT_INSET,1);card_ink(cr,0x45475a);cairo_fill(cr);
}
static void bt_hit_add(BtPanel *p,cairo_t *cr,int action,const char *path,int x,int y,int w,int h){
    if(!action || p->count>=(int)G_N_ELEMENTS(p->hits))return;
    int i=p->count++;
    p->hits[i]=(BtHit){action,x,y,w,h,g_strdup(path)};
    double t=row_ease((g_get_monotonic_time()-p->hover_at)/100000.);
    double a=i==p->hover?t:i==p->was?1-t:0;
    if(a>0 && action!=B_CLOSE && action!=BT_POWER && !(p->sound && h==28)){
        // Separate the generous hit targets from the visible hover shapes.
        if(action==B_DETAILS || (h==26 && w<=28)){
            cairo_new_path(cr);
            cairo_arc(cr,x+w*.5,y+h*.5,11,0,2*G_PI);
        }else if(h==26){
            find_round(cr,x,y+2,w,22,11);
        }else{
            int radius=h==BT_ROW?BT_RADIUS:15;
            find_round(cr,x,y+h/2-radius,w,2*radius,radius);
        }
        cairo_set_source_rgba(cr,.72,.78,1,.10*a);cairo_fill(cr);
    }
}
static void bt_hits_clear(BtPanel *p){
    for(int i=0;i<p->count;i++)g_free(p->hits[i].path);
    p->count=0;
}
static void bt_action_row(BtPanel *p,cairo_t *cr,PangoLayout *l,int y,const char *title,
        unsigned color,int action,const char *path){
    int w=p->layer.width;
    bt_hit_add(p,cr,action,path,5,y-16,w-10,32);
    bt_label(cr,l,BT_TEXT,title,15,y,w-30,action?color:BT_DIM,TRUE);
}
static void bt_battery(cairo_t *cr,PangoLayout *l,BtDevice *d,int right,int y){
    if(d->battery<0||!d->connected)return;
    char value[8];g_snprintf(value,sizeof value,"%d%%",d->battery);
    bt_label(cr,l,BT_SMALL,value,right-49,y,43,BT_WHITE,FALSE);
    find_round(cr,right-25.5,y-5.5,22,11,3);card_ink(cr,BT_DIM);cairo_set_line_width(cr,1);cairo_stroke(cr);
    bt_box(cr,right-2,y-2,2,4,1,BT_DIM);
    double t=row_ease((g_get_monotonic_time()-d->charge_at)/150000.);
    double fill=18*(d->previous+(d->battery-d->previous)*t)/100.;
    if(fill>0)bt_box(cr,right-23.5,y-3.5,fill,7,MIN(fill/2,1.5),d->battery<15?BT_PINK:BT_BLUE);
}
static void panel_info(cairo_t *cr,int w,int y){
        // One origin for the ring, dot and stem, independent of font metrics.
        cairo_save(cr);cairo_translate(cr,w-20,y);
        cairo_new_path(cr);cairo_arc(cr,0,0,7,0,2*G_PI);
        card_ink(cr,BT_DIM);cairo_set_line_width(cr,1.2);cairo_stroke(cr);
        cairo_arc(cr,0,-3,1,0,2*G_PI);cairo_fill(cr);
        bt_box(cr,-.85,-.8,1.7,4.8,.85,BT_DIM);
        cairo_restore(cr);
}
static void bt_row(BtPanel *p,cairo_t *cr,PangoLayout *l,BtDevice *d,int y,gboolean details){
    int w=p->layer.width;
    BtSession *b=p->session;
    gboolean pending=b->job && !g_strcmp0(b->target,d->path);
    gboolean info=!details && (d->paired||d->connected);
    int right=w-(info?40:details?13:11);
    if(!details && !b->job){
        int action=d->connected?BT_DISCONNECT:d->paired?BT_CONNECT:BT_PAIR;
        bt_hit_add(p,cr,action,d->path,BT_EDGE,y-BT_ROW/2,info?w-36-BT_EDGE:w-2*BT_EDGE,BT_ROW);
        if(info)bt_hit_add(p,cr,B_DETAILS,d->path,w-35,y-16,30,32);
    }
    double phase=row_ease((g_get_monotonic_time()-d->change)/150000.);
    double on=d->connected?phase:1-phase;
    int cx=details?20:BT_EDGE+BT_RADIUS;
    int r=details?12:11;
    int text_x=details?44:cx+r+10;
    bt_box(cr,cx-r,y-r,2*r,2*r,r,power_mix(0x45475a,BT_ACTIVE,on));
    bt_label(cr,l,BT_ICON,d->glyph,cx,y,2*r,power_mix(BT_WHITE,0x1e1e2e,on),FALSE);
    int limit=right-text_x-7;
    if(pending){
        bt_label(cr,l,BT_TEXT,"…",right-12,y-2,22,BT_BLUE,FALSE);limit-=24;
    }else if(d->connected && d->battery>=0){bt_battery(cr,l,d,right,y);limit-=72;}
    else if(!info && !details){
        bt_label(cr,l,BT_SMALL,"Pair",right-12,y,34,BT_BLUE,FALSE);limit-=32;
    }
    bt_label(cr,l,d->connected?"SF Pro Text SemiBold 12px":BT_TEXT,d->name,text_x,y,MAX(limit,20),
        d->connected?BT_WHITE:0xbac2de,TRUE);
    if(info){
        panel_info(cr,w,y);
    }
}
// Footer button centers share the original trigger baseline. The four
// detail actions also fit at the panel's minimum width.
static void bt_tool(BtPanel *p,cairo_t *cr,PangoLayout *l,int h,int slot,int action,
        const char *path,const char *icon,unsigned tint){
    int step=MIN(26,(p->layer.width/2-27)/4) & ~1;
    int x=BT_EDGE+11-step/2+step*slot,y=h-BT_FOOT/2;
    if(action)bt_hit_add(p,cr,action,path,x,y-13,step,26);
    bt_label(cr,l,BT_ICON,icon,x+step/2.,y,step,action?tint:0x6c7086,FALSE);
}
static void bt_switch(BtPanel *p,cairo_t *cr,int h,gboolean available,gboolean busy){
    int w=p->layer.width,y=h-BT_FOOT/2;
    // The 1px divider and the 1px bottom stroke frame the same 26px interior.
    bt_rule(cr,w,h-BT_FOOT);
    if(available){
        // Keep the larger hit target, with equal clearance at the bottom and side.
        enum { sw=37, sh=18, thumb=13 };
        int x=w-(BT_FOOT-sh)/2-sw;
        if(!busy)bt_hit_add(p,cr,BT_POWER,NULL,x-4,y-13,sw+8,26);
        bt_box(cr,x,y-sh/2,sw,sh,sh*.5,power_mix(0x585b70,BT_ACTIVE,p->level));
        double center=x+sh*.5+(sw-sh)*p->level;
        bt_box(cr,center-thumb*.5,y-thumb*.5,thumb,thumb,thumb*.5,0x1e1e2e);
    }
}
static void bt_footer(BtPanel *p,cairo_t *cr,PangoLayout *l,int h,BtDevice *d){
    BtSession *b=p->session;
    int w=p->layer.width,y=h-BT_FOOT/2;
    if(b->prompt){
        bt_hit_add(p,cr,B_REJECT,NULL,BT_EDGE,y-13,66,26);
        bt_label(cr,l,BT_TEXT,"Deny",BT_EDGE+33,y,64,BT_PINK,FALSE);
        if(b->question){
            bt_hit_add(p,cr,B_ACCEPT,NULL,w-BT_EDGE-78,y-13,78,26);
            bt_label(cr,l,BT_TEXT,"Confirm",w-BT_EDGE-39,y,76,0xa6e3a1,FALSE);
        }
    }else if(d && p->confirm){
        bt_tool(p,cr,l,h,0,B_BACK,NULL,"",BT_DIM);
        bt_tool(p,cr,l,h,1,BT_FORGET,d->path,"",BT_PINK);
    }else if(d){
        bt_tool(p,cr,l,h,0,B_BACK,NULL,"",BT_WHITE);
        bt_tool(p,cr,l,h,1,b->job?0:d->connected?BT_DISCONNECT:BT_CONNECT,d->path,
            d->connected?"":"",BT_BLUE);
        bt_tool(p,cr,l,h,2,b->job?0:BT_TRUST,d->path,"",d->trusted?0xa6e3a1:BT_DIM);
        bt_tool(p,cr,l,h,3,b->job?0:B_CONFIRM,d->path,"",BT_PINK);
    }else if(!b->adapter && b->ready){
        bt_tool(p,cr,l,h,0,B_MORE,NULL,"",BT_BLUE);
    }else if(b->powered){
        if(b->job==BT_PAIR || b->job==BT_REGISTER)
            bt_tool(p,cr,l,h,0,BT_CANCEL,NULL,"",BT_PINK);
        else {
            int action=b->job?0:b->scanning?BT_STOP:BT_SCAN;
            const char *label=b->scanning?"Scanning":"Scan";
            card_font(l,BT_SMALL);
            pango_layout_set_width(l,-1);
            pango_layout_set_text(l,label,-1);
            int text_width;
            pango_layout_get_pixel_size(l,&text_width,NULL);
            int width=MIN(w/2-30,text_width+36);
            bt_hit_add(p,cr,action,NULL,BT_EDGE,y-13,width,26);
            bt_label(cr,l,BT_ICON,b->scanning?"":"",BT_EDGE+14,y,22,
                !action?BT_DIM:b->scanning?BT_PINK:BT_BLUE,FALSE);
            bt_label(cr,l,BT_SMALL,label,BT_EDGE+26,y,width-32,BT_DIM,TRUE);
        }
    }
}
static void bt_body(BtPanel *p,cairo_t *cr,int h){
    BtSession *b=p->session;
    int w=p->layer.width;
    g_autoptr(PangoLayout) l=pango_cairo_create_layout(cr);
    BtDevice *d=bt_device(b,p->selected);
    cairo_save(cr);
    cairo_rectangle(cr,0,0,w,MAX(0,h-BT_FOOT-1));cairo_clip(cr);
    if(b->prompt){
        BtDevice *target=bt_device(b,b->target);
        bt_label(cr,l,BT_TITLE,target?target->name:"Pair device",w/2,22,w-30,BT_WHITE,FALSE);
        bt_label(cr,l,BT_TEXT,b->prompt,w/2,51,w-20,BT_DIM,FALSE);
        bt_box(cr,27,69,w-54,33,11,0x313244);
        const char *value=b->code?b->code:*b->pin?b->pin:"│";
        if(!b->code && target && target->address && !g_str_has_prefix(b->prompt,"Enter "))
            value=target->address;
        bt_label(cr,l,"SF Pro Display SemiBold 16px",value,w/2,85,w-64,BT_BLUE,FALSE);
    }else if(d){
        bt_row(p,cr,l,d,23,TRUE);
        bt_label(cr,l,BT_SMALL,d->address?d->address:"",44,45,w-56,BT_DIM,TRUE);
        const char *hint=d->trusted?"Trusted":"Not trusted";
        if(p->hover_action==B_BACK)hint="Back";
        if(p->hover_action==BT_CONNECT || p->hover_action==BT_DISCONNECT)hint=d->connected?"Disconnect":"Connect";
        if(p->hover_action==BT_TRUST)hint=d->trusted?"Remove trust":"Trust device";
        if(p->hover_action==B_CONFIRM)hint="Forget device…";
        bt_label(cr,l,BT_SMALL,p->confirm?"Forget this device?":hint,15,68,w-30,
            p->confirm?BT_PINK:BT_DIM,TRUE);
    }else{
        if(!b->ready || !b->adapter || !b->powered){
            bt_label(cr,l,BT_TEXT,!b->ready?"Loading devices…":!b->adapter?"Bluetooth unavailable":
                b->job?"Turning on…":"Bluetooth is off",w/2,24,w-20,BT_DIM,FALSE);
        }else{
            bt_label(cr,l,BT_SMALL,b->scanning && (!p->saved || p->scroll>=p->saved+1)?"Nearby":"My Devices",15,17,w-28,BT_DIM,TRUE);
            int bottom=30+BT_ROW*p->rows;
            cairo_save(cr);cairo_rectangle(cr,0,30,w,BT_ROW*p->rows);cairo_clip(cr);
            if(!p->candidates)bt_label(cr,l,BT_TEXT,b->scanning?"Searching…":"No saved devices",
                w/2,BT_FIRST,w-30,BT_DIM,FALSE);
            gboolean divider=b->scanning && p->saved;
            if(divider){
                int line=BT_FIRST+round((p->saved-p->scroll)*BT_ROW);
                bt_rule(cr,w,line-13);
                bt_label(cr,l,BT_SMALL,"Nearby",15,line+3,w-28,BT_DIM,TRUE);
                if(p->saved==(int)b->devices->len)
                    bt_label(cr,l,BT_TEXT,"Searching…",w/2,line+BT_ROW,w-30,BT_DIM,FALSE);
            }
            int index=0;
            for(guint j=0;j<b->devices->len;j++){
                BtDevice *item=b->devices->pdata[j];
                if(!bt_show_device(item,b))continue;
                if(divider && index==p->saved)index++;
                int y=BT_FIRST+round((index++-p->scroll)*BT_ROW);
                if(y<30-BT_ROW/2||y>=bottom+BT_ROW/2)continue;
                double a=row_ease((g_get_monotonic_time()-p->content_at-MAX(0,y-BT_FIRST)*450)/85000.);
                if(a<1)cairo_push_group(cr);
                bt_row(p,cr,l,item,y,FALSE);
                if(a<1){cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,a);}
            }
            if(p->candidates>p->rows){
                double rh=(double)BT_ROW*p->rows*p->rows/p->candidates;
                bt_box(cr,w-BT_EDGE,30+p->scroll*BT_ROW*p->rows/p->candidates,1,rh,.5,0x585b70);
            }
            cairo_restore(cr);
        }
    }
    cairo_restore(cr);
    bt_footer(p,cr,l,h,d);
    if(b->error){
        bt_box(cr,6,h-BT_FOOT-35,w-12,32,10,0x313244);
        bt_action_row(p,cr,l,h-BT_FOOT-19,b->error,BT_PINK,B_WAIT,NULL);
    }
}
#include "wifi-panel.h"
#include "audio-panel.h"
#include "display-panel.h"
#include "battery-panel.h"
// Keep only the previous visible content, never the backdrop or live controls.
// Both groups share the bottom anchor, including when a resize is interrupted.
static void bt_content(BtPanel *p,cairo_t *cr,int h,double alpha){
    gint64 now=g_get_monotonic_time();
    BtSession *b=p->session;
    if(p->battery || p->display){
        cairo_save(cr);
        cairo_translate(cr,0,-h);
        if(alpha<1)cairo_push_group(cr);
        if(p->battery)battery_body(p,cr,h);
        else {
            bt_switch(p,cr,h,p->layer.m->sections_blur.gamma!=NULL,FALSE);
            display_body(p,cr,h);
        }
        if(alpha<1){cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,alpha);}
        cairo_restore(cr);
        return;
    }
    int view=p->sound?(p->audio->mixer?8:6+p->audio->input):p->wireless?wifi_view(p->wifi):b->prompt?1:p->selected?2:!b->ready?3:!b->powered?4:5;
    if(p->refresh){
        p->switching=view!=p->view;
        g_clear_pointer(&p->outgoing,cairo_pattern_destroy);
        p->outgoing=g_steal_pointer(&p->frame);
        p->fade_at=now;
        p->refresh=FALSE;
    }
    p->view=view;
    g_clear_pointer(&p->frame,cairo_pattern_destroy);
    cairo_save(cr);
    if(alpha<1)cairo_push_group(cr);
    cairo_translate(cr,0,-h);
    bt_switch(p,cr,h,!p->sound && (p->wireless?p->wifi->device!=NULL:(b->adapter && !b->prompt)),
        !p->sound && (p->wireless?p->wifi->busy!=0:b->job!=0));
    if(p->sound)audio_footer(p,cr,h);
    if(alpha<1){cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,alpha);}
    cairo_restore(cr);

    cairo_push_group(cr);
    cairo_translate(cr,0,-h);
    if(p->sound)audio_body(p,cr,h);else if(p->wireless)wifi_body(p,cr,h);else bt_body(p,cr,h);
    p->frame=cairo_pop_group(cr);
    if(p->outgoing){
        double t=(now-p->fade_at)/(double)BT_FADE_US;
        if(t<1){
            // Stagger page changes to avoid double lettering while resizing.
            // Within a page, complementary weights preserve stationary icons.
            double out=1-row_ease(p->switching?t/.65:t);
            double in=row_ease(p->switching?(t-.35)/.65:t);
            cairo_push_group(cr);
            cairo_set_source(cr,p->outgoing);
            cairo_paint_with_alpha(cr,out);
            cairo_set_operator(cr,CAIRO_OPERATOR_ADD);
            cairo_set_source(cr,p->frame);
            cairo_paint_with_alpha(cr,in);
            cairo_pattern_destroy(p->frame);
            p->frame=cairo_pop_group(cr);
        }else g_clear_pointer(&p->outgoing,cairo_pattern_destroy);
    }
    cairo_set_source(cr,p->frame);
    cairo_paint_with_alpha(cr,alpha);
}
static gboolean bt_draw(GtkWidget *w,cairo_t *cr,BtPanel *p){
    (void)w;
    PanelSurface *s=&p->layer;
    int h=round(p->height),left=s->center-s->width/2;
    double t=p->fraction;
    int width=2*lround((s->anchor_width+(s->width-s->anchor_width)*t)/2.);
    int center=s->center-lround(s->shift*(1.-t));
    int height=round(28+(h-28)*t),x=center-width/2,y=s->bottom-height;
    int hint=(p->hover>=0 && p->hover<p->count)?p->hits[p->hover].action:0;
    if(p->selected && hint!=p->hover_action && p->frame)p->refresh=TRUE;
    p->hover_action=hint;
    bt_hits_clear(p);
    cairo_save(cr);cairo_set_operator(cr,CAIRO_OPERATOR_CLEAR);cairo_paint(cr);
    cairo_set_operator(cr,CAIRO_OPERATOR_OVER);
    panel_glass(s,x,y,width,height);
    find_round(cr,x+.5,y+.5,width-1,height-1,13.5);
    panel_tint(cr,s->bottom,s->blur.effect!=NULL,1.);
    card_ink(cr,0x45475a);cairo_set_line_width(cr,1);cairo_stroke_preserve(cr);cairo_clip(cr);
    if(height>45){
        cairo_save(cr);cairo_rectangle(cr,x,y,width,height);cairo_clip(cr);
        cairo_translate(cr,left,s->bottom);
        bt_content(p,cr,h,row_ease((t-.16)/.74));
        cairo_restore(cr);
    }
    int tw=gtk_widget_get_allocated_width(p->trigger),th=gtk_widget_get_allocated_height(p->trigger);
    int offset=p->battery?CLAMP(-s->shift,tw/2+BT_EDGE-s->width/2,s->width/2-tw/2-BT_FOOT-BT_EDGE):0;
    bt_hit_add(p,cr,B_CLOSE,NULL,(s->width-tw)/2+offset,h-BT_FOOT,tw,BT_FOOT);
    cairo_save(cr);
    cairo_translate(cr,(p->battery?s->center-s->shift+lround((offset+s->shift)*t):center)+s->meter_dx-tw/2,s->bottom-BT_FOOT/2-th/2);
    double mix=p->sound?row_ease((t-.16)/.74):0;
    if(p->meter && mix<1){
        cairo_set_source_surface(cr,p->meter,0,0);cairo_paint(cr);
    }
    if(mix>0){
        cairo_translate(cr,tw/2,th/2);
        cairo_push_group(cr);
        audio_tab_meter(p->audio,cr,0,audio_weight(p->audio,0));
        cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,mix);
    }
    cairo_restore(cr);
    cairo_restore(cr);
    return TRUE;
}
static int bt_hit(BtPanel *p,double x,double y){
    x-=p->layer.center-p->layer.width/2;y-=p->layer.bottom-round(p->height);
    if(x<0||x>=p->layer.width||y<0||y>=round(p->height))return -2;
    for(int i=p->count-1;i>=0;i--){
        BtHit *h=p->hits+i;
        if(p->sound && (h->action==A_DEVICE || h->action==A_APP_MUTE || h->action==A_APP_LEVEL) && (y<A_HEAD || y>=A_HEAD+BT_ROW*p->rows))continue;
        if(!p->battery && !p->display && !p->sound && !p->selected && (p->wireless || !p->session->prompt) && (h->action==W_JOIN||h->action==B_DETAILS||
            h->action==BT_CONNECT||h->action==BT_DISCONNECT||h->action==BT_PAIR)
            && (y<30 || y>=30+BT_ROW*p->rows))continue;
        if(x>=h->x&&x<h->x+h->w&&y>=h->y&&y<h->y+h->h)return i;
    }
    return -1;
}
static gboolean bt_motion(GtkWidget *w,GdkEventMotion *e,BtPanel *p){
    if(p->display && p->display->drag){display_drag(p,e->x);return TRUE;}
    if(p->sound && p->audio->drag){audio_slider(p,e->x);return TRUE;}
    int i=bt_hit(p,e->x,e->y);
    if(i!=p->hover){
        p->was=p->hover;p->hover=i;p->hover_at=g_get_monotonic_time();
        gdk_window_set_cursor(gtk_widget_get_window(w),i>=0?p->hand:NULL);bt_animate(p);
    }
    return TRUE;
}
static void bt_sidebar(void){
    g_autofree char *path=g_build_filename(g_get_home_dir(),".local/libexec/polished-sidebars/bm-sidebar",NULL);
    char *args[]={g_file_test(path,G_FILE_TEST_IS_EXECUTABLE)?path:"bm-sidebar","--toggle",NULL};
    g_spawn_async(NULL,args,NULL,G_SPAWN_SEARCH_PATH,NULL,NULL,NULL,NULL);
}
static void bt_activate(BtPanel *p,int action,const char *path){
    if(p->battery){if(action==BAT_MODE)battery_cycle(p->stats);return;}
    if(p->display){if(action==BT_POWER)night_toggle(p);return;}
    if(p->sound){audio_action(p,action,path);return;}
    if(p->wireless){wifi_action(p,action,path);return;}
    BtSession *b=p->session;
    bt_error(b,NULL);
    switch(action){
    case B_MORE:bt_move(p,TRUE);bt_sidebar();return;
    case B_CLOSE:bt_move(p,TRUE);return;
    case B_DETAILS:g_free(p->selected);p->selected=g_strdup(path);break;
    case B_BACK:
        if(p->confirm)p->confirm=FALSE;
        else g_clear_pointer(&p->selected,g_free);
        break;
    case B_CONFIRM:p->confirm=TRUE;break;
    case B_REJECT:bt_reject(b);break;
    case B_ACCEPT:bt_answer(b);break;
    case B_WAIT:break;
    default:
        if(action==BT_FORGET)p->confirm=FALSE;
        bt_call(b,action,path);
    }
    p->hover=p->was=-1;
    bt_changed(p);
}
static gboolean bt_mouse(GtkWidget *w,GdkEventButton *e,BtPanel *p){
    (void)w;
    int i=bt_hit(p,e->x,e->y);
    int action=i>=0?p->hits[i].action:i;
    if(p->display && e->button==1){
        if(e->type==GDK_BUTTON_PRESS && (action==D_LIGHT || action==D_WARM)){
            p->pressed=-1;p->display->drag=action;display_drag(p,e->x);return TRUE;
        }
        if(e->type==GDK_BUTTON_RELEASE && p->display->drag){
            p->display->drag=0;return TRUE;
        }
    }
    if(p->sound){
        if(e->type==GDK_BUTTON_PRESS && e->button==3 && (action==A_INPUT || action==B_CLOSE)){
            int input=action==A_INPUT;
            AudioDevice *d=audio_active(p->audio,input);
            if(d)audio_mute(p->audio,input,!d->muted);
            return TRUE;
        }
        if(e->button==1 && e->type==GDK_BUTTON_PRESS && (action==A_VOLUME || action==A_APP_LEVEL)){
            g_free(p->audio->drag_id);
            p->audio->drag_id=g_strdup(p->hits[i].path);
            p->pressed=-1;p->audio->drag=TRUE;audio_slider(p,e->x);return TRUE;
        }
        if(e->type==GDK_BUTTON_RELEASE && p->audio->drag){
            g_clear_pointer(&p->audio->drag_id,g_free);
            p->audio->drag=FALSE;bt_animate(p);return TRUE;
        }
    }
    if(e->type==GDK_BUTTON_PRESS){
        p->pressed=action;g_free(p->press_path);
        p->press_path=i>=0?g_strdup(p->hits[i].path):NULL;
    }else if(e->type==GDK_BUTTON_RELEASE){
        int pressed=p->pressed;p->pressed=-1;
        if(pressed==-2)bt_move(p,TRUE);
        else if(action==B_CLOSE && pressed==action && e->button==1){
            if(p->sound && (p->audio->input || p->audio->mixer))audio_action(p,action,NULL);
            else bt_move(p,!p->closing);
        }
        else if(!p->closing && p->fraction>.90 && i>=0 && e->button==1 &&
                action==pressed && !g_strcmp0(p->hits[i].path,p->press_path))
            bt_activate(p,action,p->press_path);
    }
    return TRUE;
}
static gboolean bt_key(GtkWidget *w,GdkEventKey *e,BtPanel *p){
    (void)w;
    BtSession *b=p->session;
    if(p->battery || p->display || p->sound){
        if(e->keyval==GDK_KEY_Escape)bt_move(p,TRUE);
        return TRUE;
    }
    if(p->wireless)return wifi_key(p,e);
    if(e->keyval==GDK_KEY_Escape){
        if(b->prompt)bt_activate(p,B_REJECT,NULL);
        else if(p->selected)bt_activate(p,B_BACK,NULL);
        else bt_move(p,TRUE);
    }else if(b->question){
        if(e->keyval==GDK_KEY_Return||e->keyval==GDK_KEY_KP_Enter){
            const char *method=g_dbus_method_invocation_get_method_name(b->question);
            if(!strcmp(method,"RequestPinCode")||!strcmp(method,"RequestPasskey"))bt_answer(b);
        }
        else if(!b->code){
            int n=strlen(b->pin);guint ch=gdk_keyval_to_unicode(e->keyval);
            gboolean numeric=!strcmp(g_dbus_method_invocation_get_method_name(b->question),"RequestPasskey");
            if(e->keyval==GDK_KEY_BackSpace && n)b->pin[n-1]=0;
            else if(n<(numeric?6:16) && ch>=32 && ch<=126 && (!numeric||g_ascii_isdigit(ch))){
                b->pin[n]=ch;b->pin[n+1]=0;
            }
            bt_animate(p);
        }
    }
    return TRUE;
}
static gboolean bt_scroll(GtkWidget *w,GdkEventScroll *e,BtPanel *p){
    (void)w;
    if(p->battery)return TRUE;
    if(p->display){
        if(p->closing)return TRUE;
        int hit=bt_hit(p,e->x,e->y);
        int action=hit>=0?p->hits[hit].action:0;
        double delta=-list_pixels(e)/LIST_SCROLL_PX;
        if(delta && action==D_WARM)display_set(p,action,p->display->warmth+.025*delta);
        if(delta && (action==D_LIGHT || action==B_CLOSE))request_light(.08*delta,TRUE);
        return TRUE;
    }
    if(p->sound && !p->closing){
        int hit=bt_hit(p,e->x,e->y);
        int action=hit>=0?p->hits[hit].action:0;
        if(action==A_APP_LEVEL){
            MixApp *app=mix_find(p->audio,p->hits[hit].path);
            double delta=list_pixels(e)/LIST_SCROLL_PX;
            if(app && delta)mix_change(p->audio,app->id,app->target-.03*delta,FALSE);
            return TRUE;
        }
        if(action==A_VOLUME || action==A_MUTE || action==B_CLOSE || action==A_INPUT){
            int input=action==A_INPUT?1:action==B_CLOSE?0:p->audio->input;
            double delta=list_pixels(e)/LIST_SCROLL_PX;
            if(delta)audio_set(p->audio,input,audio_value(audio_active(p->audio,input))-.03*delta);
            return TRUE;
        }
    }
    if(p->closing || p->selected || (!p->sound && !p->wireless && p->session->prompt) || p->candidates<=p->rows)return TRUE;
    double next=CLAMP(p->offset+list_pixels(e)/BT_ROW,0.,p->candidates-p->rows);
    if(next==p->offset)return TRUE;
    p->scroll_from=p->scroll;
    p->offset=next;
    p->scroll_at=g_get_monotonic_time();p->hover=p->was=-1;bt_animate(p);return TRUE;
}
static void bt_destroy(BtPanel *p){
    if(!p->layer.win)return;
    if(p->close_guard){g_source_remove(p->close_guard);p->close_guard=0;}
    if(p->tick)gtk_widget_remove_tick_callback(p->layer.win,p->tick);
    p->tick=0;
    bt_neighbors(p,0);
    g_clear_pointer(&p->frame,cairo_pattern_destroy);
    g_clear_pointer(&p->outgoing,cairo_pattern_destroy);
    p->refresh=FALSE;
    g_clear_pointer(&p->meter,cairo_surface_destroy);
    release_effect(&p->layer.blur);
    if(p->battery)battery_end(p);else if(p->display)p->display->drag=0;else if(p->sound)audio_end(p);else if(p->wireless)wifi_end(p);else {bt_end(p->session);p->session=NULL;}
    gtk_widget_destroy(p->layer.win);p->layer.win=NULL;
    bt_hits_clear(p);
    g_clear_pointer(&p->selected,g_free);g_clear_pointer(&p->press_path,g_free);
}
// A hidden output can stop delivering frame callbacks mid-dismissal.
static gboolean panel_finish_close(gpointer data){
    BtPanel *p=data;
    p->close_guard=0;
    if(p->closing)bt_destroy(p);
    return G_SOURCE_REMOVE;
}
static void bt_move(BtPanel *p,gboolean close){
    if(p->closing==close && p->tick)return;
    if(p->close_guard){g_source_remove(p->close_guard);p->close_guard=0;}
    if(close)p->close_guard=g_timeout_add(320,panel_finish_close,p);
    if(close && p->session)bt_reject(p->session);
    p->from=p->fraction;p->closing=close;p->start=g_get_monotonic_time();
    gtk_layer_set_keyboard_mode(GTK_WINDOW(p->layer.win),close?
        GTK_LAYER_SHELL_KEYBOARD_MODE_NONE:GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    bt_animate(p);
}
static void controls_dismiss(Music *m){
    BtPanel *p=m->bluetooth;
    if(p&&p->layer.win)bt_move(p,TRUE);
    p=m->battery;
    if(p&&p->layer.win)bt_move(p,TRUE);
    p=m->display;
    if(p&&p->layer.win)bt_move(p,TRUE);
    p=m->audio;
    if(p&&p->layer.win)bt_move(p,TRUE);
    p=m->wifi;
    if(p&&p->layer.win)bt_move(p,TRUE);
}
static void bt_open(BtPanel *p){
    Music *m=p->layer.m;
    if(p->layer.win){bt_move(p,!p->closing);return;}
    BtPanel *others[]={m->bluetooth,m->wifi,m->audio,m->display,m->battery};
    for(guint i=0;i<G_N_ELEMENTS(others);i++)if(others[i] && others[i]!=p && others[i]->layer.win)bt_destroy(others[i]);
    if(m->calendar.outside)month_close(&m->calendar);
    power_close(&m->power);
    int width=p->battery?204:p->display?220:p->wireless?314:282;
    if(!panel_create(&p->layer,m,p->trigger,width)){if(p->wireless)wifi_settings();else if(!p->sound && !p->display && !p->battery)bt_sidebar();return;}
    p->fraction=p->from=p->level=p->level_goal=p->level_from=0;
    p->offset=p->scroll_from=p->scroll=0;
    p->closing=p->confirm=FALSE;
    p->pressed=p->hover=p->was=-1;
    p->rows=1;p->candidates=0;p->initial=p->height=p->goal=105;
    p->content_at=g_get_monotonic_time()+65000;
    if(p->battery){
        p->initial=p->height=p->goal=BAT_HEIGHT;
        battery_start(p);
    }else if(p->display){
        p->initial=p->height=p->goal=D_HEIGHT;
        p->level=p->level_goal=p->level_from=p->display->on;
    }else if(p->sound)audio_start(p);else if(p->wireless)wifi_start(p);else p->session=bt_session(p);
    GtkWidget *w=p->layer.win;
    g_signal_connect(w,"draw",G_CALLBACK(bt_draw),p);
    g_signal_connect(w,"motion-notify-event",G_CALLBACK(bt_motion),p);
    g_signal_connect(w,"button-press-event",G_CALLBACK(bt_mouse),p);
    g_signal_connect(w,"button-release-event",G_CALLBACK(bt_mouse),p);
    g_signal_connect(w,"key-press-event",G_CALLBACK(bt_key),p);
    g_signal_connect(w,"scroll-event",G_CALLBACK(bt_scroll),p);
    gtk_widget_queue_draw(p->trigger);
    gtk_widget_show(w);bt_move(p,FALSE);if(p->sound)audio_layout(p->audio,TRUE);else if(p->wireless)wifi_layout(p->wifi);else bt_changed(p);
}
// The custom module refreshes asynchronously, after the initial BlueZ event.
static gboolean bt_meter_changed(GtkWidget *w,cairo_t *cr,BtPanel *p){
    (void)w;(void)cr;
    if(!p->layer.win || p->painting)return FALSE;
    int scale=gtk_widget_get_scale_factor(w);
    int width=gtk_widget_get_allocated_width(w),height=gtk_widget_get_allocated_height(w);
    if(width<1||height<1)return FALSE;
    if(!p->meter || cairo_image_surface_get_width(p->meter)!=width*scale ||
            cairo_image_surface_get_height(p->meter)!=height*scale){
        g_clear_pointer(&p->meter,cairo_surface_destroy);
        p->meter=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,width*scale,height*scale);
        cairo_surface_set_device_scale(p->meter,scale,scale);
    }
    cairo_t *copy=cairo_create(p->meter);
    cairo_set_operator(copy,CAIRO_OPERATOR_CLEAR);cairo_paint(copy);
    cairo_set_operator(copy,CAIRO_OPERATOR_OVER);
    p->painting=TRUE;gtk_widget_draw(w,copy);p->painting=FALSE;
    cairo_destroy(copy);
    // The next crossfade must have a complete source, even after a meter update.
    int h=(int)ceil(p->height);
    gtk_widget_queue_draw_area(p->layer.win,p->layer.center-p->layer.width/2,
        p->layer.bottom-h,p->layer.width,h);
    return FALSE;
}
static gboolean bt_trigger(GtkWidget *w,GdkEvent *e,BtPanel *p){
    (void)w;
    if(e->type!=GDK_BUTTON_PRESS || e->button.button!=1)return FALSE;
    bt_open(p);return TRUE;
}
static void bt_find(GtkWidget *w,gpointer data){
    BtPanel *p=data;
    if((p->sound || p->display) && GTK_IS_RANGE(w) &&
       !strcmp(gtk_widget_get_name(w),p->display?"backlight-slider":"pulseaudio-slider") &&
       !gtk_style_context_has_class(gtk_widget_get_style_context(w),"mic")){
        p->range=w;
        p->trigger=gtk_widget_get_ancestor(w,GTK_TYPE_EVENT_BOX);
        if(!p->trigger)p->trigger=w;
    }else if(!p->display && !p->sound && !strcmp(gtk_widget_get_name(w),p->battery?"battery":p->wireless?"network":"custom-bluetooth"))
        p->trigger=gtk_widget_get_ancestor(w,GTK_TYPE_EVENT_BOX);
    else if(GTK_IS_CONTAINER(w))gtk_container_foreach(GTK_CONTAINER(w),bt_find,p);
}
typedef enum { PANEL_BLUETOOTH,PANEL_WIFI,PANEL_AUDIO,PANEL_DISPLAY,PANEL_BATTERY } PanelKind;
static void panel_attach(Music *m,PanelKind kind){
    if(!m->section[2])return;
    BtPanel *p=g_new0(BtPanel,1);
    p->battery=kind==PANEL_BATTERY;
    p->wireless=kind==PANEL_WIFI;p->sound=kind==PANEL_AUDIO;
    if(kind==PANEL_DISPLAY){p->display=g_new0(DisplayPanel,1);p->display->warmth=.55;}
    bt_find(m->section[2],p);
    if(!p->trigger){g_free(p->display);g_free(p);return;}
    switch(kind){
    case PANEL_BATTERY:m->battery=p;break;
    case PANEL_DISPLAY:m->display=p;break;
    case PANEL_AUDIO:m->audio=p;break;
    case PANEL_WIFI:m->wifi=p;break;
    case PANEL_BLUETOOTH:m->bluetooth=p;break;
    }
    p->layer.m=m;
    g_object_ref(p->trigger);
    p->hand=gdk_cursor_new_from_name(gtk_widget_get_display(m->bar),"pointer");
    gtk_widget_add_events(p->trigger,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK);
    g_signal_connect_after(p->trigger,"draw",G_CALLBACK(bt_meter_changed),p);
    g_signal_connect(p->trigger,"event",G_CALLBACK(bt_trigger),p);
    if(p->range && p->range!=p->trigger)g_signal_connect(p->range,"event",G_CALLBACK(bt_trigger),p);
    g_signal_connect_swapped(m->bar,"unmap",G_CALLBACK(bt_destroy),p);
}
static void bt_attach(Music *m){
    panel_attach(m,PANEL_BLUETOOTH);
    panel_attach(m,PANEL_WIFI);
    panel_attach(m,PANEL_AUDIO);
    panel_attach(m,PANEL_DISPLAY);
    panel_attach(m,PANEL_BATTERY);
}
static void panel_detach(Music *m,BtPanel *p){
    if(!p)return;
    bt_destroy(p);
    g_signal_handlers_disconnect_by_data(m->bar,p);
    if(p->range)g_signal_handlers_disconnect_by_data(p->range,p);
    g_signal_handlers_disconnect_by_data(p->trigger,p);
    if(p->display){night_release(p->display);g_free(p->display);}
    g_object_unref(p->trigger);g_clear_object(&p->hand);g_free(p);
}
static void bt_detach(Music *m){
    panel_detach(m,m->battery);panel_detach(m,m->display);panel_detach(m,m->audio);panel_detach(m,m->wifi);panel_detach(m,m->bluetooth);
    m->battery=m->display=m->audio=m->wifi=m->bluetooth=NULL;
}
