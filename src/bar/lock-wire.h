#pragma once
#include <stdint.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct lock_view {
    int32_t screen, clock_x, clock_width, left, width, playing, enabled;
    char title[1024];
    uint32_t art[40*40];
};
static int lock_address(struct sockaddr_un *a) {
    const char *dir=getenv("XDG_RUNTIME_DIR");
    if(!dir || *dir!='/') return 0;
    a->sun_family=AF_UNIX;
    int len=snprintf(a->sun_path,sizeof a->sun_path,"%s/waybar-lock-v1.sock",dir);
    return len>0 && (size_t)len<sizeof a->sun_path;
}
