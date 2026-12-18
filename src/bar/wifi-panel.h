/* NetworkManager is subscribed only while the control is expanded. */
#include <NetworkManager.h>
enum { W_JOIN=200,W_SCAN,W_LEAVE,W_SUBMIT,W_SETTINGS,W_FIELD,W_NEW };
typedef enum { WIFI_OPEN,WIFI_PSK,WIFI_SAE,WIFI_OWE,WIFI_ADVANCED } WifiAuth;
typedef struct {
    char *id,*name;
    NMAccessPoint *ap;
    NMConnection *profile;
    WifiAuth auth;
    int strength;
    gboolean active;
} WifiRow;
struct Wifi {
    BtPanel *panel;
    NMClient *client;
    NMDeviceWifi *device;
    NMActiveConnection *joining;
    GCancellable *cancel;
    GtkWidget *entry;
    GPtrArray *rows;
    const char *message;
    int refs,busy;
    guint refresh,scan_timeout;
    gboolean ready,powered,password,scanning;
};
static void wifi_settings(void){
    char *args[]={"nm-connection-editor",NULL};
    g_spawn_async(NULL,args,NULL,G_SPAWN_SEARCH_PATH,NULL,NULL,NULL,NULL);
}
static void wifi_free_row(gpointer data){
    WifiRow *r=data;
    g_clear_object(&r->ap);g_clear_object(&r->profile);
    g_free(r->name);g_free(r->id);g_free(r);
}
static Wifi *wifi_ref(Wifi *s){s->refs++;return s;}
static void wifi_unref(Wifi *s){
    if(--s->refs)return;
    g_clear_object(&s->device);g_clear_object(&s->client);
    g_clear_object(&s->cancel);g_ptr_array_unref(s->rows);g_free(s);
}
static WifiRow *wifi_row(Wifi *s,const char *id){
    if(id)for(guint i=0;i<s->rows->len;i++){
        WifiRow *r=s->rows->pdata[i];
        if(!strcmp(id,r->id))return r;
    }
    return NULL;
}
static gint wifi_sort(gconstpointer a,gconstpointer b){
    const WifiRow *x=*(WifiRow *const *)a,*y=*(WifiRow *const *)b;
    if(x->active!=y->active)return y->active-x->active;
    if(!!x->profile!=!!y->profile)return !!y->profile-!!x->profile;
    if(x->strength!=y->strength)return y->strength-x->strength;
    return g_strcmp0(x->name,y->name);
}
static WifiAuth wifi_auth(NMAccessPoint *ap){
    guint flags=nm_access_point_get_rsn_flags(ap)|nm_access_point_get_wpa_flags(ap);
    if(flags&NM_802_11_AP_SEC_KEY_MGMT_PSK)return WIFI_PSK;
    if(flags&NM_802_11_AP_SEC_KEY_MGMT_SAE)return WIFI_SAE;
    if(flags&(NM_802_11_AP_SEC_KEY_MGMT_OWE|NM_802_11_AP_SEC_KEY_MGMT_OWE_TM))return WIFI_OWE;
    return flags || (nm_access_point_get_flags(ap)&NM_802_11_AP_FLAGS_PRIVACY)?WIFI_ADVANCED:WIFI_OPEN;
}
static void wifi_back(Wifi *s){
    s->password=FALSE;
    gtk_entry_set_text(GTK_ENTRY(s->entry),"");
    gtk_widget_hide(s->entry);
    g_clear_pointer(&s->panel->selected,g_free);
    s->message=NULL;
}
static int wifi_view(Wifi *s){
    return s->password?1:s->panel->selected?2:!s->ready?3:!s->powered?4:5;
}
static void wifi_layout(Wifi *s){
    BtPanel *p=s->panel;
    if(!p)return;
    if(p->selected && !wifi_row(s,p->selected))wifi_back(s);
    p->candidates=s->rows->len;
    p->rows=CLAMP(p->candidates,1,MIN(7,(p->layer.bottom-170)/BT_ROW));
    panel_resize(p,s->password?142:p->selected?116:!s->powered?75:30+BT_FOOT+p->rows*BT_ROW,s->powered);
}
static gboolean wifi_reload(gpointer data);
static void wifi_queue(Wifi *s){
    if(s->panel && !s->refresh)s->refresh=g_timeout_add(75,wifi_reload,s);
}
static void wifi_scan_end(Wifi *s){
    if(s->scan_timeout)g_source_remove(s->scan_timeout);
    s->scan_timeout=0;s->scanning=FALSE;wifi_queue(s);
}
static gboolean wifi_scan_timeout(gpointer data){
    Wifi *s=data;s->scan_timeout=0;wifi_scan_end(s);return G_SOURCE_REMOVE;
}
static gboolean wifi_reload(gpointer data){
    Wifi *s=data;
    s->refresh=0;
    NMDeviceWifi *dev=NULL;
    const GPtrArray *devices=nm_client_get_devices(s->client);
    for(guint i=0;i<devices->len;i++){
        NMDevice *d=devices->pdata[i];
        if(!NM_IS_DEVICE_WIFI(d) || !nm_device_get_managed(d))continue;
        if(!dev || nm_device_get_state(d)==NM_DEVICE_STATE_ACTIVATED)dev=NM_DEVICE_WIFI(d);
    }
    if(dev!=s->device){
        if(s->device)g_signal_handlers_disconnect_by_data(s->device,s);
        g_set_object(&s->device,dev);
        if(dev){
            const char *events[]={"notify::access-points","notify::active-access-point",
                "notify::state","notify::available-connections",NULL};
            for(int j=0;events[j];j++)g_signal_connect_swapped(dev,events[j],G_CALLBACK(wifi_queue),s);
            g_signal_connect_swapped(dev,"notify::last-scan",G_CALLBACK(wifi_scan_end),s);
        }
    }
    s->powered=dev && nm_client_wireless_get_enabled(s->client) &&
        nm_client_wireless_hardware_get_enabled(s->client);
    g_ptr_array_set_size(s->rows,0);
    if(s->powered){
        const GPtrArray *aps=nm_device_wifi_get_access_points(dev);
        const GPtrArray *profiles=nm_device_get_available_connections(NM_DEVICE(dev));
        for(guint k=0;k<aps->len;k++){
            NMAccessPoint *ap=aps->pdata[k];
            GBytes *ssid=nm_access_point_get_ssid(ap);
            if(!ssid || !g_bytes_get_size(ssid))continue;
            gsize len;
            const guint8 *raw=g_bytes_get_data(ssid,&len);
            WifiAuth auth=wifi_auth(ap);
            g_autofree char *encoded=g_base64_encode(raw,len);
            g_autofree char *id=g_strdup_printf("%d:%s",auth,encoded);
            gboolean active=ap==nm_device_wifi_get_active_access_point(dev) &&
                nm_device_get_state(NM_DEVICE(dev))==NM_DEVICE_STATE_ACTIVATED;
            int strength=nm_access_point_get_strength(ap);
            WifiRow *r=wifi_row(s,id);
            if(r && (r->active || (!active && strength<=r->strength)))continue;
            if(!r){
                r=g_new0(WifiRow,1);r->id=g_steal_pointer(&id);r->auth=auth;
                r->name=nm_utils_ssid_to_utf8(raw,len);
                g_strdelimit(r->name,"\r\n\t",' ');
                g_ptr_array_add(s->rows,r);
            }
            g_set_object(&r->ap,ap);r->strength=strength;r->active=active;
            g_clear_object(&r->profile);
            for(guint j=0;j<profiles->len;j++){
                NMConnection *c=profiles->pdata[j];
                if(nm_access_point_connection_valid(ap,c)){r->profile=g_object_ref(c);break;}
            }
        }
        g_ptr_array_sort(s->rows,wifi_sort);
    }
    wifi_layout(s);return G_SOURCE_REMOVE;
}
static void wifi_ready(GObject *o G_GNUC_UNUSED,GAsyncResult *result,gpointer data){
    Wifi *s=data;
    s->client=nm_client_new_finish(result,NULL);
    if(s->panel){
        s->ready=TRUE;
        if(s->client){
            const char *events[]={"notify::devices","notify::wireless-enabled",
                "notify::wireless-hardware-enabled","notify::connections",NULL};
            for(int i=0;events[i];i++)g_signal_connect_swapped(s->client,events[i],G_CALLBACK(wifi_queue),s);
            wifi_reload(s);
        }else wifi_layout(s);
    }
    wifi_unref(s);
}
static void wifi_start(BtPanel *p){
    Wifi *s=p->wifi=g_new0(Wifi,1);
    s->refs=1;s->panel=p;s->cancel=g_cancellable_new();
    s->rows=g_ptr_array_new_with_free_func(wifi_free_row);
    GtkWidget *fixed=gtk_fixed_new();
    gtk_container_add(GTK_CONTAINER(p->layer.win),fixed);gtk_widget_show(fixed);
    s->entry=gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(s->entry),FALSE);
    gtk_entry_set_input_purpose(GTK_ENTRY(s->entry),GTK_INPUT_PURPOSE_PASSWORD);
    gtk_entry_set_max_length(GTK_ENTRY(s->entry),64);
    gtk_widget_set_opacity(s->entry,0);
    gtk_fixed_put(GTK_FIXED(fixed),s->entry,0,0);
    g_signal_connect_swapped(s->entry,"changed",G_CALLBACK(bt_animate),p);
    g_signal_connect_swapped(s->entry,"notify::cursor-position",G_CALLBACK(bt_animate),p);
    g_signal_connect_swapped(s->entry,"notify::selection-bound",G_CALLBACK(bt_animate),p);
    nm_client_new_async(s->cancel,wifi_ready,wifi_ref(s));
}
static void wifi_end(BtPanel *p){
    Wifi *s=p->wifi;
    if(s->refresh)g_source_remove(s->refresh);
    if(s->scan_timeout)g_source_remove(s->scan_timeout);
    if(s->client)g_signal_handlers_disconnect_by_data(s->client,s);
    if(s->device)g_signal_handlers_disconnect_by_data(s->device,s);
    if(s->joining)g_signal_handlers_disconnect_by_data(s->joining,s);
    g_clear_object(&s->joining);
    g_signal_handlers_disconnect_by_data(s->entry,p);
    gtk_entry_set_text(GTK_ENTRY(s->entry),"");
    s->panel=NULL;p->wifi=NULL;g_cancellable_cancel(s->cancel);wifi_unref(s);
}
static void wifi_join_state(Wifi *s){
    NMActiveConnectionState state=nm_active_connection_get_state(s->joining);
    if(state!=NM_ACTIVE_CONNECTION_STATE_ACTIVATED && state!=NM_ACTIVE_CONNECTION_STATE_DEACTIVATED)return;
    g_signal_handlers_disconnect_by_data(s->joining,s);
    g_clear_object(&s->joining);s->busy=0;
    if(state==NM_ACTIVE_CONNECTION_STATE_ACTIVATED){
        wifi_back(s);s->panel->offset=s->panel->scroll=s->panel->scroll_from=0;
    }else s->message="Couldn’t connect. Check the network or password.";
    wifi_queue(s);
}
static void wifi_done(GObject *obj,GAsyncResult *res,gpointer data){
    Wifi *s=data;
    gboolean ok=FALSE;
    NMActiveConnection *ac=NULL;
    switch(s->busy){
    case W_SCAN:ok=nm_device_wifi_request_scan_finish(NM_DEVICE_WIFI(obj),res,NULL);break;
    case W_LEAVE:ok=nm_device_disconnect_finish(NM_DEVICE(obj),res,NULL);break;
    case BT_POWER:ok=nm_client_dbus_set_property_finish(NM_CLIENT(obj),res,NULL);break;
    case W_JOIN:ac=nm_client_activate_connection_finish(NM_CLIENT(obj),res,NULL);break;
    case W_NEW:ac=nm_client_add_and_activate_connection_finish(NM_CLIENT(obj),res,NULL);break;
    }
    if(s->panel){
        if(ac){
            s->joining=g_steal_pointer(&ac);
            g_signal_connect_swapped(s->joining,"notify::state",G_CALLBACK(wifi_join_state),s);
            wifi_join_state(s);
        }else{
            if(!ok)s->message=s->busy==W_SCAN?"Scan unavailable. Try again shortly.":
                s->busy==BT_POWER?"Couldn’t change Wi-Fi power":
                s->busy==W_LEAVE?"Couldn’t disconnect":"Couldn’t connect. Try again.";
            if(s->busy==W_SCAN){
                if(ok && s->scanning)s->scan_timeout=g_timeout_add_seconds(10,wifi_scan_timeout,s);
                if(!ok)wifi_scan_end(s);
            }
            if(ok && s->busy==W_LEAVE)wifi_back(s);
            s->busy=0;
        }
        wifi_queue(s);
    }
    g_clear_object(&ac);wifi_unref(s);
}
// Only NetworkManager receives the secret. Do not put it in argv or markup.
static NMConnection *wifi_connection(GBytes *ssid,WifiAuth auth,const char *password){
    NMConnection *c=nm_simple_connection_new();
    NMSetting *base=nm_setting_connection_new();
    g_object_set(base,NM_SETTING_CONNECTION_TYPE,NM_SETTING_WIRELESS_SETTING_NAME,NULL);
    nm_setting_connection_add_permission(NM_SETTING_CONNECTION(base),"user",g_get_user_name(),NULL);
    nm_connection_add_setting(c,base);
    NMSetting *wireless=nm_setting_wireless_new();
    g_object_set(wireless,NM_SETTING_WIRELESS_SSID,ssid,NULL);
    nm_connection_add_setting(c,wireless);
    if(auth!=WIFI_OPEN){
        NMSetting *security=nm_setting_wireless_security_new();
        const char *method=auth==WIFI_OWE?"owe":auth==WIFI_SAE?"sae":"wpa-psk";
        g_object_set(security,NM_SETTING_WIRELESS_SECURITY_KEY_MGMT,method,NULL);
        if(password)g_object_set(security,NM_SETTING_WIRELESS_SECURITY_PSK,password,NULL);
        nm_connection_add_setting(c,security);
    }
    return c;
}
static void wifi_action(BtPanel *p,int action,const char *path){
    Wifi *s=p->wifi;
    WifiRow *r=wifi_row(s,path);
    p->hover=p->was=-1;
    if(action==W_FIELD){gtk_widget_grab_focus(s->entry);return;}
    if(action==B_BACK){wifi_back(s);wifi_layout(s);return;}
    if(action==W_SETTINGS){bt_move(p,TRUE);wifi_settings();return;}
    if(s->busy || !s->device)return;
    s->message=NULL;
    if(action==BT_POWER){
        wifi_back(s);
        s->busy=BT_POWER;
        nm_client_dbus_set_property(s->client,NM_DBUS_PATH,NM_DBUS_INTERFACE,"WirelessEnabled",
            g_variant_new_boolean(!s->powered),5000,s->cancel,wifi_done,wifi_ref(s));
    }else if(action==W_SCAN && !s->scanning){
        s->busy=W_SCAN;s->scanning=TRUE;
        nm_device_wifi_request_scan_async(s->device,s->cancel,wifi_done,wifi_ref(s));
    }else if(r){
        if(action==B_DETAILS){
            g_free(p->selected);p->selected=g_strdup(r->id);
        }else if(r->active && (action==W_JOIN || action==W_LEAVE)){
            s->busy=W_LEAVE;
            nm_device_disconnect_async(NM_DEVICE(s->device),s->cancel,wifi_done,wifi_ref(s));
        }else if(!r->active && (action==W_JOIN || action==W_SUBMIT)){
            const char *ap=nm_object_get_path(NM_OBJECT(r->ap));
            if(r->profile && action==W_JOIN){
                s->busy=W_JOIN;
                nm_client_activate_connection_async(s->client,r->profile,NM_DEVICE(s->device),ap,
                    s->cancel,wifi_done,wifi_ref(s));
            }else if(r->auth==WIFI_ADVANCED){
                s->message="This network requires advanced settings.";
                g_free(p->selected);p->selected=g_strdup(r->id);
            }else{
                const char *password=NULL;
                if(r->auth==WIFI_PSK || r->auth==WIFI_SAE){
                    if(!s->password){
                        g_free(p->selected);p->selected=g_strdup(r->id);
                        s->password=TRUE;gtk_widget_show(s->entry);gtk_widget_grab_focus(s->entry);
                        wifi_layout(s);return;
                    }
                    password=gtk_entry_get_text(GTK_ENTRY(s->entry));
                    if(r->auth==WIFI_PSK?!nm_utils_wpa_psk_valid(password):!*password){
                        s->message="Check the password length";wifi_layout(s);return;
                    }
                }
                g_autoptr(NMConnection) c=wifi_connection(nm_access_point_get_ssid(r->ap),r->auth,password);
                s->busy=W_NEW;
                nm_client_add_and_activate_connection_async(s->client,c,NM_DEVICE(s->device),ap,
                    s->cancel,wifi_done,wifi_ref(s));
                gtk_entry_set_text(GTK_ENTRY(s->entry),"");
            }
        }
    }
    wifi_layout(s);
}
static gboolean wifi_key(BtPanel *p,GdkEventKey *e){
    if(e->keyval==GDK_KEY_Escape){
        if(p->selected)wifi_action(p,B_BACK,NULL);else bt_move(p,TRUE);
        return TRUE;
    }
    if(!p->wifi->password || p->wifi->busy)return TRUE;
    if(e->keyval==GDK_KEY_Return || e->keyval==GDK_KEY_KP_Enter){
        wifi_action(p,W_SUBMIT,p->selected);return TRUE;
    }
    return FALSE;
}
static void wifi_draw_row(BtPanel *p,cairo_t *cr,PangoLayout *l,WifiRow *r,int y,gboolean detail){
    int w=p->layer.width,cx=BT_EDGE+BT_RADIUS;
    if(!detail && !p->wifi->busy){
        bt_hit_add(p,cr,W_JOIN,r->id,BT_EDGE,y-BT_ROW/2,w-36-BT_EDGE,BT_ROW);
        bt_hit_add(p,cr,B_DETAILS,r->id,w-35,y-16,30,32);
    }
    const char *icons[]={"󰤯","󰤟","󰤢","󰤥","󰤨"};
    bt_box(cr,cx-11,y-11,22,22,11,r->active?BT_ACTIVE:0x45475a);
    bt_label(cr,l,BT_ICON,icons[CLAMP((r->strength+12)/25,0,4)],cx,y,22,r->active?0x1e1e2e:BT_WHITE,FALSE);
    int right=w-(detail?16:44);
    if(!detail){
        panel_info(cr,w,y);
        if(r->active)bt_label(cr,l,BT_SMALL,"Disconnect",right-30,y,70,BT_BLUE,FALSE);
        else if(r->auth==WIFI_PSK || r->auth==WIFI_SAE || r->auth==WIFI_ADVANCED)
            bt_label(cr,l,"JetBrainsMonoNL Nerd Font Propo 12px","",right-6,y,16,BT_DIM,FALSE);
        else bt_label(cr,l,BT_SMALL,r->auth==WIFI_OPEN?"Open":"OWE",right-15,y,38,BT_DIM,FALSE);
        right-=r->active?75:44;
    }
    bt_label(cr,l,r->active?"SF Pro Text SemiBold 12px":BT_TEXT,r->name,39,y,right-39,
        r->active?BT_WHITE:0xbac2de,TRUE);
}
static void wifi_body(BtPanel *p,cairo_t *cr,int h){
    Wifi *s=p->wifi;
    WifiRow *r=wifi_row(s,p->selected);
    int w=p->layer.width,y=h-BT_FOOT/2;
    g_autoptr(PangoLayout) l=pango_cairo_create_layout(cr);
    const char *status=s->message;
    if(s->busy==W_JOIN || s->busy==W_NEW)status="Connecting…";
    if(s->busy==W_LEAVE)status="Disconnecting…";
    cairo_save(cr);cairo_rectangle(cr,0,0,w,MAX(0,h-BT_FOOT-1));cairo_clip(cr);
    if(r){
        wifi_draw_row(p,cr,l,r,23,TRUE);
        if(s->password){
            bt_label(cr,l,BT_SMALL,status?status:"Enter Wi-Fi password",14,49,w-28,
                s->message?BT_PINK:BT_DIM,TRUE);
            bt_box(cr,8,65,w-16,34,13,0x313244);
            // The entry handles editing, input methods and paste. Only draw
            // its selection geometry and mask, including in cached fade frames.
            GtkEditable *entry=GTK_EDITABLE(s->entry);
            int count=gtk_entry_get_text_length(GTK_ENTRY(entry));
            int pos=gtk_editable_get_position(entry),start=0,end=0;
            int span=(w-44)/8,first=MAX(0,pos-span);
            int last=MIN(count,first+span);
            if(gtk_editable_get_selection_bounds(entry,&start,&end)){
                start=MAX(start,first);end=MIN(end,last);
                if(end>start)bt_box(cr,20+8*(start-first),72,8*(end-start),20,4,0x585b70);
            }
            for(int i=first;i<last;i++)bt_box(cr,22+8*(i-first),80,4,4,2,BT_WHITE);
            if(!s->busy)bt_box(cr,19+8*(pos-first),74,1.5,16,.75,BT_BLUE);
            if(!count)bt_label(cr,l,BT_TEXT,s->busy?"Joining…":"Password",25,82,w-48,BT_DIM,TRUE);
        }else{
            const char *types[]={"Open","WPA Personal","WPA3 Personal","Enhanced Open","Advanced"};
            g_autofree char *line=g_strdup_printf("%s  ·  %u MHz  ·  %d%%",types[r->auth],
                nm_access_point_get_frequency(r->ap),r->strength);
            bt_label(cr,l,BT_SMALL,line,14,46,w-28,BT_DIM,TRUE);
            bt_label(cr,l,BT_SMALL,status?status:r->active?"Connected":r->profile?"Saved":"Available",
                14,68,w-28,s->message?BT_PINK:BT_WHITE,TRUE);
        }
    }else if(!s->powered){
        bt_label(cr,l,BT_TEXT,status?status:!s->ready?"Loading networks…":!s->device?"Wi-Fi unavailable":
            !nm_client_wireless_hardware_get_enabled(s->client)?"Wi-Fi hardware disabled":"Wi-Fi is off",
            w/2,24,w-24,BT_DIM,FALSE);
    }else{
        bt_label(cr,l,BT_SMALL,status?status:"Wi-Fi Networks",15,17,w-28,s->message?BT_PINK:BT_DIM,TRUE);
        int span=p->rows*BT_ROW;
        cairo_save(cr);cairo_rectangle(cr,0,30,w,span);cairo_clip(cr);
        if(!p->candidates)bt_label(cr,l,BT_TEXT,s->scanning?"Scanning…":"No networks found",w/2,BT_FIRST,w-28,BT_DIM,FALSE);
        for(int i=(int)p->scroll;i<MIN(p->candidates,(int)p->scroll+p->rows+1);i++)
            wifi_draw_row(p,cr,l,s->rows->pdata[i],BT_FIRST+round((i-p->scroll)*BT_ROW),FALSE);
        if(p->candidates>p->rows){
            double scale=(double)span/p->candidates;
            bt_box(cr,w-BT_EDGE,30+p->scroll*scale,1,p->rows*scale,.5,0x585b70);
        }
        cairo_restore(cr);
    }
    cairo_restore(cr);
    if(r){
        bt_tool(p,cr,l,h,0,B_BACK,NULL,"",BT_WHITE);
        gboolean advanced=!r->profile && r->auth==WIFI_ADVANCED;
        int action=s->password?W_SUBMIT:r->active?W_LEAVE:advanced?W_SETTINGS:W_JOIN;
        const char *label=s->password?"Join":r->active?"Disconnect":advanced?"Settings":"Connect";
        int size=MIN(w/2-55,76);
        if(!s->busy)bt_hit_add(p,cr,action,r->id,31,y-13,size,26);
        bt_label(cr,l,BT_TEXT,label,31+size/2,y,size-4,s->busy?BT_DIM:BT_BLUE,FALSE);
        if(s->password)bt_hit_add(p,cr,W_FIELD,NULL,8,65,w-16,34);
    }else if(s->powered){
        const char *label=s->scanning?"Scanning…":"Scan";
        card_font(l,BT_SMALL);pango_layout_set_width(l,-1);pango_layout_set_text(l,label,-1);
        int text_width;pango_layout_get_pixel_size(l,&text_width,NULL);
        int width=MIN(w/2-30,text_width+36);
        if(!s->busy && !s->scanning)bt_hit_add(p,cr,W_SCAN,NULL,BT_EDGE,y-13,width,26);
        bt_label(cr,l,BT_ICON,"",BT_EDGE+14,y,22,s->scanning?BT_DIM:BT_BLUE,FALSE);
        bt_label(cr,l,BT_SMALL,label,BT_EDGE+26,y,width-32,BT_DIM,TRUE);
    }else bt_tool(p,cr,l,h,0,W_SETTINGS,NULL,"",BT_BLUE);
}
