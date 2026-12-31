//              ---- program.c ----
// this source code (making up part of the session)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// The programs that have windows. One that says something wrong is dropped, and its windows go. We never wait for one

#include "stdlib.h"
#include "string.h"
#include "sys/os.h"
#include "extra/diag.h"

#include "session.h"

static struct program *programs = NULL;

struct program *program_find(cap_id cap){
	struct program *p = programs;
	while(p != NULL && p->cap.id != cap.id){
		p = p->next;
	}
	return p;
}

void program_add(cap_id cap){
	struct program *p = calloc(1, sizeof(*p));
	if(p == NULL){
		printf("SESSION: no memory for a program\n");
		cap_destroy(cap);
		return;
	}
	p->cap = cap;
	p->next = programs;
	programs = p;
}

static void unlink_program(struct program *p){
	struct program **at = &programs;
	while(*at != p){
		at = &(*at)->next;
	}
	*at = p->next;
}

void program_gone(struct program *p){
	unlink_program(p);
	windows_gone(p);
	if(p->shared != NULL){
		cap_destroy(p->shared_cap);
	}
	cap_destroy(p->cap);
	free(p->copying);
	free(p);
}

bool programs_any(void){
	return programs != NULL;
}

void programs_check(void){
	struct program *next;
	for(struct program *p = programs; p != NULL; p = next){
		next = p->next;
		if(p->bad){
			program_gone(p);
		}
	}
}

// ---- What we say to them ----
static void send_events(struct program *p){
	while(p->count > 0 && p->waiting < SESSION_EVENTS_WAITING && !p->bad){
		if(!ipc_reply(p->cap, &p->events[p->first], sizeof(session_event), NULL, 0)){
			p->bad = true; // (it's gone)
			return;
		}
		p->waiting++;
		p->first = (p->first + 1) % EVENTS;
		p->count--;
	}
}

void program_event(struct program *p, const session_event *e, bool needed){
	session_event *last = &p->events[(p->first + p->count + EVENTS - 1) % EVENTS];
	// (only where the mouse is now, and the last size, matter)
	if(p->count > 0 && last->what == e->what && last->window == e->window && (e->what == SESSION_EVENT_MOVE || e->what == SESSION_EVENT_SIZE)){
		*last = *e;
	}else if(p->count < (needed ? EVENTS : EVENTS - EVENTS_SPARE)){ // (or it isn't listening, and what's typed is lost)
		p->events[(p->first + p->count++) % EVENTS] = *e;
	}
	send_events(p);
}

bool program_idle(const struct program *p){
	return p->count == 0 && p->waiting == 0;
}

void programs_answer(void){
	const struct viewer *v = viewer_ready();
	if(v == NULL && (viewers_any(true) || viewers_any(false) || engine_expected())){
		return; // (one hasn't said yet)
	}
	for(struct program *p = programs; p != NULL; p = p->next){
		if(p->hello && !p->answered && !p->bad){
			const session_hello hello = {
				{ SESSION_HELLO, sizeof(hello) - sizeof(hello.header) }, (v != NULL) ? SESSION_VERSION : 0,
				(v != NULL) ? v->width : 0, (v != NULL) ? v->height : 0,
			};
			p->answered = true;
			p->bad = !ipc_reply(p->cap, (void *)&hello, sizeof(hello), NULL, 0);
		}
	}
}

// ---- What they say ----
static bool about_window(struct program *p, const void *packet, size_t size){
	const union {
		graphics_packet header;
		session_about about;
		session_title title;
		session_size size;
		session_limits limits;
		session_full full;
		session_draw draw;
		session_draw_shared shared;
	} *m = packet;
	const u32 type = m->header.type;
	struct window *w = (size >= sizeof(m->about)) ? window_of(p, m->about.window) : NULL;
	if(w == NULL){
		return false;
	}
	if(type == SESSION_TITLE && size == sizeof(m->title)){
		memcpy(w->title, m->title.title, sizeof(w->title));
		w->title[sizeof(w->title) - 1] = '\0';
		viewers_title(w);
	}else if(type == SESSION_SIZE && size == sizeof(m->size)){
		return window_size(w, m->size.width, m->size.height);
	}else if(type == SESSION_LIMITS && size == sizeof(m->limits)){
		const session_limits *l = &m->limits;
		if(l->least_width > SESSION_SIZE_MAX || l->least_height > SESSION_SIZE_MAX || l->most_width > SESSION_SIZE_MAX ||
				l->most_height > SESSION_SIZE_MAX){
			return false;
		}
		w->limits = (struct xwm_surface_size_limits){ w->id, l->least_width, l->least_height, l->most_width, l->most_height };
		viewers_limits(w);
	}else if(type == SESSION_FULL && size == sizeof(m->full)){
		w->full = m->full.full != 0;
		viewers_full(w);
	}else if((type == SESSION_DRAW || type == SESSION_FILL) && size > sizeof(m->draw) && (size - sizeof(m->draw)) % sizeof(draw_colour) == 0){
		return window_draw(w, &m->draw, (size - sizeof(m->draw)) / sizeof(draw_colour), type == SESSION_FILL);
	}else if(type == SESSION_DRAW_SHARED && size == sizeof(m->shared)){
		return window_draw_shared(w, &m->shared);
	}else if(type == SESSION_SHOW && size == sizeof(m->about)){
		window_show(w);
	}else if(type == SESSION_CLOSE && size == sizeof(m->about)){
		window_close(w);
	}else{
		return false;
	}
	return true;
}

static bool program_says(struct program *p, const void *packet, size_t size){
	const u32 type = ((const graphics_packet *)packet)->type;
	if(type == SESSION_WINDOW && size == sizeof(session_window)){
		return window_make(p, packet);
	}else if(type == SESSION_COPY && size >= sizeof(session_text)){
		return copy_take(p, packet, size - sizeof(session_text));
	}else if(type == SESSION_PASTE && size == sizeof(session_paste)){
		return copy_give(p, packet);
	}
	return about_window(p, packet, size);
}

void program_packet(struct program *p, const void *packet, size_t size){
	const graphics_packet *header = packet;
	graphics_packet taken = { GRAPHICS_TAKEN, 0 };
	if(!p->hello && header->type == SESSION_VIEW && size == sizeof(*header)){
		const cap_id cap = p->cap;
		unlink_program(p);
		free(p);
		viewer_add(cap, false);
		return;
	}
	if(!p->hello){
		p->hello = header->type == SESSION_HELLO && size == sizeof(session_hello);
		p->bad = !p->hello;
	}else if(header->type == GRAPHICS_TAKEN && size == sizeof(*header) && p->waiting > 0){
		p->waiting--;
		send_events(p);
	}else if(p->answered && header->type == GRAPHICS_SHARE && size == sizeof(*header) && !p->asked){
		p->asked = true;
		p->shared = graphics_share(p->cap, &p->shared_cap);
	}else if(p->answered && program_says(p, packet, size)){
		p->bad = !ipc_reply(p->cap, &taken, sizeof(taken), NULL, 0);
	}else{
		printf("SESSION: a program said something wrong (0x%x, %u bytes)\n", (unsigned)header->type, (unsigned)size);
		p->bad = true;
	}
}
