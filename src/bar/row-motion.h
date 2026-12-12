#pragma once
/* The clock and the taskbar share this transition via the left box. */
typedef struct {
    int from, target, width, clock_offset, clock_from;
    gint64 start;
    double progress;
    guint tick;
    gboolean ready;
} RowMotion;

static inline double row_ease(double t) {
    t=CLAMP(t,0.,1.);
    return t*t*(3.-2.*t);
}
