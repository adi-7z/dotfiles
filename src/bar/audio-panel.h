/* One GLib audio client per open panel. PipeWire's Pulse server supplies
 * stable device names, default routes, mute and per-channel volumes. */
#include <pulse/pulseaudio.h>
#include <pulse/glib-mainloop.h>

enum { A_DEVICE=300,A_INPUT,A_MUTE,A_VOLUME,A_MIXER,A_APP_MUTE,A_APP_LEVEL,A_HEAD=64 };
typedef struct {
    char *name,*label;
    uint32_t index;
    pa_cvolume volume;
    gboolean muted;
} AudioDevice;
struct AudioPanel {
    BtPanel *p;
    pa_glib_mainloop *loop;
    pa_context *ctx;
    GPtrArray *devices[2];
    char *current[2];
    int input;
    gboolean mixer;
    GPtrArray *apps;
    char *drag_id;
    gboolean ready,failed,drag;
    const char *error;
    gboolean sampled[2];
    double level[2],from[2],goal[2];
    gint64 start[2];
    cairo_surface_t *symbols[4];
    double prior[3];
    gint64 tab_start;
};
static void audio_free_device(gpointer data){
    AudioDevice *d=data;
    g_free(d->name);g_free(d->label);g_free(d);
}
static AudioDevice *audio_find(AudioPanel *a,int input,const char *name){
    GPtrArray *list=a->devices[input];
    for(guint k=0;k<list->len;k++){
        AudioDevice *d=list->pdata[k];
        if(!g_strcmp0(d->name,name))return d;
    }
    return NULL;
}
static AudioDevice *audio_active(AudioPanel *a,int input){
    return audio_find(a,input,a->current[input]);
}
static double audio_value(AudioDevice *d){
    return d?(double)pa_cvolume_max(&d->volume)/PA_VOLUME_NORM:0.;
}
static void audio_layout(AudioPanel *a,gboolean layout){
    BtPanel *p=a->p;
    for(int i=0;i<2;i++){
        AudioDevice *d=audio_active(a,i);
        double goal=d&&!d->muted?MIN(1.,audio_value(d)):0;
        // Default names and device lists arrive independently. Missing data isn't mute.
        if(!a->sampled[i]){
            if(!d)continue;
            a->sampled[i]=TRUE;
            a->level[i]=a->from[i]=a->goal[i]=goal;
        }else if(goal!=a->goal[i]){
            a->goal[i]=goal;a->from[i]=a->level[i];
            a->start[i]=p->changed_at=g_get_monotonic_time();
        }
    }
    if(layout){
        p->candidates=a->mixer?a->apps->len:a->devices[a->input]->len;
        p->rows=CLAMP(p->candidates,1,MIN(7,(p->layer.bottom-170)/BT_ROW));
        panel_resize(p,A_HEAD+p->rows*BT_ROW+BT_FOOT,FALSE);
    }else bt_animate(p);
}
static void audio_remove(AudioPanel *a,int input,uint32_t index){
    GPtrArray *list=a->devices[input];
    for(guint k=0;k<list->len;k++){
        AudioDevice *d=list->pdata[k];
        if(d->index!=index)continue;
        g_ptr_array_remove_index(list,k);audio_layout(a,TRUE);break;
    }
}
static void audio_update(AudioPanel *a,int input,uint32_t index,const char *name,
    const char *description,const char *port,pa_port_available_t availability,
    const pa_cvolume *volume,int mute){
    if(!name || !pa_cvolume_valid(volume))return;
    if(availability==PA_PORT_AVAILABLE_NO && g_strcmp0(name,a->current[input])){
        audio_remove(a,input,index);return;
    }
    AudioDevice *d=audio_find(a,input,name);
    gboolean added=!d;
    if(added){
        d=g_new0(AudioDevice,1);d->name=g_strdup(name);
        g_ptr_array_add(a->devices[input],d);
    }
    const char *label=description&&*description?description:name;
    if(port && *port && g_str_has_prefix(name,"alsa_") && strlen(label)>38)label=port;
    gboolean changed=added || g_strcmp0(d->label,label);
    if(changed){g_free(d->label);d->label=g_strdup(label);}
    d->index=index;d->volume=*volume;d->muted=mute;
    audio_layout(a,changed);
}
static void audio_sink(pa_context *ctx,const pa_sink_info *i,int end,void *data){
    (void)ctx;
    if(end || !i)return;
    audio_update(data,0,i->index,i->name,i->description,i->active_port?i->active_port->description:NULL,
        i->active_port?i->active_port->available:PA_PORT_AVAILABLE_UNKNOWN,&i->volume,i->mute);
}
static void audio_source(pa_context *ctx,const pa_source_info *i,int end,void *data){
    (void)ctx;
    if(end || !i || i->monitor_of_sink!=PA_INVALID_INDEX)return;
    audio_update(data,1,i->index,i->name,i->description,i->active_port?i->active_port->description:NULL,
        i->active_port?i->active_port->available:PA_PORT_AVAILABLE_UNKNOWN,&i->volume,i->mute);
}
static void audio_server(pa_context *ctx,const pa_server_info *i,void *data){
    (void)ctx;
    if(!i)return;
    AudioPanel *a=data;
    const char *names[]={i->default_sink_name,i->default_source_name};
    gboolean changed=FALSE;
    for(int j=0;j<2;j++)if(g_strcmp0(names[j],a->current[j])){
        g_free(a->current[j]);a->current[j]=g_strdup(names[j]);
        if(j==a->input)a->drag=FALSE;
        changed=TRUE;
    }
    if(changed)audio_layout(a,TRUE);
}
static void audio_op(pa_operation *op){if(op)pa_operation_unref(op);}
static void audio_result(pa_context *,int,void *);
#include "audio-mixer.h"
static void audio_event(pa_context *ctx,pa_subscription_event_type_t type,uint32_t index,void *data){
    int facility=type&PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    if(facility==PA_SUBSCRIPTION_EVENT_SINK_INPUT){
        if((type&PA_SUBSCRIPTION_EVENT_TYPE_MASK)==PA_SUBSCRIPTION_EVENT_REMOVE)
            mix_lookup(data,index,NULL);
        else audio_op(pa_context_get_sink_input_info(ctx,index,mix_info,data));
        return;
    }
    if(facility==PA_SUBSCRIPTION_EVENT_SERVER)
        audio_op(pa_context_get_server_info(ctx,audio_server,data));
    else if((type&PA_SUBSCRIPTION_EVENT_TYPE_MASK)==PA_SUBSCRIPTION_EVENT_REMOVE)
        audio_remove(data,facility==PA_SUBSCRIPTION_EVENT_SOURCE,index);
    else if(facility==PA_SUBSCRIPTION_EVENT_SOURCE)
        audio_op(pa_context_get_source_info_by_index(ctx,index,audio_source,data));
    else if(facility==PA_SUBSCRIPTION_EVENT_SINK)
        audio_op(pa_context_get_sink_info_by_index(ctx,index,audio_sink,data));
}
static void audio_state(pa_context *ctx,void *data){
    AudioPanel *a=data;
    pa_context_state_t state=pa_context_get_state(ctx);
    if(state==PA_CONTEXT_READY){
        a->ready=TRUE;
        pa_context_set_subscribe_callback(ctx,audio_event,a);
        audio_op(pa_context_subscribe(ctx,PA_SUBSCRIPTION_MASK_SERVER|PA_SUBSCRIPTION_MASK_SINK|
            PA_SUBSCRIPTION_MASK_SOURCE|PA_SUBSCRIPTION_MASK_SINK_INPUT,NULL,NULL));
        audio_op(pa_context_get_server_info(ctx,audio_server,a));
        audio_op(pa_context_get_sink_input_info_list(ctx,mix_info,a));
        audio_op(pa_context_get_sink_info_list(ctx,audio_sink,a));
        audio_op(pa_context_get_source_info_list(ctx,audio_source,a));
        audio_layout(a,FALSE);
    }else if(!PA_CONTEXT_IS_GOOD(state)){
        a->failed=TRUE;a->ready=FALSE;
        a->error="Audio service unavailable";audio_layout(a,TRUE);
    }
}
static void audio_start(BtPanel *p){
    AudioPanel *a=p->audio=g_new0(AudioPanel,1);
    // Match the visible Waybar meter until the first Pulse snapshot arrives.
    GtkAdjustment *range=gtk_range_get_adjustment(GTK_RANGE(p->range));
    double initial=gtk_adjustment_get_value(range)/MAX(1.,gtk_adjustment_get_upper(range));
    if(gtk_style_context_has_class(gtk_widget_get_style_context(p->range),"muted"))initial=0;
    a->level[0]=a->from[0]=a->goal[0]=CLAMP(initial,0.,1.);
    a->p=p;a->apps=g_ptr_array_new_with_free_func(mix_free);
    for(int j=0;j<2;j++)a->devices[j]=g_ptr_array_new_with_free_func(audio_free_device);
    const char *icons[]={"volume-nerd-track.svg","speaker-muted-track.svg","mic-track-icon.svg","mic-muted-icon.svg"};
    for(int k=0;k<4;k++){
        g_autofree char *path=g_build_filename(g_get_user_config_dir(),"waybar",icons[k],NULL);
        int dim=k<2?32:k==3?34:30;
        g_autoptr(GdkPixbuf) pix=gdk_pixbuf_new_from_file_at_scale(path,k<2?40:dim,dim,FALSE,NULL);
        if(pix)a->symbols[k]=gdk_cairo_surface_create_from_pixbuf(pix,2,NULL);
    }
    a->loop=pa_glib_mainloop_new(NULL);
    a->ctx=pa_context_new(pa_glib_mainloop_get_api(a->loop),"Waybar audio controls");
    pa_context_set_state_callback(a->ctx,audio_state,a);
    if(pa_context_connect(a->ctx,NULL,PA_CONTEXT_NOAUTOSPAWN,NULL)<0)audio_state(a->ctx,a);
}
static void audio_end(BtPanel *p){
    AudioPanel *a=p->audio;
    pa_context_set_state_callback(a->ctx,NULL,NULL);
    pa_context_set_subscribe_callback(a->ctx,NULL,NULL);
    pa_context_disconnect(a->ctx);pa_context_unref(a->ctx);
    pa_glib_mainloop_free(a->loop);
    for(int i=0;i<2;i++){g_free(a->current[i]);g_ptr_array_unref(a->devices[i]);}
    for(int i=0;i<4;i++)g_clear_pointer(&a->symbols[i],cairo_surface_destroy);
    g_free(a->drag_id);g_ptr_array_unref(a->apps);
    g_free(a);p->audio=NULL;
}
static void audio_result(pa_context *ctx,int ok,void *data){
    (void)ctx;
    AudioPanel *a=data;
    a->error=ok?NULL:"Couldn’t update audio";
    audio_layout(a,FALSE);
}
static void audio_mute(AudioPanel *a,int input,gboolean muted){
    AudioDevice *d=audio_active(a,input);
    if(!d || !a->ready)return;
    audio_op(input?pa_context_set_source_mute_by_index(a->ctx,d->index,muted,audio_result,a):
        pa_context_set_sink_mute_by_index(a->ctx,d->index,muted,audio_result,a));
}
static void audio_set(AudioPanel *a,int input,double value){
    AudioDevice *d=audio_active(a,input);
    if(!d || !a->ready)return;
    value=CLAMP(value,0.,1.);
    pa_cvolume volume=d->volume;
    pa_cvolume_scale(&volume,lround(value*PA_VOLUME_NORM));
    audio_op(input?pa_context_set_source_volume_by_index(a->ctx,d->index,&volume,audio_result,a):
        pa_context_set_sink_volume_by_index(a->ctx,d->index,&volume,audio_result,a));
    if(d->muted && value>0)audio_mute(a,input,FALSE);
    d->volume=volume;
    audio_layout(a,FALSE);
}
static double audio_weight(AudioPanel *a,int tab){
    double t=row_ease((g_get_monotonic_time()-a->tab_start)/140000.);
    return a->prior[tab]*(1-t)+(tab==(a->mixer?2:a->input))*t;
}
static void audio_action(BtPanel *p,int action,const char *path){
    AudioPanel *a=p->audio;
    if(action==A_INPUT || action==B_CLOSE || action==A_MIXER){
        int input=action==A_INPUT;
        gboolean mixer=action==A_MIXER;
        if(input==a->input && mixer==a->mixer){bt_move(p,TRUE);return;}
        for(int j=0;j<3;j++)a->prior[j]=audio_weight(a,j);
        a->tab_start=p->changed_at=g_get_monotonic_time();
        g_clear_pointer(&a->drag_id,g_free);a->mixer=mixer;
        a->input=input;a->drag=FALSE;a->error=NULL;
        p->hover=p->was=-1;p->scroll=p->offset=p->scroll_from=0;
        audio_layout(a,TRUE);return;
    }
    if(!a->ready)return;
    if(action==A_APP_MUTE){mix_change(a,path,0,TRUE);return;}
    if(action==A_MUTE){
        AudioDevice *d=audio_active(a,a->input);
        if(d)audio_mute(a,a->input,!d->muted);
    }else if(action==A_DEVICE && audio_find(a,a->input,path)){
        audio_op(a->input?pa_context_set_default_source(a->ctx,path,audio_result,a):
            pa_context_set_default_sink(a->ctx,path,audio_result,a));
    }
}
static void audio_slider(BtPanel *p,double x){
    AudioPanel *a=p->audio;
    int left=p->layer.center-p->layer.width/2;
    if(a->drag_id){
        int start=p->layer.width/2-10;
        mix_change(a,a->drag_id,(x-left-start)/(p->layer.width-start-51.),FALSE);
        return;
    }
    audio_set(a,a->input,(x-left-38)/(p->layer.width-90.));
}
static void audio_body(BtPanel *p,cairo_t *cr,int h){
    AudioPanel *a=p->audio;
    int w=p->layer.width,input=a->input;
    gint64 now=g_get_monotonic_time();
    for(int i=0;i<2;i++)
        a->level[i]=a->from[i]+(a->goal[i]-a->from[i])*row_ease((now-a->start[i])/145000.);
    g_autoptr(PangoLayout) l=pango_cairo_create_layout(cr);
    AudioDevice *d=audio_active(a,input);
    unsigned accent=input?0x73cbbd:0xcf959f;
    const char *glyph=input?"":"";
    cairo_save(cr);cairo_rectangle(cr,0,0,w,MAX(0,h-BT_FOOT-1));cairo_clip(cr);
    bt_label(cr,l,BT_SMALL,a->error?a->error:a->mixer?"App Mixer  ·  Master Output":input?"Input":"Output",15,17,w-30,a->error?BT_PINK:BT_DIM,TRUE);
    gboolean silent=d?(d->muted || !audio_value(d)):!a->level[input];
    if(d)bt_hit_add(p,cr,A_MUTE,NULL,4,30,26,26);
    bt_label(cr,l,BT_ICON,silent?(input?"":"󰝟"):glyph,17,43,24,silent?BT_DIM:accent,FALSE);
    double bar=w-90,level=a->drag?a->goal[input]:a->level[input];
    if(d)bt_hit_add(p,cr,A_VOLUME,NULL,31,29,w-76,28);
    bt_box(cr,32,37,bar+12,12,6,0x45475a);
    bt_box(cr,32,37,12+bar*level,12,6,d?accent:0x585b70);
    bt_box(cr,34+bar*level,39,8,8,4,0x1e1e2e);
    char percent[16];
    g_snprintf(percent,sizeof percent,"%d%%",(int)round((d?audio_value(d):level)*100));
    bt_label(cr,l,BT_SMALL,!d?"—":d->muted?"Muted":percent,w-23,43,42,BT_WHITE,FALSE);
    int span=p->rows*BT_ROW;
    cairo_rectangle(cr,0,A_HEAD,w,span);cairo_clip(cr);
    if(!p->candidates)bt_label(cr,l,BT_TEXT,!a->ready&&!a->failed?"Loading…":a->mixer?"No apps playing audio":input?"No inputs":"No outputs",
        w/2,A_HEAD+BT_ROW/2,w-30,BT_DIM,FALSE);
    for(int i=(int)p->scroll;i<MIN(p->candidates,(int)p->scroll+p->rows+1);i++){
        int y=A_HEAD+BT_ROW/2+round((i-p->scroll)*BT_ROW);
        if(a->mixer){mix_draw(p,cr,l,a->apps->pdata[i],y);continue;}
        AudioDevice *row=a->devices[input]->pdata[i];
        int cx=BT_EDGE+BT_RADIUS;
        if(a->ready)bt_hit_add(p,cr,A_DEVICE,row->name,BT_EDGE,y-BT_ROW/2,w-2*BT_EDGE,BT_ROW);
        gboolean selected=row==d;
        bt_box(cr,cx-11,y-11,22,22,11,selected?accent:0x45475a);
        const char *icon=g_str_has_prefix(row->name,"bluez")?"":strstr(row->name,"hdmi")?"󰍹":glyph;
        bt_label(cr,l,BT_ICON,icon,cx,y,22,selected?0x1e1e2e:BT_WHITE,FALSE);
        bt_label(cr,l,selected?"SF Pro Text SemiBold 12px":BT_TEXT,row->label,39,y,w-80,
            selected?BT_WHITE:0xbac2de,TRUE);
        if(selected)bt_label(cr,l,BT_ICON,"",w-19,y,20,accent,FALSE);
    }
    if(p->candidates>p->rows){
        double scale=(double)span/p->candidates;
        bt_box(cr,w-BT_EDGE,A_HEAD+p->scroll*scale,1,p->rows*scale,.5,0x585b70);
    }
    cairo_restore(cr);
}
// Fixed-size meters and hit targets. Only the symbol shrinks on inactive tabs.
static void audio_tab_meter(AudioPanel *a,cairo_t *cr,int tab,double active){
    double fill=a->level[tab];
    int k=tab*2+(fill<=0);
    unsigned accent=tab?0x73cbbd:0xcf959f;
    cairo_save(cr);
    find_round(cr,-20,-11,40,22,11);cairo_clip(cr);
    card_ink(cr,0x313244);cairo_paint(cr);
    for(int pass=0;pass<2;pass++){
        if(pass){
            if(fill<=0)break;
            cairo_rectangle(cr,-20,-11,40*fill,22);cairo_clip(cr);
            card_ink(cr,power_mix(0x45475a,accent,active));cairo_paint(cr);
        }
        if(a->symbols[k]){
            double scale=.92+.08*active;
            cairo_save(cr);cairo_scale(cr,scale,scale);
            card_ink(cr,power_mix(0x9399b2,pass?0x1e1e2e:accent,active));
            cairo_mask_surface(cr,a->symbols[k],-cairo_image_surface_get_width(a->symbols[k])/4.,
                -cairo_image_surface_get_height(a->symbols[k])/4.);
            cairo_restore(cr);
        }
    }
    cairo_restore(cr);
}
static void audio_footer(BtPanel *p,cairo_t *cr,int h){
    AudioPanel *a=p->audio;
    int x=p->layer.width/2,y=h-BT_FOOT/2;
    bt_hit_add(p,cr,A_INPUT,NULL,x-66,y-14,44,28);
    bt_hit_add(p,cr,A_MIXER,NULL,x+22,y-14,44,28);
    cairo_save(cr);
    cairo_translate(cr,x-44+p->layer.meter_dx,y);
    audio_tab_meter(a,cr,1,audio_weight(a,1));
    cairo_translate(cr,88,0);
    bt_box(cr,-20,-11,40,22,11,0x313244);
    double active=audio_weight(a,2),scale=.92+.08*active;
    unsigned tint=power_mix(0x9399b2,MIX_ACCENT,active);
    cairo_scale(cr,scale,scale);
    for(int j=-1;j<=1;j++){
        int cx=j*5,cy=j==0?2:-2;
        bt_box(cr,cx-.7,-6,1.4,12,.7,tint);
        bt_box(cr,cx-2,cy-2,4,4,2,tint);
    }
    cairo_restore(cr);
}
