/* One private BlueZ connection per open panel. Closing it drops only our
 * discovery lease and pairing agent, even if StartDiscovery is in flight. */
#define BT_BLUEZ "org.bluez"
#define BT_ADAPTER "org.bluez.Adapter1"
#define BT_DEVICE "org.bluez.Device1"
#define BT_AGENT "/org/waybar/BluetoothAgent"
#define BT_MANAGER "org.bluez.AgentManager1"
typedef struct {
    char *path,*name,*address;
    const char *glyph;
    gboolean connected,paired,trusted;
    int battery;
    gint64 change,charge_at;
    double previous;
} BtDevice;
typedef struct BtPanel BtPanel;
typedef enum {BT_NONE,BT_POWER,BT_SCAN,BT_STOP,BT_CONNECT,BT_DISCONNECT,
    BT_TRUST,BT_FORGET,BT_REGISTER,BT_PAIR,BT_CANCEL,BT_DEFAULT,BT_LINK} BtJob;
typedef struct {
    int refs;
    BtPanel *ui;
    GDBusConnection *bus;
    GDBusObjectManager *objects;
    GDBusMethodInvocation *question;
    GPtrArray *devices;
    GCancellable *cancel;
    char *adapter,*target,*error,*prompt,*code;
    char pin[17];
    guint registration,update;
    BtJob job,after_register;
    gboolean link_done;
    gboolean powered,scanning,agent,ready,aborted;
} BtSession;
static void bt_changed(BtPanel *);
static void bt_call(BtSession *,BtJob,const char *);
static void bt_free_device(gpointer data){
    BtDevice *d=data;
    g_free(d->path);g_free(d->name);g_free(d->address);g_free(d);
}
static BtSession *bt_ref(BtSession *b){b->refs++;return b;}
static void bt_unref(BtSession *b){
    if(--b->refs)return;
    g_clear_object(&b->cancel);g_clear_object(&b->objects);g_clear_object(&b->bus);
    g_ptr_array_unref(b->devices);
    g_free(b->adapter);g_free(b->error);g_free(b->target);
    g_free(b->prompt);g_free(b->code);g_free(b);
}
static void bt_error(BtSession *b,const char *message){
    g_free(b->error);b->error=g_strdup(message);
}
static BtDevice *bt_device(BtSession *b,const char *path){
    for(guint i=0;i<b->devices->len;i++){
        BtDevice *d=b->devices->pdata[i];
        if(!g_strcmp0(path,d->path))return d;
    }
    return NULL;
}
static gboolean bt_bool(GDBusProxy *p,const char *key){
    g_autoptr(GVariant) v=g_dbus_proxy_get_cached_property(p,key);
    return v && g_variant_get_boolean(v);
}
static char *bt_str(GDBusProxy *p,const char *key){
    g_autoptr(GVariant) v=g_dbus_proxy_get_cached_property(p,key);
    return v?g_variant_dup_string(v,NULL):NULL;
}
static const char *bt_glyph(const char *name,const char *icon){
    g_autofree char *lower=g_utf8_strdown(name,-1);
    if(strstr(lower,"buds")||strstr(lower,"enco")||strstr(lower,"airpods")||
       strstr(lower,"in-ear")||strstr(lower,"earbud"))return "󱡏";
    if(!icon)return "";
    if(strstr(icon,"headphones"))return "";
    if(strstr(icon,"headset"))return "󰋎";
    if(strstr(icon,"audio"))return "󰓃";
    if(strstr(icon,"mouse"))return "󰍽";
    if(strstr(icon,"keyboard"))return "󰌌";
    if(strstr(icon,"gaming"))return "󰊴";
    if(strstr(icon,"phone"))return "󰏲";
    return "";
}
static gint bt_sort(gconstpointer a,gconstpointer b){
    const BtDevice *x=*(BtDevice *const *)a,*y=*(BtDevice *const *)b;
    if(x->connected!=y->connected)return y->connected-x->connected;
    if(x->paired!=y->paired)return y->paired-x->paired;
    int cmp=g_utf8_collate(x->name,y->name);
    return cmp?cmp:strcmp(x->path,y->path);
}
static gboolean bt_refresh(gpointer data){
    BtSession *b=data;b->update=0;
    if(!b->ui)return G_SOURCE_REMOVE;
    GList *list=g_dbus_object_manager_get_objects(b->objects);
    GPtrArray *updated=g_ptr_array_new_with_free_func(bt_free_device);
    char *adapter=NULL;gboolean powered=FALSE;
    for(GList *l=list;l;l=l->next){
        g_autoptr(GDBusInterface) a=g_dbus_object_get_interface(l->data,BT_ADAPTER);
        if(!a)continue;
        const char *path=g_dbus_object_get_object_path(l->data);
        gboolean on=bt_bool(G_DBUS_PROXY(a),"Powered");
        if(!adapter || (on && !powered) || (on==powered && strcmp(path,adapter)<0)){
            g_free(adapter);adapter=g_strdup(path);powered=on;
        }
    }
    if(!powered||g_strcmp0(b->adapter,adapter))b->scanning=FALSE;
    g_free(b->adapter);b->adapter=adapter;b->powered=powered;
    for(GList *l=list;l && adapter;l=l->next){
        g_autoptr(GDBusInterface) iface=g_dbus_object_get_interface(l->data,BT_DEVICE);
        if(!iface)continue;
        GDBusProxy *proxy=G_DBUS_PROXY(iface);
        g_autofree char *parent=bt_str(proxy,"Adapter");
        if(g_strcmp0(parent,adapter))continue;
        BtDevice *d=g_new0(BtDevice,1);
        d->path=g_strdup(g_dbus_object_get_object_path(l->data));
        d->address=bt_str(proxy,"Address");
        d->name=bt_str(proxy,"Alias");
        if(!d->name)d->name=bt_str(proxy,"Name");
        if(!d->name)d->name=g_strdup(d->address?d->address:"Bluetooth device");
        d->connected=bt_bool(proxy,"Connected");d->paired=bt_bool(proxy,"Paired");
        d->trusted=bt_bool(proxy,"Trusted");d->battery=-1;
        g_autofree char *icon=bt_str(proxy,"Icon");
        d->glyph=bt_glyph(d->name,icon);
        g_autoptr(GDBusInterface) bat=g_dbus_object_get_interface(l->data,"org.bluez.Battery1");
        if(bat){
            g_autoptr(GVariant) v=g_dbus_proxy_get_cached_property(G_DBUS_PROXY(bat),"Percentage");
            if(v && g_variant_get_byte(v)<=100)d->battery=g_variant_get_byte(v);
        }
        BtDevice *old=bt_device(b,d->path);
        if(old){
            d->change=old->connected==d->connected?old->change:g_get_monotonic_time();
            d->previous=old->previous;d->charge_at=old->charge_at;
            if(d->battery!=old->battery && d->battery>=0){
                d->previous=MAX(0,old->battery);
                d->charge_at=g_get_monotonic_time();
            }
        }
        g_ptr_array_add(updated,d);
    }
    g_list_free_full(list,g_object_unref);
    g_ptr_array_unref(b->devices);b->devices=updated;
    g_ptr_array_sort(b->devices,bt_sort);
    bt_changed(b->ui);
    return G_SOURCE_REMOVE;
}
static void bt_queue(BtSession *b){
    if(b->ui&&!b->update)b->update=g_timeout_add(65,bt_refresh,b);
}
static void bt_props(GDBusObjectManagerClient *mgr,GDBusObjectProxy *object,GDBusProxy *p,
        GVariant *changes,const char *const *invalid,BtSession *b){
    (void)mgr;(void)object;(void)p;
    if(invalid && *invalid){bt_queue(b);return;}
    GVariantIter it;const char *key;
    g_variant_iter_init(&it,changes);
    while(g_variant_iter_next(&it,"{&sv}",&key,NULL)){
        if(strcmp(key,"RSSI") && strcmp(key,"ManufacturerData") && strcmp(key,"ServiceData")){
            bt_queue(b);break;
        }
    }
}
// Connect can trigger authentication on the default agent. Give the
// previous desktop agent control back as soon as this transaction finishes.
static void bt_drop_agent(BtSession *b){
    if(!b->agent)return;
    b->agent=FALSE;
    g_dbus_connection_call(b->bus,BT_BLUEZ,"/org/bluez",BT_MANAGER,"UnregisterAgent",
        g_variant_new("(o)",BT_AGENT),NULL,G_DBUS_CALL_FLAGS_NONE,3000,NULL,NULL,NULL);
}
static void bt_clear_prompt(BtSession *b){
    if(b->link_done){
        b->link_done=FALSE;b->job=BT_NONE;bt_drop_agent(b);
    }
    if(b->question)g_dbus_method_invocation_return_dbus_error(b->question,
        "org.bluez.Error.Rejected","Pairing dismissed");
    b->question=NULL;
    g_clear_pointer(&b->prompt,g_free);g_clear_pointer(&b->code,g_free);
    memset(b->pin,0,sizeof b->pin);
}
static void bt_answer(BtSession *b){
    if(!b->question)return;
    const char *method=g_dbus_method_invocation_get_method_name(b->question);
    GVariant *result=NULL;
    if(!strcmp(method,"RequestPinCode")){
        if(!*b->pin)return;
        result=g_variant_new("(s)",b->pin);
    }else if(!strcmp(method,"RequestPasskey")){
        if(!*b->pin)return;
        result=g_variant_new("(u)",(guint32)g_ascii_strtoull(b->pin,NULL,10));
    }
    g_dbus_method_invocation_return_value(b->question,result);b->question=NULL;
    bt_clear_prompt(b);bt_changed(b->ui);
}
static void bt_agent_method(GDBusConnection *bus,const char *sender,const char *path,
        const char *iface,const char *method,GVariant *args,GDBusMethodInvocation *inv,gpointer data){
    (void)bus;(void)path;(void)iface;
    BtSession *b=data;
    g_autofree char *owner=g_dbus_object_manager_client_get_name_owner(G_DBUS_OBJECT_MANAGER_CLIENT(b->objects));
    if(!b->ui || g_strcmp0(sender,owner)){
        g_dbus_method_invocation_return_dbus_error(inv,"org.bluez.Error.Rejected","Unavailable");return;
    }
    if(!strcmp(method,"Cancel") || !strcmp(method,"Release")){
        if(!strcmp(method,"Release"))b->agent=FALSE;
        bt_clear_prompt(b);g_dbus_method_invocation_return_value(inv,NULL);
        bt_changed(b->ui);return;
    }
    const char *device;
    g_variant_get_child(args,0,"&o",&device);
    if(b->aborted || (b->job!=BT_PAIR && b->job!=BT_CONNECT)||g_strcmp0(device,b->target)||b->question){
        g_dbus_method_invocation_return_dbus_error(inv,"org.bluez.Error.Rejected","Unexpected device");return;
    }
    bt_clear_prompt(b);
    gboolean display=g_str_has_prefix(method,"Display");
    if(!strcmp(method,"RequestPasskey"))b->prompt=g_strdup("Enter passkey");
    else if(!strcmp(method,"RequestPinCode"))b->prompt=g_strdup("Enter PIN");
    else if(!strcmp(method,"DisplayPinCode")){
        b->prompt=g_strdup("Type on the device");g_variant_get_child(args,1,"s",&b->code);
    }else if(!strcmp(method,"RequestConfirmation") || !strcmp(method,"DisplayPasskey")){
        guint key;g_variant_get_child(args,1,"u",&key);
        b->prompt=g_strdup(display?"Type on the device":"Do the codes match?");
        b->code=g_strdup_printf("%06u",key);
    }else b->prompt=g_strdup(!strcmp(method,"AuthorizeService")?"Allow device service?":"Allow pairing?");
    if(display)g_dbus_method_invocation_return_value(inv,NULL);
    else b->question=inv;
    bt_changed(b->ui);
}
/* Agent1 methods follow the bundled bm-sidebar pairing contract. */
static const char *bt_agent_xml =
  "<node>\n"
  "  <interface name=\"org.bluez.Agent1\">\n"
  "    <method name=\"Release\"/>\n"
  "    <method name=\"RequestPinCode\">\n"
  "      <arg name=\"device\" type=\"o\" direction=\"in\"/>\n"
  "      <arg name=\"pincode\" type=\"s\" direction=\"out\"/>\n"
  "    </method>\n"
  "    <method name=\"DisplayPinCode\">\n"
  "      <arg name=\"device\" type=\"o\" direction=\"in\"/>\n"
  "      <arg name=\"pincode\" type=\"s\" direction=\"in\"/>\n"
  "    </method>\n"
  "    <method name=\"RequestPasskey\">\n"
  "      <arg name=\"device\" type=\"o\" direction=\"in\"/>\n"
  "      <arg name=\"passkey\" type=\"u\" direction=\"out\"/>\n"
  "    </method>\n"
  "    <method name=\"DisplayPasskey\">\n"
  "      <arg name=\"device\" type=\"o\" direction=\"in\"/>\n"
  "      <arg name=\"passkey\" type=\"u\" direction=\"in\"/>\n"
  "      <arg name=\"entered\" type=\"q\" direction=\"in\"/>\n"
  "    </method>\n"
  "    <method name=\"RequestConfirmation\">\n"
  "      <arg name=\"device\" type=\"o\" direction=\"in\"/>\n"
  "      <arg name=\"passkey\" type=\"u\" direction=\"in\"/>\n"
  "    </method>\n"
  "    <method name=\"RequestAuthorization\">\n"
  "      <arg name=\"device\" type=\"o\" direction=\"in\"/>\n"
  "    </method>\n"
  "    <method name=\"AuthorizeService\">\n"
  "      <arg name=\"device\" type=\"o\" direction=\"in\"/>\n"
  "      <arg name=\"uuid\" type=\"s\" direction=\"in\"/>\n"
  "    </method>\n"
  "    <method name=\"Cancel\"/>\n"
  "  </interface>\n"
  "</node>\n";
