/* NetworkManager is subscribed only while the control is expanded. */
#include <NetworkManager.h>
enum { W_JOIN=200,W_SCAN,W_LEAVE,W_SUBMIT,W_SETTINGS,W_FIELD,W_NEW,W_PORTAL,W_SHOW,W_FORGET,W_DELETE,W_INFO };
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
    guint refresh,scan_timeout,sample,hide;
    NMAccessPoint *details;
    GSubprocess *probe;
    gint64 stamp;
    guint64 bytes[2];
    char rate[80],latency[32];
    gboolean revealed,forget;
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
static const char *wifi_security(WifiRow *r){
    guint f=nm_access_point_get_rsn_flags(r->ap);
    if(r->auth==WIFI_OPEN)return "Open";
    if(r->auth==WIFI_OWE)return "Enhanced Open";
    if(f&NM_802_11_AP_SEC_KEY_MGMT_EAP_SUITE_B_192)return "WPA3 Enterprise";
    if(f&NM_802_11_AP_SEC_KEY_MGMT_SAE)
        return f&NM_802_11_AP_SEC_KEY_MGMT_PSK?"WPA2 / WPA3":"WPA3 Personal";
    if(f&NM_802_11_AP_SEC_KEY_MGMT_802_1X)return "WPA2 Enterprise";
    if(f&NM_802_11_AP_SEC_KEY_MGMT_PSK)return "WPA2 Personal";
    if(nm_access_point_get_wpa_flags(r->ap))return r->auth==WIFI_PSK?"WPA Personal":"WPA Enterprise";
    return "Legacy / WEP";
}
static NMConnectivityState wifi_state(Wifi *s){
    NMDevice *dev=NM_DEVICE(s->device);
    NMConnectivityState v4=nm_device_get_connectivity(dev,AF_INET);
    NMConnectivityState v6=nm_device_get_connectivity(dev,AF_INET6);
    if(v4==NM_CONNECTIVITY_PORTAL || v6==NM_CONNECTIVITY_PORTAL)return NM_CONNECTIVITY_PORTAL;
    if(v4==NM_CONNECTIVITY_FULL || v6==NM_CONNECTIVITY_FULL)return NM_CONNECTIVITY_FULL;
    if(v4==NM_CONNECTIVITY_LIMITED || v6==NM_CONNECTIVITY_LIMITED)return NM_CONNECTIVITY_LIMITED;
    return nm_client_get_connectivity(s->client);
}
static const char *wifi_status(Wifi *s,WifiRow *r){
    if(!r->active)return r->profile?"Saved":"Available";
    switch(wifi_state(s)){
    case NM_CONNECTIVITY_PORTAL:return "Open Portal";
    case NM_CONNECTIVITY_NONE:case NM_CONNECTIVITY_LIMITED:return "No internet";
    case NM_CONNECTIVITY_FULL:return r->auth==WIFI_OPEN?"Open":"Secured";
    default:return "Connected";
    }
}
static gboolean wifi_hide(gpointer data){
    Wifi *s=data;
    if(s->hide)g_source_remove(s->hide);
    s->hide=0;
    if(s->revealed){
        s->revealed=FALSE;
        gtk_entry_set_text(GTK_ENTRY(s->entry),"");
        g_clear_pointer(&s->panel->frame,cairo_pattern_destroy);
        g_clear_pointer(&s->panel->outgoing,cairo_pattern_destroy);
        bt_animate(s->panel);
    }
    return G_SOURCE_REMOVE;
}
static void wifi_stop_rates(Wifi *s){
    if(s->sample)g_source_remove(s->sample);
    s->sample=0;s->stamp=0;s->rate[0]=0;
}
static void wifi_stop_details(Wifi *s){
    wifi_hide(s);
    s->latency[0]=0;
    s->forget=FALSE;
    g_clear_object(&s->probe);
    g_clear_object(&s->details);
}
static void wifi_pinged(GObject *o,GAsyncResult *res,gpointer data){
    Wifi *s=data;
    g_autofree char *out=NULL;
    gboolean ok=g_subprocess_communicate_utf8_finish(G_SUBPROCESS(o),res,&out,NULL,NULL);
    if(s->panel && s->probe==G_SUBPROCESS(o)){
        const char *ms=ok && out?strstr(out,"time="):NULL;
        if(ms)g_snprintf(s->latency,sizeof s->latency,"%.1f ms",g_ascii_strtod(ms+5,NULL));
        g_clear_object(&s->probe);bt_animate(s->panel);
    }
    wifi_unref(s);
}
static gboolean wifi_sample(gpointer data){
    Wifi *s=data;
    if(!s->panel || s->panel->closing)return G_SOURCE_CONTINUE;
    const char *iface=nm_device_get_iface(NM_DEVICE(s->device));
    if(!iface)return G_SOURCE_CONTINUE;
    gint64 now=g_get_monotonic_time();
    char speed[2][24];
    for(int i=0;i<2;i++){
        g_autofree char *path=g_build_filename("/sys/class/net",iface,"statistics",i?"tx_bytes":"rx_bytes",NULL);
        g_autofree char *raw=NULL;
        if(!g_file_get_contents(path,&raw,NULL,NULL))return G_SOURCE_CONTINUE;
        guint64 n=g_ascii_strtoull(raw,NULL,10);
        double rate=s->stamp && now>s->stamp && n>=s->bytes[i]?1000.*(n-s->bytes[i])/(now-s->stamp):0.;
        g_snprintf(speed[i],24,rate>=1000?"%.1f MB/s":"%.0f KB/s",rate>=1000?rate/1000:rate);
        s->bytes[i]=n;
    }
    if(s->stamp)g_snprintf(s->rate,sizeof s->rate,"↓ %s   ↑ %s",speed[0],speed[1]);
    s->stamp=now;
    bt_animate(s->panel);
    return G_SOURCE_CONTINUE;
}
static void wifi_details(Wifi *s,WifiRow *r){
    NMAccessPoint *ap=r && r->active && !s->password?r->ap:NULL;
    if(ap==s->details)return;
    wifi_stop_details(s);
    if(!ap)return;
    s->details=g_object_ref(ap);

    NMIPConfig *ip=nm_device_get_ip4_config(NM_DEVICE(s->device));
    const char *gateway=ip?nm_ip_config_get_gateway(ip):NULL;
    if(!gateway || !g_hostname_is_ip_address(gateway))return;
    g_autoptr(GSubprocessLauncher) launcher=g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE|G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    g_subprocess_launcher_setenv(launcher,"LC_ALL","C",TRUE);
    s->probe=g_subprocess_launcher_spawn(launcher,NULL,"ping","-n","-c","1","-W","1","-I",
        nm_device_get_iface(NM_DEVICE(s->device)),gateway,NULL);
    if(s->probe)g_subprocess_communicate_utf8_async(s->probe,NULL,s->cancel,wifi_pinged,wifi_ref(s));
}
static void wifi_back(Wifi *s){
    wifi_stop_details(s);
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
    WifiRow *detail=wifi_row(s,p->selected);
    wifi_details(s,detail);
    gboolean connected=s->powered && s->device &&
        nm_device_get_state(NM_DEVICE(s->device))==NM_DEVICE_STATE_ACTIVATED;
    if(!connected || (detail && (!detail->active || s->password))){
        wifi_stop_rates(s);
    }else if(!s->sample){
        wifi_sample(s);
        s->sample=g_timeout_add(1000,wifi_sample,s);
    }
    p->candidates=s->rows->len;
    p->rows=CLAMP(p->candidates,1,MIN(7,(p->layer.bottom-170)/BT_ROW));
    panel_resize(p,s->password?142:detail?(detail->active?186:128)+(s->revealed?46:0):!s->powered?75:30+BT_FOOT+p->rows*BT_ROW,s->powered);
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
                "notify::state","notify::ip4-connectivity","notify::ip6-connectivity","notify::available-connections",NULL};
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
            NMActiveConnection *ac=active?nm_device_get_active_connection(NM_DEVICE(dev)):NULL;
            if(ac && nm_active_connection_get_connection(ac)){
                r->profile=g_object_ref(NM_CONNECTION(nm_active_connection_get_connection(ac)));
                continue;
            }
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
                "notify::wireless-hardware-enabled","notify::connectivity","notify::connections",NULL};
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
    wifi_stop_rates(s);
    wifi_stop_details(s);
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
    case W_DELETE:ok=nm_remote_connection_delete_finish(NM_REMOTE_CONNECTION(obj),res,NULL);break;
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
            if(!ok)s->message=s->busy==W_DELETE?"Couldn’t forget network":s->busy==W_SCAN?"Scan unavailable. Try again shortly.":
                s->busy==BT_POWER?"Couldn’t change Wi-Fi power":
                s->busy==W_LEAVE?"Couldn’t disconnect":"Couldn’t connect. Try again.";
            if(s->busy==W_SCAN){
                if(ok && s->scanning)s->scan_timeout=g_timeout_add_seconds(10,wifi_scan_timeout,s);
                if(!ok)wifi_scan_end(s);
            }
            if(ok && s->busy==W_LEAVE)wifi_stop_details(s);
            if(ok && s->busy==W_DELETE)wifi_back(s);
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
static gboolean wifi_hide_timeout(gpointer data){
    Wifi *s=data;s->hide=0;wifi_hide(s);wifi_layout(s);return G_SOURCE_REMOVE;
}
static void wifi_secret(GObject *o,GAsyncResult *res,gpointer data){
    Wifi *s=data;
    g_autoptr(GVariant) settings=nm_remote_connection_get_secrets_finish(NM_REMOTE_CONNECTION(o),res,NULL);
    if(s->panel){
        s->busy=0;
        WifiRow *r=wifi_row(s,s->panel->selected);
        if(r && G_OBJECT(r->profile)==o && !s->panel->closing){
            g_autoptr(GVariant) sec=settings?g_variant_lookup_value(settings,NM_SETTING_WIRELESS_SECURITY_SETTING_NAME,G_VARIANT_TYPE_VARDICT):NULL;
            const char *psk=NULL;
            if(sec && g_variant_lookup(sec,"psk","&s",&psk)){
                gtk_entry_set_text(GTK_ENTRY(s->entry),psk);s->revealed=TRUE;
                s->hide=g_timeout_add_seconds(15,wifi_hide_timeout,s);
            }else s->message="Password unavailable";
        }
        wifi_layout(s);
    }
    wifi_unref(s);
}
static void wifi_portal(BtPanel *p){
    const char *uri=nm_client_connectivity_check_get_uri(p->wifi->client);
    if(!uri || !g_str_has_prefix(uri,"http://"))uri="http://neverssl.com/";
    g_app_info_launch_default_for_uri_async(uri,NULL,NULL,NULL,NULL);
    bt_move(p,TRUE);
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
        if(action==W_PORTAL && r->active && wifi_state(s)==NM_CONNECTIVITY_PORTAL){
            wifi_portal(p);return;
        }else if(action==W_SHOW && NM_IS_REMOTE_CONNECTION(r->profile)){
            s->forget=FALSE;
            if(s->revealed)wifi_hide(s);
            else{
                s->busy=W_SHOW;
                nm_remote_connection_get_secrets_async(NM_REMOTE_CONNECTION(r->profile),
                    NM_SETTING_WIRELESS_SECURITY_SETTING_NAME,s->cancel,wifi_secret,wifi_ref(s));
            }
        }else if(action==W_FORGET && r->profile){
            wifi_hide(s);s->forget=TRUE;
        }else if(action==W_DELETE && s->forget && NM_IS_REMOTE_CONNECTION(r->profile)){
            s->busy=W_DELETE;s->forget=FALSE;
            nm_remote_connection_delete_async(NM_REMOTE_CONNECTION(r->profile),s->cancel,wifi_done,wifi_ref(s));
        }else if(action==B_DETAILS || action==W_INFO){
            g_free(p->selected);p->selected=g_strdup(r->id);
        }else if(r->active && action==W_LEAVE){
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
    int w=p->layer.width,cx=BT_EDGE+WIFI_RADIUS;
    if(!detail && !p->wifi->busy){
        int action=r->active?(wifi_state(p->wifi)==NM_CONNECTIVITY_PORTAL?W_PORTAL:W_INFO):W_JOIN;
        bt_hit_add(p,cr,action,r->id,BT_EDGE,y-BT_ROW/2,w-36-BT_EDGE,BT_ROW);
        bt_hit_add(p,cr,B_DETAILS,r->id,w-35,y-16,30,32);
    }
    const char *icons[]={"󰤯","󰤟","󰤢","󰤥","󰤨"};
    bt_box(cr,cx-11,y-11,22,22,11,r->active?BT_ACTIVE:0x45475a);
    bt_label(cr,l,BT_ICON,icons[CLAMP((r->strength+12)/25,0,4)],cx,y,22,r->active?0x1e1e2e:BT_WHITE,FALSE);
    int right=w-(detail?16:44);
    if(!detail){
        panel_info(cr,w,y);
        if(r->active)bt_label(cr,l,BT_SMALL,wifi_status(p->wifi,r),right-30,y,75,BT_BLUE,FALSE);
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
            char signal[44];
            g_snprintf(signal,sizeof signal,"%u MHz  ·  %d%%",nm_access_point_get_frequency(r->ap),r->strength);
            const char *labels[]={"Security","Signal","Throughput","Router latency"};
            const char *values[]={wifi_security(r),signal,*s->rate?s->rate:"—",*s->latency?s->latency:"—"};
            for(int j=0;j<(r->active?4:2);j++){
                int line=49+23*j;
                bt_label(cr,l,BT_SMALL,labels[j],BT_INSET,line,95,BT_DIM,TRUE);
                card_font(l,BT_SMALL);pango_layout_set_width(l,-1);pango_layout_set_text(l,values[j],-1);
                int tw;pango_layout_get_pixel_size(l,&tw,NULL);tw=MIN(tw,w-118);
                bt_label(cr,l,BT_SMALL,values[j],w-BT_INSET-tw,line,tw+2,BT_WHITE,TRUE);
            }
            int info=r->active?141:85;
            gboolean portal=r->active && wifi_state(s)==NM_CONNECTIVITY_PORTAL;
            const char *hint=s->forget?"Forget this saved network?":status?status:wifi_status(s,r);
            if(!status && !s->forget){
                switch(p->hover_action){
                case W_JOIN:hint="Connect";break;
                case W_LEAVE:hint="Disconnect";break;
                case W_SHOW:hint=s->revealed?"Hide password":"Show password";break;
                case W_FORGET:hint="Forget network";break;
                }
                if(portal)bt_hit_add(p,cr,W_PORTAL,r->id,7,info-11,90,22);
            }
            bt_label(cr,l,BT_SMALL,hint,BT_INSET,info,w-26,s->forget||s->message?BT_PINK:portal?BT_BLUE:BT_DIM,TRUE);
            if(s->revealed){
                card_font(l,BT_SMALL);
                pango_layout_set_width(l,(w-26)*PANGO_SCALE);
                pango_layout_set_wrap(l,PANGO_WRAP_CHAR);
                pango_layout_set_ellipsize(l,PANGO_ELLIPSIZE_NONE);
                pango_layout_set_alignment(l,PANGO_ALIGN_LEFT);
                pango_layout_set_text(l,gtk_entry_get_text(GTK_ENTRY(s->entry)),-1);
                card_ink(cr,BT_WHITE);cairo_move_to(cr,BT_INSET,info+12);pango_cairo_show_layout(cr,l);
                pango_layout_set_text(l,"",0);
            }
        }
    }else if(!s->powered){
        bt_label(cr,l,BT_TEXT,status?status:!s->ready?"Loading networks…":!s->device?"Wi-Fi unavailable":
            !nm_client_wireless_hardware_get_enabled(s->client)?"Wi-Fi hardware disabled":"Wi-Fi is off",
            w/2,24,w-24,BT_DIM,FALSE);
    }else{
        if(s->sample && !status){
            bt_label(cr,l,BT_SMALL,*s->rate?s->rate:"↓ —   ↑ —",BT_INSET,17,w-110,BT_WHITE,TRUE);
            bt_label(cr,l,BT_SMALL,"Wi-Fi Networks",w-55,17,84,BT_DIM,FALSE);
        }else{
            bt_label(cr,l,BT_SMALL,status?status:"Wi-Fi Networks",BT_INSET,17,w-26,s->message?BT_PINK:BT_DIM,TRUE);
        }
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
        if(s->password || advanced || s->forget){
            int action=s->password?W_SUBMIT:s->forget?W_DELETE:W_SETTINGS;
            const char *label=s->password?"Join":s->forget?"Forget":"Settings";
            if(!s->busy)bt_hit_add(p,cr,action,r->id,31,y-13,76,26);
            bt_label(cr,l,BT_TEXT,label,69,y,72,s->busy?BT_DIM:s->forget?BT_PINK:BT_BLUE,FALSE);
            if(s->password)bt_hit_add(p,cr,W_FIELD,NULL,8,65,w-16,34);
        }else{
            gboolean saved=NM_IS_REMOTE_CONNECTION(r->profile);
            gboolean show=saved && (r->auth==WIFI_PSK || r->auth==WIFI_SAE);
            bt_tool(p,cr,l,h,1,s->busy?0:r->active?W_LEAVE:W_JOIN,r->id,r->active?"":"",s->busy?BT_DIM:BT_BLUE);
            if(show)bt_tool(p,cr,l,h,2,s->busy?0:W_SHOW,r->id,s->revealed?"":"",BT_BLUE);
            if(saved)bt_tool(p,cr,l,h,show?3:2,s->busy?0:W_FORGET,r->id,"",BT_PINK);
        }
    }else if(s->powered){
        if(!s->busy && !s->scanning)bt_hit_add(p,cr,W_SCAN,NULL,1,y-13,26,26);
        bt_label(cr,l,"JetBrainsMonoNL Nerd Font Propo 14px","󰑓",14,y,22,s->scanning?BT_DIM:BT_BLUE,FALSE);
    }else bt_tool(p,cr,l,h,0,W_SETTINGS,NULL,"",BT_BLUE);
}
