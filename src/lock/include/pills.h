#pragma once
#include "swaylock.h"
#include "cursor-shape-v1-client-protocol.h"
void pills_start(struct swaylock_state *);
void pills_render(struct swaylock_surface *);
void pills_destroy(struct swaylock_surface *);
void pills_pointer(struct swaylock_seat *,struct wl_surface *,double,double);
void pills_scroll(struct swaylock_seat *,uint32_t,double);
void pills_click(struct swaylock_seat *,bool);
void pills_confirm(void);
