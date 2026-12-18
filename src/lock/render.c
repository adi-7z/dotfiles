#include <math.h>
#include <glib.h>
#include <time.h>
#include <stdlib.h>
#include <stdio.h>
#include <wayland-client.h>
#include "cairo.h"
#include "background-image.h"
#include "swaylock.h"
#include "pills.h"
#include "log.h"

static void surface_frame_handle_done(void *data, struct wl_callback *callback,
		uint32_t time) {
	struct swaylock_surface *surface = data;

	wl_callback_destroy(callback);
	surface->frame = NULL;

	render(surface);
}

static const struct wl_callback_listener surface_frame_listener = {
	.done = surface_frame_handle_done,
};

static bool render_frame(struct swaylock_surface *surface);

void render(struct swaylock_surface *surface) {
	struct swaylock_state *state = surface->state;

	int buffer_width = surface->width * surface->scale;
	int buffer_height = surface->height * surface->scale;
	if (buffer_width == 0 || buffer_height == 0) {
		return; // not yet configured
	}

	if (!surface->dirty || surface->frame) {
		// Nothing to do or frame already pending
		return;
	}

	bool need_destroy = false;
	struct pool_buffer buffer;

	if (buffer_width != surface->last_buffer_width ||
			buffer_height != surface->last_buffer_height) {
		need_destroy = true;
		if (!create_buffer(state->shm, &buffer, buffer_width, buffer_height,
				WL_SHM_FORMAT_ARGB8888)) {
			swaylock_log(LOG_ERROR,
				"Failed to create new buffer for frame background.");
			return;
		}

		cairo_t *cairo = buffer.cairo;
		cairo_set_antialias(cairo, CAIRO_ANTIALIAS_BEST);

		cairo_save(cairo);
		cairo_set_operator(cairo, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_u32(cairo, state->args.colors.background);
		cairo_paint(cairo);
		if (surface->image && state->args.mode != BACKGROUND_MODE_SOLID_COLOR) {
			cairo_set_operator(cairo, CAIRO_OPERATOR_OVER);
			render_background_image(cairo, surface->image,
				state->args.mode, buffer_width, buffer_height);
		}
		cairo_restore(cairo);
		cairo_identity_matrix(cairo);

		pills_render(surface);
        wl_surface_attach(surface->surface, buffer.buffer, 0, 0);
		wl_surface_damage_buffer(surface->surface, 0, 0, INT32_MAX, INT32_MAX);
		need_destroy = true;

		surface->last_buffer_width = buffer_width;
		surface->last_buffer_height = buffer_height;
	}

	// It is possible for the surface scale to change even if the wl_buffer size hasn't
	wl_surface_set_buffer_scale(surface->surface, surface->scale);

	surface->dirty = false;
	render_frame(surface);
	surface->frame = wl_surface_frame(surface->surface);
	wl_callback_add_listener(surface->frame, &surface_frame_listener, surface);
	wl_surface_commit(surface->surface);

	if (need_destroy) {
		destroy_buffer(&buffer);
	}
}

// The indicator is a transparent overlay aligned to the existing clock.
// Repaint just its 28px strip, without measuring text or redrawing album art.
#include "clock-outline.h"

static bool paint_feedback(struct swaylock_surface *s, uint32_t rgb, double opacity) {
	int w = s->month.width, scale = s->scale;
	if (w < 28 || scale < 1 || !s->subsurface) return false;
	if (opacity <= 0.) {
		wl_surface_attach(s->child, NULL, 0, 0);
	} else {
		struct pool_buffer *b = get_next_buffer(s->state->shm, s->indicator_buffers,
				w*scale, 28*scale);
		if (!b) return false;
		cairo_t *cr = b->cairo;
		cairo_save(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		cairo_scale(cr, scale, scale);
		outline(cr, w, rgb, opacity);
		cairo_restore(cr);
		wl_subsurface_set_position(s->subsurface, s->month.x, s->height-40);
		wl_surface_set_buffer_scale(s->child, scale);
		wl_surface_attach(s->child, b->buffer, 0, 0);
		wl_surface_damage_buffer(s->child, 0, 0, INT32_MAX, INT32_MAX);
	}
	wl_surface_commit(s->child);
	return true;
}

static double ease(double t) {
	t = fmin(1., fmax(0., t));
	return t*t*(3.-2.*t);
}

static uint32_t mix_rgb(uint32_t a, uint32_t b, double t) {
	uint32_t out = 0;
	for (int shift = 0; shift <= 16; shift += 8) {
		int x = (a >> shift) & 255, y = (b >> shift) & 255;
		out |= (uint32_t)lround(x + (y - x)*t) << shift;
	}
	return out;
}

static void feedback_step(struct swaylock_surface *s, double now) {
	struct swaylock_state *st = s->state;
	struct indicator_feedback *f = &s->feedback;
	bool typing = st->password.len > 0;
	bool error = !typing && st->auth_state == AUTH_STATE_INVALID;
	bool active = st->confirmed || typing || error || st->auth_state == AUTH_STATE_VALIDATING;
	uint32_t color = st->confirmed ? CLOCK_OK : error ? 0xeba0ac : 0x89b4fa;
	if (active != f->active || (active && (f->highlight != st->highlight_start ||
			f->target != color))) {
		f->start_ms = now;
		f->from = f->opacity;
		f->active = active;
		f->highlight = st->highlight_start;
		if (active && f->target != color) {
			f->origin = f->opacity > 0. ? f->color : 0x89b4fa;
			f->target = color;
			f->blend_ms = now;
		}
	}
	double age = now - f->start_ms;
	double blend = ease((now - f->blend_ms)/125.);
	f->color = mix_rgb(f->origin, f->target, blend);
	if (st->confirmed) {
		f->opacity = f->from + (1.-f->from)*blend;
		s->dirty = blend < 1.;
	} else if (active) {
		f->opacity = f->from + (1.-f->from)*ease(age/65.) -
			.30*ease((age-65.)/155.);
		s->dirty = age < 220.;
	} else {
		f->opacity = f->from*(1.-ease(age/135.));
		s->dirty = f->opacity > 0.;
	}
}

static bool render_frame(struct swaylock_surface *s) {
	if (!s->state->args.show_indicator || !s->month.width) return false;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	double before = s->feedback.opacity;
	feedback_step(s, ts.tv_sec*1000. + ts.tv_nsec/1e6);
	if (!before && !s->feedback.opacity) return true;
	if (!paint_feedback(s, s->feedback.color, s->feedback.opacity)) {
		s->dirty = true;
		if (before && !s->feedback.opacity) s->feedback.opacity = before;
		return false;
	}
	return true;
}
