/* Morph the left section into a keyboard-driven card. The overlay keeps
 * Waybar's exclusive zone and the taskbar's width budget unchanged. */
enum { FIND_ROWS=6, FIND_STEP=34, FIND_TOP=2, FIND_RADIUS=14, FIND_INSET=3,
       FIND_INNER=FIND_RADIUS-FIND_INSET, FIND_WIDTH=204, FIND_SIZE=236,
       FIND_FIELD=FIND_SIZE-14, FIND_LENS=14 };
typedef struct {
    GAppInfo *app;
    GdkPixbuf *icon;
    char *name,*key,*id;
    int rank,score,top,slots;
    double aspect,emphasis,initial,preview_w,preview_h;
    gboolean image,requested;
    GdkPixbuf *preview;
} FindItem;
typedef struct {
    Music *m;
    GtkWidget *win,*fixed,*entry;
    GDBusConnection *bus;
    guint signal,tick;
    GPtrArray *items,*hits;
    CardBlur blur;
    gboolean clips,closing,loading,pointer;
    GdkRectangle last_mask;
    cairo_surface_t *strip;
    int x,y,width,anchor,panel,selected,pressed;
    double fraction,from,offset;
    gint64 start;
    GCancellable *cancel;
    GtkIconTheme *theme;
    guint motion;
    int pending,total;
    double clip_alpha,clip_from;
    gint64 icon_start;
    double target,blend,fade_us;
    gint64 fade_start,pan_start;
    double view,pan_from,pan_to;
    cairo_surface_t *previous;
    gboolean switching,resetting,confirm;
    int bottom,limit,rows,menu,menu_y,hover,action_down;
    double height,old_height,goal;
    gint64 size_start,selection_start;
    double menu_alpha,menu_origin,tint[2],tint_from[2];
    gint64 menu_start,tint_start;
    gboolean menu_closing;
} Finder;
static int find_rows(Finder *f){return f->clips?f->rows:FIND_ROWS;}
static int find_step(Finder *f){return f->clips?2:FIND_STEP;}
// All navigation, painting and hit testing use the same row coordinates.
// Two-pixel clipboard units keep centers integral without rounding photos to text rows.
static int find_index(Finder *f,double pos){
    int lo=0,hi=f->hits->len;
    while(lo<hi){
        int mid=lo+(hi-lo)/2;
        FindItem *i=f->hits->pdata[mid];
        if(i->top+i->slots<=pos)lo=mid+1;else hi=mid;
    }
    return lo;
}
static void find_capture(Finder *f);
static void find_free(gpointer p){
    FindItem *i=p;
    g_clear_object(&i->preview);
    g_clear_object(&i->app); g_clear_object(&i->icon);
    g_free(i->name);g_free(i->key);g_free(i->id);g_free(i);
}
static int find_cmp(gconstpointer a,gconstpointer b){
    const FindItem *i=*(FindItem*const*)a,*j=*(FindItem*const*)b;
    if(i->score!=j->score)return j->score-i->score;
    if(i->rank!=j->rank)return j->rank-i->rank;
    return g_utf8_collate(i->name,j->name);
}
static void find_redraw(Finder *f){
    int left=MIN(f->anchor,f->x), right=MAX(f->anchor+f->width,f->x+f->panel);
    int height=MAX(f->limit,FIND_SIZE);
    gtk_widget_queue_draw_area(f->win,left,f->bottom-height,right-left,height);
}
static gboolean find_motion(GtkWidget *widget,GdkFrameClock *clock,gpointer data){
    Finder *f=data;
    gint64 now=gdk_frame_clock_get_frame_time(clock);
    if(f->menu_start){
        double t=row_ease((now-f->menu_start)/(f->menu_closing?105000.:135000.));
        f->menu_alpha=f->menu_origin+((f->menu_closing?0.:1.)-f->menu_origin)*t;
        if(t>=1){
            f->menu_start=0;
            if(f->menu_closing)f->menu=-1;
        }
    }
    if(f->tint_start){
        double t=row_ease((now-f->tint_start)/100000.);
        for(int k=0;k<2;k++)f->tint[k]=f->tint_from[k]+((f->hover==k)-f->tint_from[k])*t;
        if(t>=1)f->tint_start=0;
    }
    if(f->selection_start){
        double t=row_ease((now-f->selection_start)/100000.);
        for(guint k=0;k<f->hits->len;k++){
            FindItem *i=f->hits->pdata[k];
            i->emphasis=i->initial+(((int)k==f->selected)-i->initial)*t;
        }
        if(t>=1)f->selection_start=0;
    }
    if(f->size_start){
        double t=row_ease((now-f->size_start)/190000.);
        f->height=f->old_height+(f->goal-f->old_height)*t;
        if(t>=1)f->size_start=0;
    }
    if(f->icon_start){
        double t=row_ease((now-f->icon_start)/165000.);
        f->clip_alpha=f->clip_from+(f->clips-f->clip_from)*t;
        if(t>=1)f->icon_start=0;
    }
    if(f->pan_start){
        f->view=list_pan(f->pan_from,f->pan_to,now-f->pan_start);
        if(now-f->pan_start>=LIST_PAN_US){f->view=f->pan_to;f->pan_start=0;}
    }
    if(f->fade_start){
        f->blend=row_ease((now-f->fade_start)/f->fade_us);
        if(f->blend>=1){
            f->fade_start=0;
            g_clear_pointer(&f->previous,cairo_surface_destroy);
        }
    }
    find_redraw(f);
    if(f->menu_start||f->tint_start||f->selection_start||f->size_start||f->pan_start||f->fade_start||f->icon_start)return G_SOURCE_CONTINUE;
    f->motion=0;return G_SOURCE_REMOVE;
}
static void find_animate(Finder *f){
    if(!f->motion)f->motion=gtk_widget_add_tick_callback(f->win,find_motion,f,NULL);
}
typedef struct {Finder *f;FindItem *item;GCancellable *token;} FindPreview;
static void find_previews(Finder *f);
static void find_preview_done(GObject *source,GAsyncResult *result,gpointer data){
    FindPreview *job=data;
    GdkPixbuf *pix=gdk_pixbuf_new_from_stream_finish(result,NULL);
    if(!g_cancellable_is_cancelled(job->token)){
        Finder *f=job->f;
        job->item->preview=pix;
        f->pending--;
        find_redraw(f);
        find_previews(f);
    }else g_clear_object(&pix);
    g_object_unref(job->token);g_free(job);
}
static void find_previews(Finder *f){
    if(!f->clips || !f->cancel || f->closing)return;
    for(int k=find_index(f,f->offset);k<(int)f->hits->len&&f->pending<2;k++){
        FindItem *i=f->hits->pdata[k];
        if(i->top>=f->offset+find_rows(f))break;
        if(!i->image||i->requested)continue;
        i->requested=TRUE;
        GSubprocess *proc=g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_SILENCE,
            NULL,"sh","-c","printf %s \"$1\" | cliphist decode","clip-preview",i->id,NULL);
        if(!proc)continue;
        FindPreview *job=g_new0(FindPreview,1);
        job->f=f;job->item=i;job->token=g_object_ref(f->cancel);f->pending++;
        int scale=gtk_widget_get_scale_factor(f->win);
        gdk_pixbuf_new_from_stream_at_scale_async(g_subprocess_get_stdout_pipe(proc),
            (int)ceil(i->preview_w*scale),(int)ceil(i->preview_h*scale),TRUE,f->cancel,find_preview_done,job);
        g_object_unref(proc);
    }
}
static void find_entry_opacity(Finder *f){
    // Keep the empty input focused without flashing its native caret on map.
    double alpha=gtk_entry_get_text_length(GTK_ENTRY(f->entry))?row_ease((f->fraction-.55)/.4):0.;
    gtk_widget_set_opacity(f->entry,alpha);
}
static void find_filter(Finder *f){
    if(!f->win)return;
    find_entry_opacity(f);
    if(f->resetting||f->loading)return;
    if(!f->switching && f->fraction>.5)find_capture(f);
    f->selection_start=0;f->menu=-1;f->target=0;
    f->view=f->pan_from=f->pan_to=0;f->pan_start=0;
    f->selected=f->offset=0;f->pressed=-5;
    g_ptr_array_set_size(f->hits,0);
    char *query=g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(f->entry)),-1);
    char **terms=g_strsplit_set(query," \t",-1);
    for(guint k=0;k<f->items->len;k++){
        FindItem *i=f->items->pdata[k];
        i->score=0;
        gboolean match=TRUE;
        for(int t=0;terms[t];t++){
            if(!*terms[t])continue;
            char *at=strstr(i->key,terms[t]);
            if(at) i->score+=at==i->key?100:(at[-1]==' '?60:30);
            else if(!f->clips){
                const char *p=i->key;
                for(char *q=terms[t];*q;q=g_utf8_next_char(q)){
                    p=g_utf8_strchr(p,-1,g_utf8_get_char(q));
                    if(!p){match=FALSE;break;}
                    p=g_utf8_next_char(p);
                }
            }else match=FALSE;
            if(!match)break;
        }
        if(match)g_ptr_array_add(f->hits,i);
    }
    if(!f->clips)g_ptr_array_sort(f->hits,find_cmp);
    f->total=0;
    int capacity=MAX(20,(f->limit-36)/2);
    int edge=f->m->section[1]?gtk_widget_get_allocated_width(f->m->section[1]):0;
    if(edge<=1)edge=FIND_WIDTH;
    int max_w=MIN(edge,f->panel-12),max_h=MIN(edge,capacity*2-8);
    for(guint j=0;j<f->hits->len;j++){
        FindItem *item=f->hits->pdata[j];
        item->top=f->total;item->emphasis=j==0;
        if(item->image){
            // One aspect-preserving box for layout, decoding and drawing.
            item->preview_w=MIN(max_w,max_h*item->aspect);
            item->preview_h=item->preview_w/item->aspect;
            item->slots=CLAMP((int)ceil((item->preview_h+8)/2),20,capacity);
        }else item->slots=f->clips?20:1;
        f->total+=item->slots;
    }
    f->rows=CLAMP(f->total,20,capacity);
    int goal=f->clips?36+2*f->rows:FIND_SIZE;
    if(goal!=f->goal){
        f->goal=goal;f->y=f->bottom-goal;
        if(f->fraction<.04){f->height=goal;f->size_start=0;}
        else{
            f->old_height=f->height;f->size_start=g_get_monotonic_time();
            find_animate(f);
        }
    }
    g_strfreev(terms);g_free(query);
    find_previews(f);
    if(f->previous){
        f->fade_us=f->switching?165000.:105000.;
        f->fade_start=g_get_monotonic_time();f->blend=0;
        find_animate(f);
    }else {f->blend=1.;}
    f->switching=FALSE;
    find_redraw(f);
}
static void find_apps(Finder *f){
    GHashTable *ranks=g_hash_table_new(g_str_hash,g_str_equal);
    char *path=g_build_filename(g_get_user_cache_dir(),"fuzzel",NULL),*cache=NULL;
    g_file_get_contents(path,&cache,NULL,NULL);g_free(path);
    char **lines=g_strsplit(cache?cache:"","\n",-1);
    for(int j=0;lines[j];j++){
        char *sep=strrchr(lines[j],'|');
        if(sep){*sep=0;g_hash_table_insert(ranks,lines[j],GINT_TO_POINTER(MIN(g_ascii_strtoull(sep+1,NULL,10),1000000)));}
    }
    GList *apps=g_app_info_get_all();
    for(GList *l=apps;l;l=l->next){
        GAppInfo *a=l->data;
        const char *id=g_app_info_get_id(a);
        if(!id||!g_app_info_should_show(a))continue;
        FindItem *i=g_new0(FindItem,1);
        i->app=g_object_ref(a);
        i->name=g_strdup(g_app_info_get_display_name(a));
        char *s=g_strjoin(" ",i->name,id,g_app_info_get_executable(a),NULL);
        i->key=g_utf8_casefold(s,-1);g_free(s);
        i->rank=GPOINTER_TO_INT(g_hash_table_lookup(ranks,id));
        g_ptr_array_add(f->items,i);
    }
    g_list_free_full(apps,g_object_unref);
    g_hash_table_unref(ranks);g_strfreev(lines);g_free(cache);
}
typedef struct {Finder *f;GCancellable *token;} FindRead;
static void find_loaded(GObject *obj,GAsyncResult *res,gpointer data){
    FindRead *r=data;
    char *out=NULL;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(obj),res,&out,NULL,NULL);
    if(!g_cancellable_is_cancelled(r->token)){
        Finder *f=r->f;f->loading=FALSE;
        char **lines=g_strsplit(out?out:"","\n",-1);
        for(int k=0;lines[k];k++){
            char *tab=strchr(lines[k],'\t');
            if(!tab||tab==lines[k])continue;
            *tab=0;
            const char *id=lines[k];
            if(strspn(id,"0123456789")!=strlen(id))continue;
            FindItem *i=g_new0(FindItem,1);
            i->id=g_strdup(lines[k]);i->name=g_strdup(tab+1);
            if(g_str_has_prefix(i->name,"[[ binary data ")){
                char fmt[12]={0};unsigned w,h;
                if(sscanf(i->name,"[[ binary data %*s %*s %11[a-zA-Z0-9] %ux%u",fmt,&w,&h)==3 && w && h){
                    i->aspect=CLAMP((double)w/h,.001,1000.);
                    char *type=g_ascii_strup(fmt,-1);
                    i->image=TRUE;g_free(i->name);
                    i->name=g_strdup_printf("%s image   %u × %u",type,w,h);
                    g_free(type);
                }
            }
            i->key=g_utf8_casefold(i->name,-1);
            g_ptr_array_add(f->items,i);
        }
        g_strfreev(lines);find_filter(f);
    }
    g_free(out);g_object_unref(r->token);g_free(r);
}
static void find_reset(Finder *f){
    if(f->cancel)g_cancellable_cancel(f->cancel);
    g_clear_object(&f->cancel);
    g_ptr_array_set_size(f->hits,0);g_ptr_array_set_size(f->items,0);
    f->menu=-1;f->selection_start=0;f->loading=FALSE;f->pending=0;f->total=0;
}
static void find_read(Finder *f,const char *action,const char *key){
    GSubprocessFlags flags=G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_SILENCE;
    GSubprocess *p;
    if(!action)p=g_subprocess_new(flags,NULL,"cliphist","list",NULL);
    else if(!strcmp(action,"delete"))
        p=g_subprocess_new(flags,NULL,"sh","-c","printf %s \"$1\" | cliphist delete; exec cliphist list","clip-delete",key,NULL);
    else p=g_subprocess_new(flags,NULL,"sh","-c","cliphist wipe; exec cliphist list",NULL);
    if(!p)return;
    f->loading=TRUE;
    f->cancel=g_cancellable_new();
    FindRead *r=g_new0(FindRead,1);r->f=f;r->token=g_object_ref(f->cancel);
    g_subprocess_communicate_utf8_async(p,NULL,f->cancel,find_loaded,r);
    g_object_unref(p);
}
static void find_tab(Finder *f,gboolean clips){
    if(f->fraction>.12 && !f->loading)find_capture(f);
    f->switching=TRUE;f->resetting=TRUE;
    f->fade_start=0;
    find_reset(f);f->clips=clips;
    if(f->fraction>.12 && f->clip_alpha!=clips){
        f->clip_from=f->clip_alpha;
        f->icon_start=g_get_monotonic_time();find_animate(f);
    }else {f->clip_alpha=clips;f->icon_start=0;}
    f->view=f->pan_from=f->pan_to=0;f->pan_start=0;
    f->selected=f->offset=0;f->pressed=-5;
    gtk_entry_set_text(GTK_ENTRY(f->entry),"");
    f->resetting=FALSE;
    gtk_widget_grab_focus(f->entry);
    if(!clips)find_apps(f);
    else find_read(f,NULL,NULL);
    find_filter(f);
}
static void find_round(cairo_t *cr,double x,double y,double w,double h,double r){
    cairo_new_sub_path(cr);
    cairo_arc(cr,x+w-r,y+r,r,-M_PI_2,0);
    cairo_arc(cr,x+w-r,y+h-r,r,0,M_PI_2);
    cairo_arc(cr,x+r,y+h-r,r,M_PI_2,M_PI);
    cairo_arc(cr,x+r,y+r,r,M_PI,3*M_PI_2);
    cairo_close_path(cr);
}
static void find_glass(Finder *f,int x,int y,int w,int h){
    PanelSurface layer={.m=f->m,.win=f->win,.blur=f->blur,.last_mask=f->last_mask};
    panel_glass(&layer,x,y,w,h);
    f->blur=layer.blur;f->last_mask=layer.last_mask;
}
static void find_lens(cairo_t *cr,double x,double y){
    cairo_new_path(cr);cairo_set_line_width(cr,1.65);cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);
    cairo_arc(cr,x-1,y-1,4.55,0,2*M_PI);cairo_stroke(cr);
    cairo_move_to(cr,x+2.3,y+2.3);cairo_line_to(cr,x+5.8,y+5.8);cairo_stroke(cr);
}
enum { MENU_W=53, MENU_H=28, MENU_GAP=8, MENU_PITCH=25 };
static int action_x(Finder *f){return f->panel-MENU_GAP-MENU_W;}
static void menu_transition(Finder *f,gboolean close){
    f->menu_closing=close;f->menu_origin=f->menu_alpha;
    f->menu_start=g_get_monotonic_time();find_animate(f);
}
static void find_results(Finder *f,cairo_t *cr,int width);
// The list and buttons share a Wayland surface. Blur only the pixels under
// the controls, then let the existing compositor blur show through the tint.
static void find_frost(Finder *f,cairo_t *cr){
    cairo_surface_t *tile=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,15,9);
    cairo_t *small=cairo_create(tile);
    cairo_scale(small,.2,.2);
    cairo_translate(small,11-action_x(f),8-f->menu_y);
    find_results(f,small,f->panel);
    cairo_destroy(small);
    cairo_save(cr);
    find_round(cr,0,0,MENU_W,MENU_H,FIND_RADIUS);cairo_clip(cr);
    cairo_set_operator(cr,CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr,24./255,24./255,37./255,.93);cairo_paint(cr);
    cairo_set_operator(cr,CAIRO_OPERATOR_OVER);
    cairo_translate(cr,-11,-8);cairo_scale(cr,5,5);
    cairo_set_source_surface(cr,tile,0,0);
    cairo_pattern_set_filter(cairo_get_source(cr),CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(cr,.32);
    cairo_restore(cr);cairo_surface_destroy(tile);
}
static void find_actions(Finder *f,cairo_t *cr){
    if(f->menu<0 || f->menu>=(int)f->hits->len || f->menu_alpha<=0)return;
    cairo_save(cr);cairo_translate(cr,action_x(f),f->menu_y);
    cairo_translate(cr,MENU_W*.5,MENU_H*.5);
    double scale=.94+.06*f->menu_alpha;
    cairo_scale(cr,scale,scale);cairo_translate(cr,-MENU_W*.5,-MENU_H*.5);
    cairo_rectangle(cr,-1,-1,MENU_W+2,MENU_H+2);cairo_clip(cr);cairo_push_group(cr);
    find_frost(f,cr);
    find_round(cr,.5,.5,MENU_W-1,MENU_H-1,FIND_RADIUS-.5);
    cairo_set_line_width(cr,1);card_ink(cr,0x585b70);cairo_stroke(cr);
    cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);cairo_set_line_join(cr,CAIRO_LINE_JOIN_ROUND);
    for(int k=0;k<2;k++){
        cairo_save(cr);cairo_translate(cr,FIND_RADIUS+MENU_PITCH*k,MENU_H*.5);
        if(k==1 && f->confirm)card_ink(cr,0xf38ba8);
        else cairo_set_source_rgba(cr,.31,.32,.42,f->tint[k]);
        cairo_arc(cr,0,0,11,0,2*M_PI);cairo_fill(cr);
        cairo_set_line_width(cr,1.45);
        if(k==0){
            card_ink(cr,0xfab387);
            find_round(cr,-3.75,-3,7.5,8.5,1.5);
            cairo_move_to(cr,-5,-3);cairo_line_to(cr,5,-3);
            cairo_move_to(cr,-1.5,-5.5);cairo_line_to(cr,1.5,-5.5);
            for(int j=-1;j<=1;j+=2){cairo_move_to(cr,j*1.25,-.5);cairo_line_to(cr,j*1.25,3);}
        }else if(f->confirm){
            card_ink(cr,0x181825);cairo_move_to(cr,-5,0);cairo_line_to(cr,-1,4);cairo_line_to(cr,5,-4);
        }else{
            card_ink(cr,0xf38ba8);
            for(int j=-1;j<=1;j++){cairo_move_to(cr,-6,j*4-.5);cairo_line_to(cr,j<0?6:-1,j*4-.5);}
            cairo_move_to(cr,1.5,0);cairo_line_to(cr,6,4.5);
            cairo_move_to(cr,6,0);cairo_line_to(cr,1.5,4.5);
        }
        cairo_stroke(cr);cairo_restore(cr);
    }
    cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,f->menu_alpha);
    cairo_restore(cr);
}
static void find_image(cairo_t *cr,FindItem *i,int width,int y,int height){
    double w=i->preview_w,h=i->preview_h;
    double left=(width-w)/2,top=y-height/2.+4;
    // Inset the preview curve by the same 6 px as its edges.
    double radius=MIN(FIND_RADIUS-6,MIN(w,h)/2);
    cairo_save(cr);
    cairo_translate(cr,left,top);
    find_round(cr,0,0,w,h,radius);cairo_clip(cr);
    card_ink(cr,0x313244);cairo_paint(cr);
    if(i->preview){
        cairo_scale(cr,w/gdk_pixbuf_get_width(i->preview),h/gdk_pixbuf_get_height(i->preview));
        gdk_cairo_set_source_pixbuf(cr,i->preview,0,0);
        cairo_pattern_set_extend(cairo_get_source(cr),CAIRO_EXTEND_PAD);
        cairo_paint(cr);
    }
    cairo_restore(cr);
    if(i->emphasis>0){
        find_round(cr,left-1,top-1,w+2,h+2,radius+1);
        cairo_set_source_rgba(cr,147./255,153./255,178./255,i->emphasis);
        cairo_set_line_width(cr,2);cairo_stroke(cr);
    }
}
static void find_icon(Finder *f,cairo_t *cr,FindItem *i,int y){
    int scale=gtk_widget_get_scale_factor(f->win);
    if(!i->icon){
        GIcon *icon=i->app?g_app_info_get_icon(i->app):NULL;
        GtkIconTheme *theme=f->theme;
        GtkIconInfo *info=NULL;
        // The browser advertises its own web-app icon instead of the theme ID.
        if(i->app && (!g_ascii_strcasecmp(i->name,"YT Music")||!g_ascii_strcasecmp(i->name,"YouTube Music")))
            info=gtk_icon_theme_lookup_icon_for_scale(theme,"youtube-music-desktop-app",22,scale,GTK_ICON_LOOKUP_FORCE_SIZE);
        if(!info&&icon)info=gtk_icon_theme_lookup_by_gicon_for_scale(theme,icon,22,scale,GTK_ICON_LOOKUP_FORCE_SIZE);
        if(info){i->icon=gtk_icon_info_load_icon(info,NULL);g_object_unref(info);}
        if(!i->icon)i->icon=gtk_icon_theme_load_icon_for_scale(theme,
            "application-x-executable",22,scale,GTK_ICON_LOOKUP_FORCE_SIZE,NULL);
    }
    if(!i->icon)return;
    cairo_save(cr);cairo_translate(cr,FIND_INSET+(find_step(f)-24)/2,y-11);
    cairo_scale(cr,22./gdk_pixbuf_get_width(i->icon),22./gdk_pixbuf_get_height(i->icon));
    gdk_cairo_set_source_pixbuf(cr,i->icon,0,0);cairo_paint(cr);cairo_restore(cr);
}
static void find_results(Finder *f,cairo_t *cr,int width){
    PangoLayout *l=gtk_widget_create_pango_layout(f->win,NULL);
    card_font(l,"SF Pro Display Regular 15px");
    int rows=find_rows(f),step=find_step(f),span=rows*step;
    if(!f->hits->len)card_text(cr,l,f->loading?"Loading…":(f->items->len?"No results":(f->clips?"Clipboard is empty":"No apps found")),
        width/2,FIND_TOP+span/2,0xa6adc8,FALSE);
    if(f->total>rows && f->fraction>.95){
        double track=span-16, height=MAX(10.,track*rows/f->total);
        card_ink(cr,0x585b70);
        find_round(cr,width-2.5,FIND_TOP+8+(track-height)*f->view/(f->total-rows),1.25,height,.625);
        cairo_fill(cr);
    }
    pango_layout_set_single_paragraph_mode(l,TRUE);
    pango_layout_set_ellipsize(l,PANGO_ELLIPSIZE_END);
    pango_layout_set_width(l,(width-55)*PANGO_SCALE);
    // Include both partial edge rows during smooth scrolling.
    cairo_save(cr);
    find_round(cr,FIND_INSET,FIND_TOP+1,width-2*FIND_INSET,span-2,FIND_INNER);cairo_clip(cr);
    int pixels=lround(f->view*step);
    for(int k=find_index(f,(double)pixels/step);k<(int)f->hits->len;k++){
        FindItem *i=f->hits->pdata[k];
        if(i->top*step>=pixels+span)break;
        int height=i->slots*step,y=FIND_TOP+i->top*step-pixels+height/2;
        double a=i->emphasis;
        if(i->image||i->app){
            if(a<1){
                cairo_save(cr);cairo_rectangle(cr,0,y-height/2,width,height);cairo_clip(cr);
                cairo_push_group(cr);
            }
            if(i->image)find_image(cr,i,width,y,height);
            else find_icon(f,cr,i,y);
            if(a<1){
                cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,1.-(1.-a)*(i->image?.38:.22));
                cairo_restore(cr);
            }
        }
        if(i->image)continue;
        int left=f->clips?14:38;
        int reserve=k==f->menu?MENU_W+MENU_GAP+6:14;
        pango_layout_set_width(l,MAX(1,width-left-reserve)*PANGO_SCALE);
        for(int bold=0;bold<=1;bold++){
            double alpha=bold?a:1-a;
            if(alpha<=0)continue;
            card_font(l,bold?"SF Pro Display SemiBold 15px":"SF Pro Display Regular 15px");
            if(alpha<1)cairo_push_group(cr);
            card_text(cr,l,i->name,left,y,bold?0xf5f5ff:0xa6adc8,TRUE);
            if(alpha<1){cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,alpha);}
        }
    }
    cairo_restore(cr);
    g_object_unref(l);
}
// Snapshot the current blend, including an interrupted transition. A new
// keystroke can then continue from exactly the pixels already on screen.
static void find_blend(Finder *f,cairo_t *cr,int width){
    if(!f->previous){find_results(f,cr,width);return;}
    cairo_set_source_surface(cr,f->previous,0,0);
    cairo_paint_with_alpha(cr,f->loading?1.:1.-f->blend);
    if(f->loading)return;
    cairo_push_group(cr);
    find_results(f,cr,width);
    cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,f->blend);
}
static void find_capture(Finder *f){
    int scale=gtk_widget_get_scale_factor(f->win);
    cairo_surface_t *im=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,f->panel*scale,(int)ceil(f->height)*scale);
    cairo_surface_set_device_scale(im,scale,scale);
    cairo_t *ctx=cairo_create(im);
    find_blend(f,ctx,f->panel);cairo_destroy(ctx);
    g_clear_pointer(&f->previous,cairo_surface_destroy);f->previous=im;
}
static void find_field(Finder *f,cairo_t *cr,int width,double t){
    double a=row_ease((t-.08)/.65);
    if(a>0){
        cairo_set_source_rgba(cr,49./255,50./255,68./255,a);
        find_round(cr,3,FIND_FIELD-11,width-6,22,11);
        cairo_fill(cr);
    }
    double opacity=row_ease((t-.34)/.48);
    if(f->clip_alpha<1){
        cairo_set_source_rgba(cr,205./255,214./255,244./255,opacity*(1-f->clip_alpha));
        find_lens(cr,FIND_LENS,FIND_FIELD);
    }
    if(f->clip_alpha>0){
        cairo_save(cr);cairo_translate(cr,FIND_LENS,FIND_FIELD);
        cairo_set_source_rgba(cr,205./255,214./255,244./255,opacity*f->clip_alpha);
        cairo_set_line_width(cr,1.4);cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr,-2.5,-5);cairo_line_to(cr,-3.5,-5);
        cairo_arc_negative(cr,-3.5,-3.5,1.5,-M_PI_2,-M_PI);
        cairo_line_to(cr,-5,4.5);cairo_arc_negative(cr,-3.5,4.5,1.5,M_PI,M_PI_2);
        cairo_line_to(cr,3.5,6);cairo_arc_negative(cr,3.5,4.5,1.5,M_PI_2,0);
        cairo_line_to(cr,5,-3.5);cairo_arc_negative(cr,3.5,-3.5,1.5,0,-M_PI_2);
        cairo_line_to(cr,2.5,-5);
        find_round(cr,-2.4,-6.3,4.8,2.7,1.1);
        cairo_move_to(cr,-2,-.3);cairo_line_to(cr,2,-.3);
        cairo_move_to(cr,-2,2.5);cairo_line_to(cr,.6,2.5);
        cairo_stroke(cr);cairo_restore(cr);
    }
}
// Draw the old icons above the new blur mask until the field replaces them.
// Capture only the inside of this pill, never the wallpaper or other windows.
static void find_snapshot(Finder *f){
    GtkWidget *bar=f->m->bar;
    int x,y,scale=gtk_widget_get_scale_factor(bar);
    if(f->width<28||!gtk_widget_translate_coordinates(f->m->section[0],bar,0,0,&x,&y))return;
    f->strip=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,f->width*scale,28*scale);
    cairo_surface_set_device_scale(f->strip,scale,scale);
    cairo_t *ctx=cairo_create(f->strip);
    find_round(ctx,2,2,f->width-4,24,12);
    cairo_clip(ctx);
    cairo_translate(ctx,-x,-y);
    gtk_widget_draw(bar,ctx);
    cairo_destroy(ctx);
}
static gboolean find_draw(GtkWidget *w G_GNUC_UNUSED,cairo_t *cr,Finder *f){
    double t=f->fraction;
    int width=round(f->width+(f->panel-f->width)*t);
    int h=round(28+(f->height-28)*t);
    int x=round(f->anchor+(f->x-f->anchor)*t),y=f->bottom-h;
    cairo_save(cr);
    cairo_set_operator(cr,CAIRO_OPERATOR_CLEAR);cairo_paint(cr);
    cairo_set_operator(cr,CAIRO_OPERATOR_OVER);
    find_glass(f,x,y,width,h);
    // Keep the silhouette and bottom center throughout the handoff.
    find_round(cr,x+.5,y+.5,width-1,h-1,FIND_RADIUS-.5);
    cairo_set_source_rgba(cr,30./255,30./255,46./255,.585+.285*t);cairo_fill_preserve(cr);
    cairo_set_line_width(cr,1);
    cairo_set_source_rgba(cr,69./255,71./255,90./255,.90+.10*t);cairo_stroke_preserve(cr);
    cairo_clip(cr);
    cairo_translate(cr,x,f->bottom-FIND_SIZE);
    if(h>52 && width>60){
        cairo_save(cr);
        cairo_rectangle(cr,0,FIND_SIZE-h,width,h-29);cairo_clip(cr);
        cairo_translate(cr,0,FIND_SIZE-h);
        if(t<1)cairo_push_group(cr);
        find_blend(f,cr,width);
        find_actions(f,cr);
        if(t<1){cairo_pop_group_to_source(cr);cairo_paint_with_alpha(cr,row_ease((t-.06)/.50));}
        cairo_restore(cr);
    }
    if(f->strip && t<.46){
        cairo_set_source_surface(cr,f->strip,f->anchor-x,FIND_SIZE-28);
        cairo_paint_with_alpha(cr,1.-row_ease(t/.46));
    }
    find_field(f,cr,width,t);
    cairo_restore(cr);
    return FALSE;
}
static void find_destroy(Finder *f){
    if(!f->win)return;
    if(f->tick)gtk_widget_remove_tick_callback(f->win,f->tick);
    if(f->motion)gtk_widget_remove_tick_callback(f->win,f->motion);
    f->menu_start=f->tint_start=0;f->motion=0;f->fade_start=f->size_start=f->icon_start=0;
    g_clear_pointer(&f->previous,cairo_surface_destroy);
    f->tick=0;f->fraction=0;
    release_effect(&f->blur);
    g_clear_pointer(&f->strip,cairo_surface_destroy);
    GtkWidget *win=f->win;f->win=NULL;
    gtk_widget_set_opacity(f->m->section[0],1);
    gtk_widget_destroy(win);
    find_reset(f);
}
static gboolean find_tick(GtkWidget *w G_GNUC_UNUSED,GdkFrameClock *clock,gpointer data){
    Finder *f=data;
    double t=row_ease((gdk_frame_clock_get_frame_time(clock)-f->start)/245000.);
    f->fraction=f->from+((f->closing?0.:1.)-f->from)*t;
    gtk_widget_set_opacity(f->m->section[0],1.-row_ease(f->fraction/.42));
    find_entry_opacity(f);
    find_redraw(f);
    if(t<1)return G_SOURCE_CONTINUE;
    f->tick=0;
    if(f->closing)find_destroy(f);
    return G_SOURCE_REMOVE;
}
static void find_move(Finder *f,gboolean closing){
    if(f->closing!=closing)
        gtk_layer_set_keyboard_mode(GTK_WINDOW(f->win),closing?GTK_LAYER_SHELL_KEYBOARD_MODE_NONE:GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    f->closing=closing;f->from=f->fraction;f->start=g_get_monotonic_time();
    if(!f->tick)f->tick=gtk_widget_add_tick_callback(f->win,find_tick,f,NULL);
}
static void find_run(Finder *f){
    if(f->closing||f->selected>=(int)f->hits->len)return;
    FindItem *i=f->hits->pdata[f->selected];
    GError *err=NULL;
    if(i->app){
        GdkAppLaunchContext *ctx=gdk_display_get_app_launch_context(gtk_widget_get_display(f->win));
        gdk_app_launch_context_set_timestamp(ctx,gtk_get_current_event_time());
        g_app_info_launch(i->app,NULL,G_APP_LAUNCH_CONTEXT(ctx),&err);
        g_object_unref(ctx);
    }else{
        // Only the numeric history ID crosses the process boundary.
        char *argv[]={"sh","-c","printf %s \"$1\" | cliphist decode | wl-copy","clip-selection",i->id,NULL};
        g_spawn_async(NULL,argv,NULL,G_SPAWN_SEARCH_PATH,NULL,NULL,NULL,&err);
    }
    if(err){g_warning("Search: %s",err->message);g_error_free(err);return;}
    find_move(f,TRUE);
}
static void find_pan(Finder *f){
    if(f->offset!=f->pan_to){
        f->pan_from=f->view;f->pan_to=f->offset;
        f->pan_start=g_get_monotonic_time();
        find_animate(f);
    }
}
static void find_highlight(Finder *f,int index,gboolean reveal){
    if(!f->hits->len)return;
    index=CLAMP(index,0,(int)f->hits->len-1);
    if(index!=f->selected){
        for(guint k=0;k<f->hits->len;k++){
            FindItem *i=f->hits->pdata[k];i->initial=i->emphasis;
        }
        f->selection_start=g_get_monotonic_time();find_animate(f);
    }
    f->selected=index;
    FindItem *item=f->hits->pdata[f->selected];
    if(reveal)f->offset=CLAMP(f->offset,item->top+item->slots-find_rows(f),item->top);
    find_pan(f);
    if(reveal)f->target=item->top-f->offset;
    find_previews(f);
    find_redraw(f);
}
static void find_select(Finder *f,int index){
    find_highlight(f,index,TRUE);
}
static gboolean find_key(GtkWidget *w G_GNUC_UNUSED,GdkEventKey *e,Finder *f){
    if(f->closing)return TRUE;
    if(f->menu>=0){
        menu_transition(f,TRUE);
        if(e->keyval==GDK_KEY_Escape||e->keyval==GDK_KEY_Return||e->keyval==GDK_KEY_KP_Enter)return TRUE;
    }
    if((e->state&GDK_SUPER_MASK)&&(e->keyval==GDK_KEY_d||e->keyval==GDK_KEY_w)){
        gboolean clips=e->keyval==GDK_KEY_w;
        if(f->clips==clips)find_move(f,TRUE);else find_tab(f,clips);
        return TRUE;
    }
    // Resume keyboard navigation in the visible list after free scrolling.
    if(f->hits->len && (e->keyval==GDK_KEY_Up || e->keyval==GDK_KEY_Down ||
            e->keyval==GDK_KEY_Return || e->keyval==GDK_KEY_KP_Enter)){
        FindItem *i=f->hits->pdata[f->selected];
        if(i->top+i->slots<=f->offset || i->top>=f->offset+find_rows(f)){
            double edge=e->keyval==GDK_KEY_Up?find_rows(f)-.001:0;
            find_select(f,find_index(f,f->offset+edge));
            return TRUE;
        }
    }
    switch(e->keyval){
    case GDK_KEY_Escape:find_move(f,TRUE);break;
    case GDK_KEY_Tab:case GDK_KEY_ISO_Left_Tab:find_tab(f,!f->clips);break;
    case GDK_KEY_Up:find_select(f,f->selected-1);break;
    case GDK_KEY_Down:find_select(f,f->selected+1);break;
    case GDK_KEY_Page_Up:find_select(f,find_index(f,MAX(0,f->offset+(int)f->target-find_rows(f))));break;
    case GDK_KEY_Page_Down:find_select(f,find_index(f,f->offset+(int)f->target+find_rows(f)));break;
    case GDK_KEY_Return:case GDK_KEY_KP_Enter:find_run(f);break;
    default:return FALSE;
    }
    return TRUE;
}
static int find_hit(Finder *f,double px,double py){
    double x=px-f->x,y=py-f->bottom+round(f->height);
    if(x<0||x>=f->panel||y<0||y>=f->height)return -1;
    if(y>=FIND_TOP&&y<FIND_TOP+find_rows(f)*find_step(f)){
        int k=find_index(f,(y-FIND_TOP+round(f->view*find_step(f)))/find_step(f));
        if(k<(int)f->hits->len)return k;
    }
    return -4;
}
static int find_action_hit(Finder *f,double px,double py){
    double x=px-f->x-action_x(f),y=py-f->bottom+round(f->height)-f->menu_y;
    return x>=0 && x<MENU_W && y>=0 && y<MENU_H?(x<MENU_W*.5?0:1):-1;
}
static void find_action(Finder *f,int button){
    if(button<0 || button>1 || f->menu<0 || f->menu>=(int)f->hits->len)return;
    if(button==1&&!f->confirm){f->confirm=TRUE;find_redraw(f);return;}
    FindItem *i=f->hits->pdata[f->menu];
    char *key=g_strdup(i->id);
    f->menu=-1;find_capture(f);
    find_reset(f);f->switching=TRUE;f->fade_start=f->pan_start=0;
    find_read(f,button==0?"delete":"clear",key);
    g_free(key);find_filter(f);find_redraw(f);
}
static gboolean find_mouse(GtkWidget *w G_GNUC_UNUSED,GdkEventButton *e,Finder *f){
    if(f->closing)return TRUE;
    int k=find_hit(f,e->x_root,e->y_root);
    if(f->menu>=0 && !f->menu_closing && e->button==1){
        int a=find_action_hit(f,e->x_root,e->y_root);
        if(e->type==GDK_BUTTON_PRESS)f->action_down=a;
        if(e->type==GDK_BUTTON_RELEASE){
            if(a>=0&&a==f->action_down)find_action(f,a);
            else menu_transition(f,TRUE);
            f->action_down=-1;find_redraw(f);
        }
        return TRUE;
    }
    if(e->button!=1&&e->button!=3)return TRUE;
    if(e->type==GDK_BUTTON_PRESS)f->pressed=k;
    if(e->type==GDK_BUTTON_RELEASE && k==f->pressed){
        if(k==-1)find_move(f,TRUE);
        else if(k>=0 && e->button==3 && f->clips){
            find_select(f,k);FindItem *i=f->hits->pdata[k];
            f->menu=k;f->hover=f->action_down=-1;f->confirm=FALSE;
            int top=FIND_TOP+(i->top-f->offset)*find_step(f);
            int y=i->image?top+6:top+(i->slots*find_step(f)-MENU_H)/2;
            f->menu_y=CLAMP(y,MENU_GAP,(int)f->goal-36-MENU_H);
            f->menu_alpha=0;f->tint_start=0;f->tint[0]=f->tint[1]=0;
            menu_transition(f,FALSE);
            find_redraw(f);
        }else if(k>=0 && e->button==1){find_highlight(f,k,FALSE);find_run(f);}
        f->pressed=-5;
    }
    return k!=-4;
}
static gboolean find_hover(GtkWidget *w G_GNUC_UNUSED,GdkEventMotion *e,Finder *f){
    int k=find_hit(f,e->x_root,e->y_root);
    if(f->menu>=0){
        int hit=find_action_hit(f,e->x_root,e->y_root);
        if(hit!=f->hover){
            f->hover=hit;memcpy(f->tint_from,f->tint,sizeof f->tint);
            f->tint_start=g_get_monotonic_time();find_animate(f);
        }
        k=hit;
    }else if(!f->tick && !f->pan_start && k>=0 && f->selected!=k){
        find_highlight(f,k,FALSE);
    }
    gboolean pointer=k>=0;
    if(f->pointer!=pointer && gtk_widget_get_window(f->win)){
        f->pointer=pointer;
        const char *name=pointer?"pointer":"default";
        GdkCursor *cursor=gdk_cursor_new_from_name(gtk_widget_get_display(f->win),name);
        gdk_window_set_cursor(gtk_widget_get_window(f->win),cursor);
        g_clear_object(&cursor);
    }
    return FALSE;
}
static gboolean find_scroll(GtkWidget *w G_GNUC_UNUSED,GdkEventScroll *e,Finder *f){
    if(f->menu>=0 && !f->menu_closing)menu_transition(f,TRUE);
    if(f->total<=find_rows(f))return TRUE;
    // Only keyboard navigation reveals a row. Wheel and touchpad input
    // move the viewport independently of the highlighted item.
    double next=CLAMP(f->offset+list_pixels(e)/find_step(f),0.,f->total-find_rows(f));
    if(next!=f->offset){
        f->offset=next;
        find_pan(f);
        find_previews(f);
    }
    return TRUE;
}
// With quarter-step scaling, two logical pixels always map to an
// integer or half-integer physical distance. Centering there makes both
// edges of a symmetric stroke sample the same pixel coverage.
static void find_align(Finder *f,int screen,int scale){
    f->panel=MAX(FIND_WIDTH,f->width);
    if(scale>1 && f->panel<screen)f->panel+=(f->panel&1);
    int travel=screen-f->panel;
    int delta=f->panel-f->width;
    int x=f->anchor-delta/2;
    if(scale>1 && ((x+f->panel/2)&1)){
        x+=(x<=0 || (!(delta&1) && x<travel))?1:-1;
    }
    f->x=CLAMP(x,0,MAX(0,travel));
}
static void find_anchor(Finder *f){
    Music *m=f->m;
    GdkRectangle rect=geometry(m);
    GtkAllocation a;gtk_widget_get_allocation(m->section[0],&a);
    int left=m->shifted?gtk_layer_get_margin(GTK_WINDOW(m->bar),LEFT):(rect.width-gtk_widget_get_allocated_width(m->bar))/2;
    f->width=MAX(28,a.width);
    // Keep a wide workspace row at its own width. Only narrower rows
    // need horizontal travel, split evenly around their existing center.
    f->anchor=left+a.x;
    find_align(f,rect.width,gtk_widget_get_scale_factor(m->bar));
    gtk_widget_set_size_request(f->entry,f->panel-40,22);
    f->limit=rect.height*45/100;
    f->bottom=rect.height-gtk_layer_get_margin(GTK_WINDOW(m->bar),BOTTOM);
    f->height=f->goal=FIND_SIZE;f->rows=20;
    f->y=f->bottom-FIND_SIZE;
    gtk_fixed_move(GTK_FIXED(f->fixed),f->entry,f->x+26,f->y+FIND_FIELD-11);
}
static void find_open(Finder *f,gboolean clips){
    controls_dismiss(f->m);
    if(f->win){
        if(f->closing)find_move(f,FALSE);
        else if(f->clips==clips){find_move(f,TRUE);return;}
        find_tab(f,clips);return;
    }
    Music *m=f->m;
    if(m->calendar.outside)month_close(&m->calendar);
    power_close(&m->power);
    f->last_mask=(GdkRectangle){0};f->pointer=FALSE;
    f->closing=FALSE;f->pressed=-5;
    f->win=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *win=GTK_WINDOW(f->win);
    gtk_widget_set_name(f->win,"bar-search");
    gtk_layer_init_for_window(win);
    gtk_layer_set_monitor(win,gtk_layer_get_monitor(GTK_WINDOW(m->bar)));
    gtk_layer_set_namespace(win,"bar-search");
    gtk_layer_set_layer(win,GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_exclusive_zone(win,-1);
    gtk_layer_set_keyboard_mode(win,GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    for(int j=0;j<4;j++)gtk_layer_set_anchor(win,j,TRUE);
    gtk_widget_set_visual(f->win,gdk_screen_get_rgba_visual(gtk_widget_get_screen(f->win)));
    gtk_widget_set_app_paintable(f->win,TRUE);
    f->fixed=gtk_fixed_new();gtk_container_add(GTK_CONTAINER(win),f->fixed);
    f->entry=gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(f->entry),160);
    gtk_entry_set_width_chars(GTK_ENTRY(f->entry),1);
    gtk_widget_set_opacity(f->entry,0);
    gtk_fixed_put(GTK_FIXED(f->fixed),f->entry,0,0);
    find_anchor(f);
    find_snapshot(f);
    gtk_widget_add_events(f->win,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|GDK_POINTER_MOTION_MASK|GDK_SCROLL_MASK|GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(f->win,"draw",G_CALLBACK(find_draw),f);
    g_signal_connect(f->win,"key-press-event",G_CALLBACK(find_key),f);
    g_signal_connect(f->win,"button-press-event",G_CALLBACK(find_mouse),f);
    g_signal_connect(f->win,"button-release-event",G_CALLBACK(find_mouse),f);
    g_signal_connect(f->win,"motion-notify-event",G_CALLBACK(find_hover),f);
    g_signal_connect(f->win,"scroll-event",G_CALLBACK(find_scroll),f);
    g_signal_connect_swapped(f->entry,"changed",G_CALLBACK(find_filter),f);
    gtk_widget_show_all(f->win);
    find_tab(f,clips);find_move(f,FALSE);
}
static void find_bus(GDBusConnection *c,const char *sender,const char *path,const char *iface,const char *member,GVariant *args,gpointer data){
    find_open(data,!strcmp(member,"Clipboard"));
}
static void find_attach(Music *m){
    Finder *f=g_new0(Finder,1);m->finder=f;f->m=m;
    f->items=g_ptr_array_new_with_free_func(find_free);f->hits=g_ptr_array_new();
    f->theme=gtk_icon_theme_new();
    gtk_icon_theme_set_custom_theme(f->theme,"MacTahoe-dark");
    f->blur.manager=m->sections_blur.manager;
    f->blur.compositor=m->sections_blur.compositor;

    f->bus=g_bus_get_sync(G_BUS_TYPE_SESSION,NULL,NULL);
    if(f->bus)f->signal=g_dbus_connection_signal_subscribe(f->bus,NULL,"org.waybar.Search",NULL,"/org/waybar/Search",NULL,G_DBUS_SIGNAL_FLAGS_NONE,find_bus,f,NULL);
}
static void find_clear(Music *m){
    Finder *f=m->finder;
    if(!f)return;
    if(f->signal)g_dbus_connection_signal_unsubscribe(f->bus,f->signal);
    g_clear_object(&f->bus);
    find_destroy(f);g_clear_object(&f->theme);
    g_ptr_array_unref(f->items);g_ptr_array_unref(f->hits);g_free(f);
    m->finder=NULL;
}
