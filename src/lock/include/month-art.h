static void card_ink(cairo_t *cr,unsigned rgb) {
    cairo_set_source_rgb(cr,(rgb>>16)/255.,((rgb>>8)&255)/255.,(rgb&255)/255.);
}
static void card_text(cairo_t *cr,PangoLayout *l,const char *text,double x,double y,
                      unsigned ink,gboolean left) {
    pango_layout_set_text(l,text,-1);
    PangoRectangle box;
    pango_layout_get_pixel_extents(l,&box,NULL);
    card_ink(cr,ink);
    cairo_move_to(cr,round(x-box.x-(left?0:box.width*.5)),round(y-box.y-box.height*.5));
    pango_cairo_show_layout(cr,l);
}
static void card_font(PangoLayout *l,const char *desc) {
    PangoFontDescription *font=pango_font_description_from_string(desc);
    pango_layout_set_font_description(l,font);
    pango_font_description_free(font);
}
static void paint_month(cairo_t *cr,GDateTime *now,int selected) {
    int y=g_date_time_get_year(now),m=g_date_time_get_month(now),d=g_date_time_get_day_of_month(now);
    int current=y*12+m-1;
    if(selected<0) selected=current;
    y=selected/12; m=selected%12+1;
    GDateTime *start=g_date_time_new_local(y,m,1,12,0,0);
    int first=g_date_time_get_day_of_week(start)%7;
    if(selected!=current) d=0;
    int days=g_date_get_days_in_month(m,y);
    int rows=(first+days+6)/7;
    PangoLayout *l=pango_cairo_create_layout(cr);
    char *month=g_date_time_format(start,"%B"),*year=g_date_time_format(start,"%Y");
    card_font(l,"SF Pro Display Bold 19px");
    card_text(cr,l,month,13,19,0xcba6f7,TRUE);
    card_font(l,"SF Pro Text Semibold 12px");
    card_text(cr,l,year,167,20,0xa6adc8,FALSE);
    g_free(month);g_free(year);g_date_time_unref(start);
    card_font(l,"SF Pro Text Bold 10px");
    const char *week[]={"S","M","T","W","T","F","S"};
    for(int col=0;col<7;col++) card_text(cr,l,week[col],21+26*col,42,0x9399b2,FALSE);
    card_font(l,"SF Pro Text Semibold 12px");
    double step=MIN(26.,112./rows);
    for(int i=1;i<=days;i++) {
        int pos=first+i-1,col=pos%7;
        double x=21+26*col,cy=round(109+step*(pos/7+.5-rows*.5));
        char day[4];g_snprintf(day,sizeof day,"%d",i);
        if(i==d) {
            card_ink(cr,0x89b4fa);
            cairo_arc(cr,x,cy,MIN(10.,step*.48),0,2*G_PI);
            cairo_fill(cr);
        }
        /* Use actual outline bounds, independent of font bearings or pixel rounding. */
        pango_layout_set_text(l,day,-1);
        cairo_new_path(cr);
        cairo_move_to(cr,0,0);
        pango_cairo_layout_path(cr,l);
        double x1,y1,x2,y2;
        cairo_fill_extents(cr,&x1,&y1,&x2,&y2);
        cairo_path_t *glyph=cairo_copy_path(cr);
        cairo_new_path(cr);
        cairo_save(cr);
        cairo_translate(cr,x-(x1+x2)*.5,cy-(y1+y2)*.5);
        cairo_append_path(cr,glyph);
        cairo_path_destroy(glyph);
        card_ink(cr,i==d?0x1e1e2e:col==0||col==6?0xb4befe:0xcdd6f4);
        cairo_fill(cr);
        cairo_restore(cr);
    }
    g_object_unref(l);
}
static int this_month(void) {
    GDateTime *now=g_date_time_new_now_local();
    int result=g_date_time_get_year(now)*12+g_date_time_get_month(now)-1;
    g_date_time_unref(now);
    return result;
}
