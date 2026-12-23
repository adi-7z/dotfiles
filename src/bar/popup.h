/* Each GTK popup owns a separate Wayland surface. Match its blur mask to
 * the CSS edge, and keep the solid CSS background without the protocol. */
typedef struct {
    struct ext_background_effect_surface_v1 *effect;
    struct wl_compositor *compositor;
    int width,height,radius;
} PopupMask;

static void drop_popup(gpointer data) {
    PopupMask *mask=data;
    ext_background_effect_surface_v1_destroy(mask->effect);
    g_free(mask);
}

static void hide_popup(GtkWidget *w,gpointer unused G_GNUC_UNUSED) {
    g_object_set_data(G_OBJECT(w),"wb-popup-mask",NULL);
    gtk_style_context_remove_class(gtk_widget_get_style_context(w),"wb-glass");
}

static gboolean draw_popup(GtkWidget *w,cairo_t *cr G_GNUC_UNUSED,gpointer unused G_GNUC_UNUSED) {
    PopupMask *p=g_object_get_data(G_OBJECT(w),"wb-popup-mask");
    if(!p) return FALSE;
    int width=gtk_widget_get_allocated_width(w),height=gtk_widget_get_allocated_height(w);
    if(width==p->width && height==p->height) return FALSE;
    p->width=width; p->height=height;
    int r=MIN(p->radius,MIN(width,height)/2);
    struct wl_region *area=wl_compositor_create_region(p->compositor);
    if(height>2*r) wl_region_add(area,0,r,width,height-2*r);
    for(int y=0;y<r;y++) {
        double dy=r-y-.5;
        int inset=ceil(r-sqrt(r*r-dy*dy));
        if(width>2*inset) {
            wl_region_add(area,inset,y,width-2*inset,1);
            wl_region_add(area,inset,height-1-y,width-2*inset,1);
        }
    }
    ext_background_effect_surface_v1_set_blur_region(p->effect,area);
    wl_region_destroy(area);
    return FALSE;
}

static void menu_glass(GtkWidget *layer,CardBlur *blur,gboolean enabled){
    PopupMask *mask=g_object_get_data(G_OBJECT(layer),"wb-popup-mask");
    if(!enabled){
        if(mask){
            ext_background_effect_surface_v1_set_blur_region(mask->effect,NULL);
            mask->width=0;
        }
        return;
    }
    if(!mask){
        if(!blur->capable || !blur->manager)return;
        struct wl_surface *surface=gdk_wayland_window_get_wl_surface(gtk_widget_get_window(layer));
        if(!surface)return;
        mask=g_new0(PopupMask,1);
        mask->radius=10;
        mask->compositor=blur->compositor;
        mask->effect=ext_background_effect_manager_v1_get_background_effect(blur->manager,surface);
        g_object_set_data_full(G_OBJECT(layer),"wb-popup-mask",mask,drop_popup);
        g_signal_connect(layer,"unmap",G_CALLBACK(hide_popup),NULL);
    }
    draw_popup(layer,NULL,NULL);
}

// GtkButtons and scales have input-only windows. Never set the hand on
// a shared parent window, which also covers gaps and passive indicators.
static void hand_window(GdkWindow *win,GtkWidget *w,GdkCursor *hand) {
    gpointer owner=NULL;
    gdk_window_get_user_data(win,&owner);
    if(owner==w) gdk_window_set_cursor(win,hand);
}
static void hand_widget(GtkWidget *w,gpointer unused G_GNUC_UNUSED) {
    if(!gtk_widget_get_realized(w)) return;
    const char *name=gtk_widget_get_name(w);
    if(g_str_equal(name,"clock") || g_str_equal(name,"custom-bluetooth") ||
       g_str_equal(name,"custom-power") || g_str_equal(name,"battery") ||
       g_str_equal(name,"network") || g_str_equal(name,"power-profiles-daemon")) {
        w=gtk_widget_get_ancestor(w,GTK_TYPE_EVENT_BOX);
        if(!w) return;
    } else if(GTK_IS_EVENT_BOX(w)) {
        GtkWidget *parent=gtk_widget_get_parent(w);
        if(!parent || !g_str_equal(gtk_widget_get_name(parent),"tray")) return;
    } else if(!GTK_IS_BUTTON(w) && !GTK_IS_SCALE(w) &&
              !(GTK_IS_MENU_ITEM(w) && !GTK_IS_SEPARATOR_MENU_ITEM(w))) return;
    GdkWindow *win=gtk_widget_get_window(w);
    if(!win) return;
    GdkCursor *hand=NULL;
    if(gtk_widget_is_sensitive(w)){
        GdkDisplay *display=gtk_widget_get_display(w);
        hand=gdk_cursor_new_from_name(display,"pointer");
        if(!hand) hand=gdk_cursor_new_for_display(display,GDK_HAND2);
    }
    hand_window(win,w,hand);
    for(GList *l=gdk_window_peek_children(win);l;l=l->next)
        hand_window(l->data,w,hand);
    g_clear_object(&hand);
}
static void hand_tree(GtkWidget *w,gpointer data){
    hand_widget(w,data);
    if(GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w),hand_tree,data);
}

