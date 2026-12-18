#pragma once
#include <cairo/cairo.h>
#include <glib.h>
#include <stdint.h>
#define CLOCK_OK 0xa6e3a1u
static inline void outline(cairo_t *cr, int width, uint32_t rgb, double opacity) {
	cairo_new_path(cr);
	cairo_arc(cr, width-14, 14, 13, -G_PI_2, G_PI_2);
	cairo_arc(cr, 14, 14, 13, G_PI_2, 3*G_PI_2);
	cairo_close_path(cr);
	cairo_set_line_width(cr, 2);
	cairo_set_source_rgba(cr, (rgb>>16)/255., ((rgb>>8)&255)/255.,
			(rgb&255)/255., opacity);
	cairo_stroke(cr);
}