static void bt_done(GObject *source,GAsyncResult *res,gpointer data){
    BtSession *b=data;
    g_autoptr(GError) err=NULL;
    g_autoptr(GVariant) reply=g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),res,&err);
    if(b->ui){
        BtJob job=b->job;b->job=BT_NONE;
        // A profile can connect before authentication has finished.
        if(job==BT_CONNECT && reply && b->question && !b->aborted){
            b->job=BT_CONNECT;b->link_done=TRUE;
            bt_queue(b);bt_unref(b);return;
        }
        bt_clear_prompt(b);
        if(b->aborted){
            if(reply && job==BT_REGISTER)b->agent=TRUE;
            b->aborted=FALSE;
        }else if(job==BT_DEFAULT || (job==BT_REGISTER && !reply && b->after_register==BT_CONNECT)){
            // If policy denies agent selection, keep ordinary Connect working.
            bt_call(b,BT_LINK,b->target);
        }else if(!reply){
            const char *msg="Bluetooth action failed";
            if(job==BT_PAIR)msg="Pairing failed or cancelled";
            if(job==BT_CONNECT)msg="Couldn’t connect. Try again.";
            if(job==BT_SCAN)msg="Couldn’t start discovery";
            if(job==BT_POWER)msg="Check Bluetooth or airplane mode";
            if(job==BT_REGISTER)msg="Pairing agent unavailable";
            bt_error(b,msg);
        }else if(job==BT_REGISTER){
            b->agent=TRUE;
            bt_call(b,b->after_register,b->target);
        }else if(job==BT_PAIR){
            BtDevice *d=bt_device(b,b->target);
            if(!d || !d->connected)bt_call(b,BT_CONNECT,b->target);
        }else if(job==BT_SCAN)b->scanning=TRUE;
        else if(job==BT_STOP)b->scanning=FALSE;
        if(!b->job)bt_drop_agent(b);
        bt_queue(b);bt_changed(b->ui);
    }
    bt_unref(b);
}
static void bt_reject(BtSession *b){
    if(b->job==BT_REGISTER || b->job==BT_DEFAULT || b->job==BT_PAIR || b->job==BT_CONNECT)b->aborted=TRUE;
    bt_clear_prompt(b);
    if(b->job==BT_PAIR && b->target)
        g_dbus_connection_call(b->bus,BT_BLUEZ,b->target,BT_DEVICE,"CancelPairing",NULL,NULL,
            G_DBUS_CALL_FLAGS_NONE,3000,NULL,NULL,NULL);
}
static void bt_call(BtSession *b,BtJob job,const char *device){
    if(!b->bus||!b->adapter||!b->ui)return;
    if(job==BT_CANCEL){bt_reject(b);bt_changed(b->ui);return;}
    if(b->job)return;
    b->aborted=FALSE;
    bt_error(b,NULL);
    if(device!=b->target){g_free(b->target);b->target=g_strdup(device);}
    BtDevice *d=bt_device(b,device);
    const char *path=device?device:b->adapter,*iface=device?BT_DEVICE:BT_ADAPTER,*method=NULL;
    GVariant *args=NULL;
    if((job==BT_PAIR || job==BT_CONNECT) && !b->agent){
        b->after_register=job;job=BT_REGISTER;
    }else if(job==BT_CONNECT)job=BT_DEFAULT;
    switch(job){
    case BT_SCAN:method="StartDiscovery";break;
    case BT_STOP:method="StopDiscovery";break;
    case BT_POWER:case BT_TRUST:
        if(job==BT_TRUST && !d)return;
        method="Set";args=g_variant_new("(ssv)",iface,d?"Trusted":"Powered",
            g_variant_new_boolean(d?!d->trusted:!b->powered));
        iface="org.freedesktop.DBus.Properties";break;
    case BT_REGISTER:{
        if(!b->registration){
            static const GDBusInterfaceVTable vtable={.method_call=bt_agent_method};
            g_autoptr(GDBusNodeInfo) node=g_dbus_node_info_new_for_xml(bt_agent_xml,NULL);
            if(node)b->registration=g_dbus_connection_register_object(b->bus,BT_AGENT,node->interfaces[0],
                &vtable,b,NULL,NULL);
        }
        if(!b->registration){bt_error(b,"Pairing unavailable");bt_changed(b->ui);return;}
        path="/org/bluez";iface=BT_MANAGER;method="RegisterAgent";
        args=g_variant_new("(os)",BT_AGENT,"KeyboardDisplay");break;
    }
    case BT_PAIR:method="Pair";break;
    case BT_DEFAULT:
        path="/org/bluez";iface=BT_MANAGER;method="RequestDefaultAgent";
        args=g_variant_new("(o)",BT_AGENT);break;
    case BT_LINK:job=BT_CONNECT;method="Connect";break;
    case BT_DISCONNECT:method="Disconnect";break;
    case BT_FORGET:
        path=b->adapter;iface=BT_ADAPTER;method="RemoveDevice";args=g_variant_new("(o)",device);break;
    default:return;
    }
    b->job=job;
    g_dbus_connection_call(b->bus,BT_BLUEZ,path,iface,method,args,NULL,G_DBUS_CALL_FLAGS_NONE,
        (job==BT_PAIR || job==BT_CONNECT)?90000:25000,b->cancel,bt_done,bt_ref(b));
    bt_changed(b->ui);
}
static void bt_objects_ready(GObject *src,GAsyncResult *res,gpointer data){
    (void)src;
    BtSession *b=data;
    b->objects=g_dbus_object_manager_client_new_finish(res,NULL);
    if(b->ui){
        b->ready=TRUE;
        if(b->objects){
            g_signal_connect(b->objects,"interface-proxy-properties-changed",G_CALLBACK(bt_props),b);
            const char *events[]={"object-added","object-removed","interface-added","interface-removed",NULL};
            for(int i=0;events[i];i++)g_signal_connect_swapped(b->objects,events[i],G_CALLBACK(bt_queue),b);
            bt_refresh(b);
        }else bt_changed(b->ui);
    }
    bt_unref(b);
}
static void bt_bus_ready(GObject *src,GAsyncResult *res,gpointer data){
    (void)src;
    BtSession *b=data;
    b->bus=g_dbus_connection_new_for_address_finish(res,NULL);
    if(b->bus)g_dbus_connection_set_exit_on_close(b->bus,FALSE);
    if(b->ui && b->bus){
        g_dbus_object_manager_client_new(b->bus,G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START,
            BT_BLUEZ,"/",NULL,NULL,NULL,b->cancel,bt_objects_ready,bt_ref(b));
    }else if(b->ui){b->ready=TRUE;bt_changed(b->ui);}
    bt_unref(b);
}
static BtSession *bt_session(BtPanel *ui){
    BtSession *b=g_new0(BtSession,1);
    b->refs=1;b->ui=ui;b->cancel=g_cancellable_new();
    b->devices=g_ptr_array_new_with_free_func(bt_free_device);
    g_autofree char *addr=g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM,NULL,NULL);
    if(addr)g_dbus_connection_new_for_address(addr,G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT|
        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,NULL,b->cancel,bt_bus_ready,bt_ref(b));
    else b->ready=TRUE;
    return b;
}
static void bt_end(BtSession *b){
    b->ui=NULL;
    if(b->update)g_source_remove(b->update);
    if(b->objects)g_signal_handlers_disconnect_by_data(b->objects,b);
    bt_reject(b);
    bt_drop_agent(b);
    if(b->registration)g_dbus_connection_unregister_object(b->bus,b->registration);
    if(b->scanning && b->adapter)
        g_dbus_connection_call(b->bus,BT_BLUEZ,b->adapter,BT_ADAPTER,"StopDiscovery",NULL,NULL,
            G_DBUS_CALL_FLAGS_NONE,3000,NULL,NULL,NULL);
    g_cancellable_cancel(b->cancel);
    if(b->bus)g_dbus_connection_close(b->bus,NULL,NULL,NULL);
    bt_unref(b);
}
