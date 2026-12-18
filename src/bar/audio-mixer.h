/* Track playback streams only. A row owns the channels of one application,
 * so dragging it never changes the default sink or microphone. */
#define MIX_ACCENT 0xcba6f7
typedef struct {
    uint32_t index;
    pa_cvolume volume;
    gboolean muted,writable;
} MixStream;
typedef struct {
    char *id,*title;
    GArray *streams;
    GdkPixbuf *icon;
    double from,target;
    gint64 start;
    gboolean muted,writable;
} MixApp;
static void mix_free(gpointer data){
    MixApp *app=data;
    g_free(app->id);g_free(app->title);g_array_unref(app->streams);
    g_clear_object(&app->icon);g_free(app);
}
static MixApp *mix_find(AudioPanel *a,const char *id){
    for(guint i=0;i<a->apps->len;i++){
        MixApp *app=a->apps->pdata[i];
        if(!g_strcmp0(app->id,id))return app;
    }
    return NULL;
}
static double mix_level(MixApp *app){
    return list_pan(app->from,app->target,g_get_monotonic_time()-app->start);
}
static void mix_refresh(AudioPanel *a,MixApp *app,gboolean layout){
    double value=0;
    app->muted=TRUE;app->writable=FALSE;
    for(guint i=0;i<app->streams->len;i++){
        MixStream *s=&g_array_index(app->streams,MixStream,i);
        app->muted&=s->muted;app->writable|=s->writable;
        value=MAX(value,(double)pa_cvolume_max(&s->volume)/PA_VOLUME_NORM);
    }
    if(value!=app->target){
        app->from=layout?value:mix_level(app);app->target=value;
        app->start=g_get_monotonic_time();
        if(a->mixer)a->p->changed_at=app->start;
    }
    if(a->mixer)audio_layout(a,layout);
}
static MixStream *mix_lookup(AudioPanel *a,uint32_t index,const char *keep){
    for(guint i=0;i<a->apps->len;i++){
        MixApp *app=a->apps->pdata[i];
        for(guint j=0;j<app->streams->len;j++){
            MixStream *s=&g_array_index(app->streams,MixStream,j);
            if(s->index!=index)continue;
            if(keep && !strcmp(keep,app->id))return s;
            g_array_remove_index_fast(app->streams,j);
            if(app->streams->len)mix_refresh(a,app,FALSE);
            else{
                if(!g_strcmp0(a->drag_id,app->id)){
                    g_clear_pointer(&a->drag_id,g_free);a->drag=FALSE;
                }
                g_ptr_array_remove_index(a->apps,i);
                if(a->mixer)audio_layout(a,TRUE);
            }
            return NULL;
        }
    }
    return NULL;
}
static void mix_info(pa_context *ctx,const pa_sink_input_info *i,int end,void *data){
    (void)ctx;
    if(end || !i)return;
    AudioPanel *a=data;
    const char *title=pa_proplist_gets(i->proplist,PA_PROP_APPLICATION_NAME);
    const char *binary=pa_proplist_gets(i->proplist,PA_PROP_APPLICATION_PROCESS_BINARY);
    const char *id=pa_proplist_gets(i->proplist,PA_PROP_APPLICATION_ID);
    const char *icon=pa_proplist_gets(i->proplist,PA_PROP_APPLICATION_ICON_NAME);
    if(!title || !*title)title=binary?binary:i->name;
    if(!title || !*title || !i->has_volume || !pa_cvolume_valid(&i->volume)){
        mix_lookup(a,i->index,NULL);return;
    }
    if(!id || !*id)id=title;
    MixStream *stream=mix_lookup(a,i->index,id);
    MixApp *app=mix_find(a,id);
    gboolean added=!app;
    if(added){
        app=g_new0(MixApp,1);
        app->id=g_strdup(id);app->title=g_strdup(title);
        app->streams=g_array_new(FALSE,FALSE,sizeof(MixStream));
        g_autofree char *lower=g_utf8_strdown(title,-1);
        const char *names[]={icon,id,binary,lower,"audio-x-generic"};
        for(guint j=0;j<G_N_ELEMENTS(names) && !app->icon;j++)
            if(names[j] && *names[j] && !strchr(names[j],'/'))
                app->icon=gtk_icon_theme_load_icon(gtk_icon_theme_get_default(),names[j],40,GTK_ICON_LOOKUP_FORCE_SIZE,NULL);
        g_ptr_array_add(a->apps,app);
    }
    MixStream next={i->index,i->volume,i->mute,i->volume_writable};
    if(stream)*stream=next;else g_array_append_val(app->streams,next);
    mix_refresh(a,app,added);
}
static void mix_change(AudioPanel *a,const char *id,double value,gboolean toggle){
    MixApp *app=mix_find(a,id);
    if(!app || !a->ready)return;
    value=CLAMP(value,0.,1.);
    for(guint k=0;k<app->streams->len;k++){
        MixStream *s=&g_array_index(app->streams,MixStream,k);
        if(!toggle && s->writable){
            pa_cvolume_scale(&s->volume,lround(value*PA_VOLUME_NORM));
            audio_op(pa_context_set_sink_input_volume(a->ctx,s->index,&s->volume,audio_result,a));
        }
        if(toggle || (app->muted && value>0 && s->writable)){
            s->muted=toggle?!app->muted:FALSE;
            audio_op(pa_context_set_sink_input_mute(a->ctx,s->index,s->muted,audio_result,a));
        }
    }
    mix_refresh(a,app,FALSE);
}
static void mix_draw(BtPanel *p,cairo_t *cr,PangoLayout *l,MixApp *app,int y){
    int w=p->layer.width;
    int x=w/2-10,travel=w-x-51;
    bt_hit_add(p,cr,A_APP_MUTE,app->id,5,y-13,26,26);
    if(app->writable)bt_hit_add(p,cr,A_APP_LEVEL,app->id,x-6,y-14,travel+12,28);
    if(app->icon && !app->muted){
        cairo_save(cr);cairo_translate(cr,8,y-10);
        cairo_scale(cr,20./gdk_pixbuf_get_width(app->icon),20./gdk_pixbuf_get_height(app->icon));
        gdk_cairo_set_source_pixbuf(cr,app->icon,0,0);cairo_paint(cr);cairo_restore(cr);
    }else bt_label(cr,l,BT_ICON,app->muted?"󰝟":"",18,y,20,BT_DIM,FALSE);
    bt_label(cr,l,BT_TEXT,app->title,36,y,x-50,app->muted?BT_DIM:BT_WHITE,TRUE);
    double value=!g_strcmp0(p->audio->drag_id,app->id)?app->target:mix_level(app);
    double pos=MIN(1.,value)*travel;
    bt_box(cr,x-5,y-5,travel+10,10,5,0x45475a);
    bt_box(cr,x-5,y-5,pos+10,10,5,app->muted||!app->writable?0x6c7086:MIX_ACCENT);
    bt_box(cr,x+pos-3,y-3,6,6,3,0x1e1e2e);
    char text[16];g_snprintf(text,sizeof text,"%d%%",(int)round(app->target*100));
    bt_label(cr,l,BT_SMALL,app->muted?"Muted":text,w-23,y,42,BT_DIM,FALSE);
}