static gboolean popup_map(GSignalInvocationHint *hint G_GNUC_UNUSED,guint n G_GNUC_UNUSED,
                          const GValue *values,gpointer data) {
    GtkWidget *w=g_value_get_object(values);
    hand_widget(w,NULL);
    CardBlur *b=data;
    if(!GTK_IS_WINDOW(w) || gtk_window_get_window_type(GTK_WINDOW(w))!=GTK_WINDOW_POPUP) return TRUE;
    GtkWidget *child=gtk_bin_get_child(GTK_BIN(w));
    gboolean menu=GTK_IS_MENU(child);
    if(!menu && gtk_window_get_type_hint(GTK_WINDOW(w))!=GDK_WINDOW_TYPE_HINT_TOOLTIP) return TRUE;

    GtkStyleContext *ctx=gtk_widget_get_style_context(w);
    gtk_style_context_add_class(ctx,menu?"wb-menu":"wb-tip");
    // Avoid a rectangular flash when compositor blur outlives the menu.
    if(menu && b->tray && gtk_widget_get_mapped(b->tray) &&
       !gtk_menu_shell_get_parent_shell(GTK_MENU_SHELL(child))) {
        menu_begin(w,b);
        return TRUE;
    }
    if(!b->capable || !gtk_widget_get_window(w) || g_object_get_data(G_OBJECT(w),"wb-popup-mask")) {
        if(menu) menu_begin(w,b);
        return TRUE;
    }
    struct wl_surface *s=gdk_wayland_window_get_wl_surface(gtk_widget_get_window(w));
    if(!s) return TRUE;
    PopupMask *p=g_new0(PopupMask,1);
    p->radius=menu?10:7;
    p->effect=ext_background_effect_manager_v1_get_background_effect(b->manager,s);
    p->compositor=b->compositor;
    g_object_set_data_full(G_OBJECT(w),"wb-popup-mask",p,drop_popup);
    if(!g_object_get_data(G_OBJECT(w),"wb-popup-connected")) {
        g_signal_connect(w,"draw",G_CALLBACK(draw_popup),NULL);
        g_signal_connect(w,"unmap",G_CALLBACK(hide_popup),NULL);
        g_object_set_data(G_OBJECT(w),"wb-popup-connected",GINT_TO_POINTER(1));
    }
    gtk_style_context_add_class(ctx,"wb-glass");
    if(menu) menu_begin(w,b);
    return TRUE;
}

/* Let GTK measure a toggle gutter only if an item actually uses it. */
static gboolean trim_menu(GSignalInvocationHint *hint G_GNUC_UNUSED,guint n G_GNUC_UNUSED,
                          const GValue *values,gpointer data G_GNUC_UNUSED) {
    GtkWidget *shell=g_value_get_object(values);
    if(GTK_IS_MENU(shell) && gtk_menu_get_reserve_toggle_size(GTK_MENU(shell)))
        gtk_menu_set_reserve_toggle_size(GTK_MENU(shell),FALSE);
    return TRUE;
}
static gulong watch_menus(void) {
    gpointer klass=g_type_class_ref(GTK_TYPE_MENU_SHELL);
    guint signal=g_signal_lookup("insert",GTK_TYPE_MENU_SHELL);
    gulong hook=g_signal_add_emission_hook(signal,0,trim_menu,NULL,NULL);
    g_type_class_unref(klass);
    return hook;
}
