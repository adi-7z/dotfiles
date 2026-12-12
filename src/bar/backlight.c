#include "light-ipc.h"
#include <systemd/sd-bus.h>
#include <time.h>
#include <math.h>
#include <sys/file.h>
#include <fcntl.h>
#include <errno.h>

#ifndef PANEL
#define PANEL "intel_backlight"
#endif
#define SYS "/sys/class/backlight/" PANEL "/"
static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return ts.tv_sec+ts.tv_nsec*1e-9;
}
static int read_level(const char *path) {
    FILE *fp=fopen(path,"r");
    int value=-1;
    if(fp) { if(fscanf(fp,"%d",&value)!=1) value=-1; fclose(fp); }
    return value;
}
static double goal(double base,const char *cmd) {
    char *end;
    double v=strtod(cmd,&end);
    if(end==cmd || *end || !isfinite(v)) return base;
    if(*cmd=='+' || *cmd=='-') v+=base;
    return fmax(.1,fmin(1.,v));
}
static int set_level(sd_bus *bus,unsigned level) {
    return sd_bus_call_method(bus,"org.freedesktop.login1",
        "/org/freedesktop/login1/session/auto","org.freedesktop.login1.Session",
        "SetBrightness",NULL,NULL,"ssu","backlight",PANEL,level);
}
int main(int argc,char **argv) {
    if(argc!=2) return 2;
    if(light_send(argv[1])==0) return 0;
    struct sockaddr_un addr;
    if(light_address(&addr)<0) return 1;
    char path[128];
    snprintf(path,sizeof(path),"%s.lock",addr.sun_path);
    int lock=open(path,O_CREAT|O_CLOEXEC|O_RDWR|O_NOFOLLOW,0600);
    if(lock<0 || flock(lock,LOCK_EX)<0) return 1;
    if(light_send(argv[1])==0) return 0;
    int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    if(fd<0) return 1;
    unlink(addr.sun_path);
    if(bind(fd,(struct sockaddr *)&addr,sizeof(addr))<0) return 1;
    flock(lock,LOCK_UN);
    int max=read_level(SYS "max_brightness"),last=read_level(SYS "brightness");
    sd_bus *bus=NULL;
    int rc=1;
    if(max<=0 || last<0 || sd_bus_open_system(&bus)<0) goto done;
    sd_bus_set_method_call_timeout(bus,250000);
    double from=sqrt((double)last/max),to=goal(from,argv[1]),shown=from;
    double start=now(),next=start,velocity=0,tangent=0;
    const double duration=.245;
    rc=0;
    for(;;) {
        double time=now();
        double t=fmin(1.,(time-start)/duration);
        /* Sample in perceptual space and preserve velocity on repeated presses. */
        shown=from+(to-from)*t*t*(3-2*t)+tangent*t*(1-t)*(1-t);
        velocity=(to-from)*6*t*(1-t)+tangent*(1-t)*(1-3*t);
        int raw=(int)lround(max*shown*shown);
        if(raw!=last) {
            int err=set_level(bus,raw);
            if(err<0) {fprintf(stderr,"backlight: %s\n",strerror(-err));rc=1;break;}
            last=raw;
        }
        if(t>=1.) {
            /* Unbind first, then drain any commands delivered just before exit.
             * A concurrent new worker waits for the lock before binding. */
            flock(lock,LOCK_EX);
            unlink(addr.sun_path);
        }
        double target=to;
        char cmd[64];
        ssize_t n;
        while((n=recv(fd,cmd,sizeof(cmd)-1,0))>0) {
            cmd[n]=0;
            target=goal(target,cmd);
        }
        if(t>=1.) {
            if(fabs(target-to)<1e-8) break;
            close(fd);
            fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
            if(fd<0 || bind(fd,(struct sockaddr *)&addr,sizeof(addr))<0){rc=1;break;}
            flock(lock,LOCK_UN);
        }
        if(fabs(target-to)>1e-8) {
            from=shown; to=target;
            tangent=velocity*(to-from)>0 ? copysign(fmin(fabs(velocity),2.*fabs(to-from)),velocity):0;
            start=time;
        }
        next=fmax(next+1./60.,now());
        struct timespec ts={.tv_sec=(time_t)next,.tv_nsec=(long)((next-floor(next))*1e9)};
        while(clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&ts,NULL)==EINTR) {}
    }
done:
    unlink(addr.sun_path);
    close(fd);
    sd_bus_unref(bus);
    return rc;
}
