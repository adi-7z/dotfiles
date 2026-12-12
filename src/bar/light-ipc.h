#pragma once
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int light_address(struct sockaddr_un *addr) {
    const char *dir=getenv("XDG_RUNTIME_DIR");
    if(!dir || *dir!='/') return -1;
    memset(addr,0,sizeof(*addr));
    addr->sun_family=AF_UNIX;
    int n=snprintf(addr->sun_path,sizeof(addr->sun_path),"%s/niri-backlight.sock",dir);
    return n>0 && (size_t)n<sizeof(addr->sun_path) ? 0:-1;
}
static int light_send(const char *command) {
    struct sockaddr_un addr;
    if(light_address(&addr)<0) return -1;
    int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    if(fd<0) return -1;
    ssize_t n=sendto(fd,command,strlen(command),MSG_NOSIGNAL,
                     (struct sockaddr *)&addr,sizeof(addr));
    close(fd);
    return n>0?0:-1;
}
