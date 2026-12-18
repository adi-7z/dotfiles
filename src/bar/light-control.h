#pragma once
#include "light-ipc.h"
static double light_position(double raw) {
    return CLAMP((sqrt(MAX(0.,raw))-.1)/.9,0.,1.);
}
static double light_level(double fraction) {
    double level=.1+.9*CLAMP(fraction,0.,1.);
    return level*level;
}
static void request_light(double level,gboolean relative) {
    char arg[G_ASCII_DTOSTR_BUF_SIZE+2];
    g_ascii_dtostr(arg+(relative && level>=0),G_ASCII_DTOSTR_BUF_SIZE,level);
    if(relative && level>=0) arg[0]='+';
    if(light_send(arg)==0) return;
    char *path=g_build_filename(g_get_home_dir(),".local","libexec","smooth-backlight",NULL);
    char *argv[]={path,arg,NULL};
    g_spawn_async(NULL,argv,NULL,G_SPAWN_DEFAULT,NULL,NULL,NULL,NULL);
    g_free(path);
}
