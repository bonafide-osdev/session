//              ---- window.c ----
// this source code (making up part of the session)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// The windows. What a program draws goes in our copy straight away, but viewers aren't sent any of that window until the
// program says that it's to be seen

#include "stdlib.h"
#include "string.h"
#include "extra/diag.h"

#include "session.h"

struct window *windows = NULL;
static int count = 0;
static size_t pixels_used = 0;

// A pixel's last byte means nothing here, but xw-view shows what's behind the window where it isn't this
#define SOLID 0xFF000000u
static u32 next_id = 1;

struct window *window_of(const struct program *p, u32 number){
	struct window *w = windows;
	while(w != NULL && (w->program != p || w->number != number)){
		w = w->next;
	}
	return w;
}

struct window *window_with_id(u32 id){
	struct window *w = windows;
	while(w != NULL && w->id != id){
		w = w->next;
	}
	return w;
}

static bool make_picture(struct window *w, u32 width, u32 height){
	const size_t size = (size_t)width * height, old = (size_t)w->picture.width * w->picture.height;
	if(width == 0 || height == 0 || width > SESSION_SIZE_MAX || height > SESSION_SIZE_MAX || size > PIXELS - (pixels_used - old)){
		printf("SESSION: a window can't be %u by %u\n", (unsigned)width, (unsigned)height);
		return false;
	}
	draw_colour *pixels = malloc(size * sizeof(*pixels));
	if(pixels == NULL){
		printf("SESSION: there's no memory for a window\n");
		return false;
	}
	for(size_t i = 0; i < size; i++){
		pixels[i] = SOLID;
	}
	free(w->picture.pixels);
	pixels_used += size - old;
	w->picture = (draw_picture){ pixels, width, height, width };
	return true;
}

static void set_title(struct window *w, const char *title){
	memcpy(w->title, title, sizeof(w->title));
	w->title[sizeof(w->title) - 1] = '\0';
}

bool window_make(struct program *p, const session_window *m){
	struct window *w = (count < WINDOWS && window_of(p, m->window) == NULL) ? calloc(1, sizeof(*w)) : NULL;
	if(w == NULL || !make_picture(w, m->width, m->height)){
		free(w);
		return false;
	}
	w->program = p;
	w->number = m->window;
	w->id = next_id++;
	w->limits.surface_id = w->id;
	set_title(w, m->title);
	w->drawing = true;
	w->next = windows;
	windows = w;
	count++;
	viewers_window(w);
	return true;
}

bool window_size(struct window *w, u32 width, u32 height){
	if(!make_picture(w, width, height)){
		return false;
	}
	w->drawing = true;
	w->changed.count = 0;
	viewers_changed(w, NULL);
	return true;
}

static bool is_inside(const struct window *w, struct part p){
	return p.width > 0 && p.height > 0 && (u32)p.x + p.width <= w->picture.width && (u32)p.y + p.height <= w->picture.height;
}

static void put_pixels(struct window *w, struct part p, const u32 *pixels){
	for(int y = 0; y < p.height; y++){
		draw_colour *to = w->picture.pixels + (size_t)(p.y + y) * w->picture.row + p.x;
		const u32 *from = pixels + (size_t)y * p.width;
		for(int x = 0; x < p.width; x++){
			to[x] = from[x] | SOLID;
		}
	}
}

static void changed(struct window *w, struct part p){
	w->drawing = true;
	parts_add(&w->changed, p);
}

bool window_draw(struct window *w, const session_draw *m, size_t pixels, bool fill){
	const struct part p = { m->x, m->y, m->width, m->height };
	if(!is_inside(w, p) || pixels != (fill ? 1 : (size_t)p.width * p.height)){
		return false;
	}
	if(fill){
		draw_fill(&w->picture, p.x, p.y, p.width, p.height, m->pixels[0] | SOLID);
	}else{
		put_pixels(w, p, m->pixels);
	}
	changed(w, p);
	return true;
}

bool window_draw_shared(struct window *w, const session_draw_shared *m){
	const struct part p = { m->x, m->y, m->width, m->height };
	if(w->program->shared == NULL || m->slot >= GRAPHICS_SLOTS || !is_inside(w, p) || (size_t)p.width * p.height > SESSION_PIXELS_SHARED){
		return false;
	}
	put_pixels(w, p, (const u32 *)(w->program->shared + m->slot * GRAPHICS_SLOT_SIZE));
	changed(w, p);
	return true;
}

void window_show(struct window *w){
	w->drawing = false;
	w->shown = true;
	viewers_changed(w, &w->changed);
	w->changed.count = 0;
}

void window_close(struct window *w){
	struct window **at = &windows;
	while(*at != w){
		at = &(*at)->next;
	}
	*at = w->next;
	count--;
	viewers_window_gone(w);
	pixels_used -= (size_t)w->picture.width * w->picture.height;
	free(w->picture.pixels);
	free(w);
}

void windows_gone(const struct program *p){
	struct window *next;
	for(struct window *w = windows; w != NULL; w = next){
		next = w->next;
		if(w->program == p){
			window_close(w);
		}
	}
}
