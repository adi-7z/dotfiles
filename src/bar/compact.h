/* Only the main surface reserves space. Paint one input-transparent strip
 * underneath all three independent surfaces, including the gaps. */
static gboolean compact_draw(GtkWidget *w G_GNUC_UNUSED,cairo_t *cr,gpointer unused G_GNUC_UNUSED) {
    cairo_set_operator(cr,CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr,30./255,30./255,46./255,0.18);
    cairo_paint(cr);
    return TRUE;
}
static void compact_sync(Music *m) {
    char *contents=NULL;
    g_file_load_contents(m->mode,NULL,&contents,NULL,NULL,NULL);
    gboolean on=contents && g_str_has_prefix(contents,"include \"compact.kdl\"");
    g_free(contents);
    int margin=on?0:m->bottom_margin;
    if(on==!!m->strip && gtk_layer_get_margin(GTK_WINDOW(m->bar),BOTTOM)==margin)return;
    GtkWindow *bar=GTK_WINDOW(m->bar);
    if(m->calendar.outside) month_close(&m->calendar);
    gtk_layer_set_margin(bar,BOTTOM,margin);
    place_clock(m);
    gtk_layer_set_margin(GTK_WINDOW(m->window),BOTTOM,margin);
    if(m->tray_window) gtk_layer_set_margin(GTK_WINDOW(m->tray_window),BOTTOM,margin);
    if(!on) {
        if(m->strip)gtk_widget_destroy(m->strip);
        m->strip=NULL;
        return;
    }
    m->strip=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *win=GTK_WINDOW(m->strip);
    gtk_layer_init_for_window(win);
    gtk_layer_set_namespace(win,"compact-strip");
    gtk_layer_set_monitor(win,gtk_layer_get_monitor(bar));
    gtk_layer_set_layer(win,GTK_LAYER_SHELL_LAYER_BOTTOM);
    gtk_layer_set_exclusive_zone(win,-1);
    gtk_layer_set_keyboard_mode(win,GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_anchor(win,LEFT,TRUE);
    gtk_layer_set_anchor(win,RIGHT,TRUE);
    gtk_layer_set_anchor(win,BOTTOM,TRUE);
    gtk_widget_set_size_request(m->strip,-1,m->strip_height);
    gtk_widget_set_visual(m->strip,gdk_screen_get_rgba_visual(gtk_widget_get_screen(m->strip)));
    gtk_widget_set_app_paintable(m->strip,TRUE);
    cairo_region_t *empty=cairo_region_create();
    gtk_widget_input_shape_combine_region(m->strip,empty);
    cairo_region_destroy(empty);
    g_signal_connect(m->strip,"draw",G_CALLBACK(compact_draw),NULL);
    gtk_widget_show(m->strip);
}
static void gap_sync(Music *m) {
    g_autofree char *path=g_build_filename(g_get_user_config_dir(),"niri","config.kdl",NULL);
    g_autofree char *contents=NULL;
    if(!g_file_get_contents(path,&contents,NULL,NULL))return;
    g_autoptr(GRegex) pattern=g_regex_new("^[ \t]*gaps[ \t]+([0-9]+)",G_REGEX_MULTILINE,0,NULL);
    g_autoptr(GMatchInfo) match=NULL;
    if(!g_regex_match(pattern,contents,0,&match))return;
    g_autofree char *value=g_match_info_fetch(match,1);
    int gap=MIN(100,g_ascii_strtoull(value,NULL,10));
    if(gap==m->bottom_margin)return;
    m->bottom_margin=gap;
    compact_sync(m);
    if(m->shifted)position(m,m->motion_width);
    fit_bar(m);
}
static void compact_start(Music *m) {
    m->bottom_margin=gtk_layer_get_margin(GTK_WINDOW(m->bar),BOTTOM);
    m->strip_height=gtk_widget_get_allocated_height(m->bar);
    char *path=g_build_filename(g_get_user_config_dir(),"niri","mode.kdl",NULL);
    m->mode=g_file_new_for_path(path);
    g_free(path);
    m->mode_watch=g_file_monitor_file(m->mode,G_FILE_MONITOR_NONE,NULL,NULL);
    if(m->mode_watch) g_signal_connect_swapped(m->mode_watch,"changed",G_CALLBACK(compact_sync),m);
    compact_sync(m);
    g_autoptr(GFile) parent=g_file_get_parent(m->mode);
    g_autoptr(GFile) config=g_file_get_child(parent,"config.kdl");
    m->gap_watch=g_file_monitor_file(config,G_FILE_MONITOR_NONE,NULL,NULL);
    if(m->gap_watch)g_signal_connect_swapped(m->gap_watch,"changed",G_CALLBACK(gap_sync),m);
    gap_sync(m);
}
static void compact_clear(Music *m) {
    if(m->gap_watch){
        g_file_monitor_cancel(m->gap_watch);
        g_clear_object(&m->gap_watch);
    }
    if(m->mode_watch) {
        g_signal_handlers_disconnect_by_data(m->mode_watch,m);
        g_file_monitor_cancel(m->mode_watch);
        g_clear_object(&m->mode_watch);
    }
    g_clear_object(&m->mode);
    if(m->strip) gtk_widget_destroy(m->strip);
}
