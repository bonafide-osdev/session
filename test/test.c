// SPDX-FileCopyrightText: 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// All of the session but main.c, with the kernel's part done here. Some programs draw in their windows, and some viewers
// show them, each as fast or slowly as it likes. What a viewer is told has to be right at every step, and once everyone has
// caught up they all have to have the same pictures. Some programs and viewers say what's wrong, which can only harm them

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sys/os.h"
#include "session.h"

#define PROGRAMS 4
#define VIEWERS 3
#define NUMBERS 3 // windows for each program

static int between(int low, int high){
	return low + rand() % (high - low + 1);
}

static int stepping = 0; // which viewer is saying something
static u64 now = 0; // (hundredths of a second)
static unsigned agains = 0;

static bool one_in(int times){
	return rand() % times == 0;
}

static void failed(const char *why){
	printf("session: FAIL: %s\n", why);
	exit(1);
}

struct picture {
	bool there, seen; // seen: it's been shown
	u32 width, height;
	draw_colour *drawn, *shown;
	u32 id; // the session's
	char title[64];
	u32 held[8], buttons;
	bool keyboard, mouse;
	u64 last_again;
	int held_by; // which viewer they were pressed at
	bool settled; // every viewer has what was last shown
	u32 shown_width, shown_height;
	bool full, full_known; // it asked to have all of the screen (or not to), and no viewer has said anything since
};

static struct fake_program {
	u32 cap; // (0: there isn't one)
	bool wrong; // it's said something that it shouldn't have
	int sent, events; // packets that aren't taken yet, each way
	u8 *shared; // memory for its pixels
	bool asked;
	u32 slot;
	struct picture window[NUMBERS + 1];
} programs[PROGRAMS];

static struct fake_viewer {
	u32 cap;
	bool wrong, attached;
	int waiting, sent;
	int in_slot[GRAPHICS_DATA_WAITING]; // for each of those that are waiting: which slot it's in (-1: none)
	bool wants; // it's been asked to share memory
	u32 memory; // (its cap)
	u8 in[4 * 1024 * 1024];
	size_t in_size;
	struct shown {
		u32 id; // (0: it's not in use)
		u32 width, height, next_width, next_height, rows;
		draw_colour *pixels, *next;
		char title[64];
		bool full;
		bool active; // it last said that its keyboard is for this
	} window[PROGRAMS * NUMBERS + 30];
} viewers[VIEWERS];

static u32 next_cap = 1;
static bool expected = false; // there could be another engine soon
static u32 engines = 0, engines_gone = 0;
static u32 fulls, waited, typed;
static u32 frames, events, compared, slots_drawn, slots_sent;

static struct fake_program *program_of(u32 cap){
	for(int i = 0; i < PROGRAMS; i++) if(cap != 0 && programs[i].cap == cap) return &programs[i];
	return NULL;
}
static struct fake_viewer *viewer_of(u32 cap){
	for(int i = 0; i < VIEWERS; i++) if(cap != 0 && viewers[i].cap == cap) return &viewers[i];
	return NULL;
}

static void forget_program(struct fake_program *p){
	for(int i = 0; i <= NUMBERS; i++){
		free(p->window[i].drawn);
		free(p->window[i].shown);
	}
	memset(p, 0, sizeof(*p));
}
static void forget_viewer(struct fake_viewer *v){
	for(size_t i = 0; i < sizeof(v->window) / sizeof(v->window[0]); i++){
		free(v->window[i].pixels);
		free(v->window[i].next);
	}
	memset(v, 0, sizeof(*v));
}

// ---- What a viewer is told ----
static struct shown *shown_with(struct fake_viewer *v, u32 id){
	for(size_t i = 0; i < sizeof(v->window) / sizeof(v->window[0]); i++) if(v->window[i].id == id) return &v->window[i];
	return NULL;
}

static void take_frame(struct shown *w, const u8 *data, size_t length){
	struct xwm_frame f;
	struct xwm_rect r;
	if(length < sizeof(f) + sizeof(r)) failed("a frame is too short");
	memcpy(&f, data, sizeof(f));
	memcpy(&r, data + sizeof(f), sizeof(r));
	const u8 *pixels = data + sizeof(f) + sizeof(r);
	const bool band = f.encoding & XWM_FRAME_BAND;
	if((f.encoding & ~XWM_FRAME_BAND) != XWM_ENC_RAW || f.num_rects != 1 || f.buffer_scale != 1) failed("a frame isn't what it should be");
	if(length != sizeof(f) + sizeof(r) + f.pixel_data_bytes || f.pixel_data_bytes != (u32)r.w * r.h * 4) failed("a frame has the wrong length");
	if(r.w == 0 || r.h == 0 || (u32)r.x + r.w > f.width || (u32)r.y + r.h > f.height) failed("a frame's part isn't in it");
	draw_colour *to;
	if(band){
		if(r.x != 0 || r.w != f.width) failed("a band isn't whole rows");
		if(r.y == 0){
			free(w->next);
			w->next = calloc((size_t)f.width * f.height, 4);
			w->next_width = f.width;
			w->next_height = f.height;
			w->rows = 0;
		}
		if(w->next == NULL || w->next_width != f.width || w->next_height != f.height || w->rows != r.y) failed("a band doesn't follow the last");
		w->rows += r.h;
		to = w->next;
	}else{
		if(w->pixels == NULL || w->width != f.width || w->height != f.height || w->next != NULL) failed("a part of a picture that it hasn't got");
		to = w->pixels;
	}
	for(u32 y = 0; y < r.h; y++) memcpy(to + (size_t)(r.y + y) * f.width + r.x, pixels + (size_t)y * r.w * 4, r.w * 4);
	if(band && w->rows == f.height){
		free(w->pixels);
		w->pixels = w->next;
		w->width = w->next_width;
		w->height = w->next_height;
		w->next = NULL;
	}
	frames++;
}

static void told(struct fake_viewer *v){
	size_t at = 0;
	struct xwm_msg_header h;
	while(v->in_size - at >= sizeof(h)){
		memcpy(&h, v->in + at, sizeof(h));
		if(v->in_size - at - sizeof(h) < h.payload_length) break;
		const u8 *data = v->in + at + sizeof(h);
		u32 id;
		memcpy(&id, data, sizeof(id));
		if(h.msg_type != XWM_MSG_HELLO && !v->attached) failed("a viewer was told something before it said hello");
		struct shown *w = shown_with(v, id);
		if(h.msg_type == XWM_MSG_SURFACE_NEW){
			if(w != NULL || id == 0) failed("there are two windows with the same id");
			w = shown_with(v, 0);
			if(w == NULL) failed("there are too many windows");
			memset(w, 0, sizeof(*w));
			w->id = id;
		}else if(h.msg_type != XWM_MSG_HELLO){
			if(w == NULL) failed("it's about a window that there isn't");
			switch(h.msg_type){
				case XWM_MSG_SURFACE_DEL:
					free(w->pixels);
					free(w->next);
					memset(w, 0, sizeof(*w));
					break;
				case XWM_MSG_SURFACE_TITLE:
					memcpy(w->title, data + 4, sizeof(w->title));
					break;
				case XWM_MSG_SURFACE_FULLSCREEN: {
					struct xwm_surface_fullscreen full;
					memcpy(&full, data, sizeof(full));
					if(w->pixels == NULL) failed("it's to have all of the screen, and there's no picture of it yet");
					w->full = full.fullscreen;
					fulls++;
					break;
				}
				case XWM_MSG_FRAME: take_frame(w, data, h.payload_length); break;
				case XWM_MSG_SURFACE_DECORATION: case XWM_MSG_SURFACE_SIZE_LIMITS: break;
				default: failed("a viewer was told something that isn't for it");
			}
		}
		at += sizeof(h) + h.payload_length;
	}
	v->in_size -= at;
	memmove(v->in, v->in + at, v->in_size);
}

// ---- What a program is told ----
static void event(struct fake_program *p, const session_event *e){
	if(e->window == 0 || e->window > NUMBERS) failed("an event for a window that isn't its");
	struct picture *w = &p->window[e->window];
	events++;
	if(!w->there) return; // (it closed it just then)
	const u32 bit = 1u << (e->number % 32);
	if(e->what == SESSION_EVENT_KEY){
		// (some that are pressed can be lost, but none can be let go twice)
		if(!e->pressed && !(w->held[e->number / 32] & bit)) failed("a key was let go, and it wasn't held");
		if(e->pressed == SESSION_KEY_AGAIN){
			if(now < w->last_again + 4) failed("a key is said again too soon");
			w->last_again = now;
			agains++;
		}
		for(int i = 1; e->pressed == 1 && i <= NUMBERS; i++) for(int j = 0; j < 8; j++){
			if(p->window[i].there && p->window[i].held_by != stepping && p->window[i].held[j] != 0) failed("a key is still held at another viewer");
		}
		if(e->pressed == 1) w->held_by = stepping;
		w->held[e->number / 32] = e->pressed ? w->held[e->number / 32] | bit : w->held[e->number / 32] & ~bit;
	}else if(e->what == SESSION_EVENT_BUTTON){
		if(!w->mouse) failed("a button, but the mouse isn't there");
		if(!e->pressed && !(w->buttons & bit)) failed("a button was let go, and it wasn't held");
		w->buttons = e->pressed ? w->buttons | bit : w->buttons & ~bit;
	}else if(e->what == SESSION_EVENT_MOVE){
		w->mouse = true;
	}else if(e->what == SESSION_EVENT_GONE){
		if(!w->mouse || w->buttons != 0) failed("the mouse went, and it wasn't there or a button was held");
		w->mouse = false;
	}else if(e->what == SESSION_EVENT_KEYBOARD){
		if(w->keyboard == (e->pressed != 0)) failed("it was told the same about the keyboard twice");
		w->keyboard = e->pressed;
		for(int j = 0; j < 8 && !e->pressed; j++) if(w->held[j] != 0) failed("a key is still held, and it hasn't got the keyboard");
	}
}

// ---- What was copied ----
static char copied[SESSION_COPY_MAX + 1];
static u32 copied_length = 0, paste_at, pastes = 0;

static bool has_keyboard(const struct fake_program *p){
	bool has = false;
	for(int i = 1; i <= NUMBERS; i++) has = has || (p->window[i].there && window_of(program_find((cap_id){ p->cap }), i)->keyboard);
	return has;
}

// ---- Memory that's shared ----
static struct {
	u32 ours, theirs; // (ours: the end of whoever made it. 0: there's nothing here)
	void *memory;
} memories[64];

bool ipmm_create(cap_id cap, cap_id *caps, size_t size){
	(void)cap;
	for(int i = 0; i < 64 && !one_in(6); i++) if(memories[i].ours == 0){
		memories[i].ours = caps[0].id = next_cap++;
		memories[i].theirs = caps[1].id = next_cap++;
		memories[i].memory = calloc(1, size);
		return true;
	}
	return false;
}

bool ipmm_details(cap_id cap, pointer *address, size_t *size, bool *endian){
	(void)endian;
	for(int i = 0; i < 64; i++) if(cap.id != 0 && (memories[i].ours == cap.id || memories[i].theirs == cap.id)){
		*address = (pointer)memories[i].memory;
		*size = GRAPHICS_SLOT_SIZE * GRAPHICS_SLOTS;
		return true;
	}
	return false;
}

static bool memory_gone(cap_id cap){
	for(int i = 0; i < 64; i++) if(cap.id != 0 && (memories[i].ours == cap.id || memories[i].theirs == cap.id)){
		free(memories[i].memory);
		memories[i].ours = memories[i].theirs = 0;
		return true;
	}
	return false;
}

u32 process_move(cap_id cap, u32 machine){
	(void)machine;
	return (cap.id == 0 && one_in(6)) ? MOVE_NO_MACHINE : MOVE_FAILED;
}

// ---- What the kernel does ----
bool cap_destroy(cap_id cap){
	if(memory_gone(cap)) return true;
	struct fake_program *p = program_of(cap.id);
	struct fake_viewer *v = viewer_of(cap.id);
	if(p != NULL){
		if(!p->wrong) failed("a program was dropped, and it hadn't said anything wrong");
		forget_program(p);
	}
	if(v != NULL){
		if(!v->wrong) failed("a viewer was dropped, and it hadn't said anything wrong");
		forget_viewer(v);
	}
	return true;
}

bool get_time(u64 *time){
	*time = now;
	return true;
}

bool ipc_reply(cap_id cap, void *message, size_t size, cap_id *transfer, size_t transfer_max){
	const graphics_packet *h = message;
	struct fake_program *p = program_of(cap.id);
	struct fake_viewer *v = viewer_of(cap.id);
	(void)transfer;
	(void)transfer_max;
	if(size != sizeof(*h) + h->data_length) failed("a packet has the wrong length");
	if(p == NULL && v == NULL) failed("it's talking to someone who's gone");
	if(h->type == GRAPHICS_TAKEN){
		int *sent = (p != NULL) ? &p->sent : &v->sent;
		if((*sent)-- == 0) failed("it took something that wasn't sent");
	}else if(p != NULL && h->type == SESSION_EVENT){
		if(++p->events > SESSION_EVENTS_WAITING) failed("a program has too many events");
		event(p, message);
	}else if(v != NULL && h->type == GRAPHICS_DATA){
		if(++v->waiting > GRAPHICS_DATA_WAITING) failed("a viewer has too many packets");
		v->in_slot[v->waiting - 1] = -1;
		memcpy(v->in + v->in_size, (const u8 *)message + sizeof(*h), h->data_length);
		v->in_size += h->data_length;
		told(v);
	}else if(v != NULL && h->type == GRAPHICS_DATA_SHARED){
		const graphics_data_shared *m = message;
		pointer from;
		size_t most;
		if(++v->waiting > GRAPHICS_DATA_WAITING) failed("a viewer has too many packets");
		if(!ipmm_details((cap_id){ v->memory }, &from, &most, NULL) || m->slot >= GRAPHICS_SLOTS || m->length > GRAPHICS_SLOT_SIZE || m->length == 0) failed("it's in memory that isn't shared");
		for(int i = 0; i < v->waiting - 1; i++) if(v->in_slot[i] == (int)m->slot) failed("a slot was used again before what was in it was taken");
		v->in_slot[v->waiting - 1] = m->slot;
		memcpy(v->in + v->in_size, (const u8 *)from + m->slot * GRAPHICS_SLOT_SIZE, m->length);
		v->in_size += m->length;
		slots_sent++;
		told(v);
	}else if(v != NULL && h->type == GRAPHICS_SHARE){
		if(v != &viewers[0] || v->wants) failed("it can't share memory with a viewer that could be anywhere, or it asked twice");
		v->wants = true;
	}else if(p != NULL && h->type == GRAPHICS_SHARED){
		if(!p->asked) failed("it wants to share memory, and it wasn't asked");
		p->shared = graphics_shared_memory(message);
	}else if(p != NULL && h->type == SESSION_PASTED){
		const session_text *m = message;
		const u32 there = size - sizeof(*m);
		if(m->at != paste_at) failed("it's some other part of the text");
		if(!has_keyboard(p) || copied_length == 0) {
			if(there != 0 || m->total != 0) failed("a program that isn't being used was given what was copied");
		}else{
			const u32 left = (paste_at < copied_length) ? copied_length - paste_at : 0;
			if(m->total != copied_length || there != ((left < SESSION_TEXT) ? left : SESSION_TEXT) || memcmp(m->text, copied + paste_at, there) != 0) failed("it isn't what was copied");
			pastes += there != 0;
		}
	}else if(p == NULL || h->type != SESSION_HELLO){
		failed("it said something that isn't in the protocol");
	}else if(((const session_hello *)message)->version == 0 && expected){
		failed("a program was told that there's no screen, and there could be one soon");
	}
	return true;
}

// ---- What's in main.c ----
void engine_gone(void){
	engines_gone++;
}

bool engine_expected(void){
	return expected;
}

// ---- What the programs do ----
static void say(struct fake_program *p, u32 type, void *packet, size_t size){
	graphics_packet *h = packet;
	*h = (graphics_packet){ type, size - sizeof(*h) };
	if(p->cap != 0){
		p->sent++;
		program_packet(program_find((cap_id){ p->cap }), packet, size);
		programs_check();
	}
}

static int least(int a, int b){
	return (a < b) ? a : b;
}

static void draw(struct fake_program *p, u32 number){
	static struct {
		session_draw m;
		u32 pixels[SESSION_PIXELS];
	} d;
	struct picture *w = &p->window[number];
	const bool fill = one_in(3), share = !fill && p->shared != NULL && !one_in(3);
	const int x = between(0, w->width - 1), y = between(0, w->height - 1);
	const int width = between(1, (fill || share) ? (int)w->width - x : (int)w->width - x < 32 ? (int)w->width - x : 32);
	const int height = between(1, share ? least((int)w->height - y, SESSION_PIXELS_SHARED / width) : fill ? (int)w->height - y : (int)w->height - y < 32 ? (int)w->height - y : 32);
	d.m.window = number;
	d.m.x = x;
	d.m.y = y;
	d.m.width = width;
	d.m.height = height;
	const u32 colour = rand();
	for(int j = 0; j < height; j++) for(int i = 0; i < width; i++){
		const u32 c = fill ? colour : (u32)rand();
		if(share) ((u32 *)(p->shared + p->slot * GRAPHICS_SLOT_SIZE))[j * width + i] = c;
		else if(!fill || (i == 0 && j == 0)) d.m.pixels[fill ? 0 : j * width + i] = c;
		w->drawn[(size_t)(y + j) * w->width + x + i] = c;
	}
	if(share){
		session_draw_shared m = { .window = number, .x = x, .y = y, .width = width, .height = height, .slot = p->slot };
		say(p, SESSION_DRAW_SHARED, &m, sizeof(m));
		memset(p->shared + p->slot * GRAPHICS_SLOT_SIZE, 0x55, width * height * 4); // (it's ours again)
		p->slot = (p->slot + 1) % GRAPHICS_SLOTS;
		slots_drawn++;
		return;
	}
	say(p, fill ? SESSION_FILL : SESSION_DRAW, &d, sizeof(d.m) + (fill ? 1 : width * height) * 4);
}

static void copy_step(struct fake_program *p){
	static union {
		session_text m;
		u8 room[sizeof(session_text) + SESSION_TEXT];
	} t;
	static char text[SESSION_COPY_MAX];
	if(one_in(2)){
		session_paste m = { .at = one_in(3) ? 0 : (u32)between(0, copied_length + 10) };
		paste_at = m.at;
		say(p, SESSION_PASTE, &m, sizeof(m));
		return;
	}
	const u32 total = one_in(3) ? between(0, SESSION_COPY_MAX) : between(0, 100);
	for(u32 i = 0; i < total; i++) text[i] = rand();
	const bool can = has_keyboard(p);
	const bool stop = one_in(9); // (it changes its mind)
	u32 at = 0;
	do{
		const u32 left = total - at, size = (left == 0) ? 0 : between(1, (left < SESSION_TEXT) ? left : SESSION_TEXT);
		t.m = (session_text){ .total = total, .at = at };
		memcpy(t.m.text, text + at, size);
		if(can && at + size == total){
			memcpy(copied, text, total);
			copied_length = total;
		}
		say(p, SESSION_COPY, &t, sizeof(t.m) + size);
		at += size;
	}while(at < total && !stop);
}

static void program_step(void){
	struct fake_program *p = &programs[between(0, PROGRAMS - 1)];
	const u32 number = between(1, NUMBERS);
	struct picture *w = &p->window[number];
	if(p->cap == 0){
		p->cap = next_cap++;
		program_add((cap_id){ p->cap });
		session_hello h = { .version = SESSION_VERSION };
		p->sent--; // (it's not answered like the others)
		say(p, SESSION_HELLO, &h, sizeof(h));
		programs_answer();
		return;
	}
	if(!program_find((cap_id){ p->cap })->answered) return;
	if(one_in(3000)){ // it ends
		p->wrong = true;
		program_gone(program_find((cap_id){ p->cap }));
		return;
	}
	if(p == &programs[0] && one_in(40)){ // this one gets it wrong
		union {
			graphics_packet h;
			u32 words[40];
		} m;
		for(int i = 0; i < 40; i++) m.words[i] = one_in(2) ? (u32)between(0, 9) : (u32)rand();
		p->wrong = true;
		const u32 type = between(SESSION_HELLO, SESSION_DRAW_SHARED + 1);
		if(type == SESSION_DRAW_SHARED){ // it's outside of the memory, or the window, or there isn't any
			session_draw_shared d = { .window = number, .width = 1, .height = 1 };
			const int how = (p->shared == NULL && one_in(2)) ? 4 : between(0, 3); // (4: there isn't any)
			if(how == 0) d.slot = one_in(2) ? GRAPHICS_SLOTS : (u32)rand() + GRAPHICS_SLOTS;
			if(how == 1) d.x = w->width;
			if(how == 2) d.height = 0;
			if(how == 3) d.y = between(w->height, 65535);
			say(p, type, &d, sizeof(d));
			if(p->cap != 0) failed("it can draw what isn't in the memory, or outside of the window");
			return;
		}
		if(type == SESSION_COPY) m.words[3] = SESSION_COPY_MAX + 1; // (or we wouldn't know what's copied now)
		paste_at = m.words[2];
		if(type == SESSION_COPY && one_in(2)){ // there's more than it says
			m.words[3] = between(0, 100);
			m.words[4] = one_in(2) ? 0 : m.words[3];
			say(p, type, &m, sizeof(m));
			if(p->cap != 0) failed("it can copy more than it says");
			return;
		}
		say(p, type, &m, 4 * between(2, 40));
		// (it could have been all right, but we don't know what's in there now)
		if(p->cap != 0) program_gone(program_find((cap_id){ p->cap }));
		return;
	}
	if(!p->asked && one_in(30)){
		graphics_packet m;
		p->asked = true;
		p->sent--; // (this isn't answered like the others)
		say(p, GRAPHICS_SHARE, &m, sizeof(m));
		return;
	}
	if(one_in(40)){
		copy_step(p);
		return;
	}
	if(!w->there){
		session_window m = { .window = number, .width = between(1, 200), .height = between(1, 150) };
		snprintf(m.title, sizeof(m.title), "window %d", rand());
		memset(w, 0, sizeof(*w));
		w->there = true;
		w->width = m.width;
		w->height = m.height;
		w->drawn = calloc(m.width * m.height, 4);
		memcpy(w->title, m.title, sizeof(w->title));
		say(p, SESSION_WINDOW, &m, sizeof(m));
		w->id = window_of(program_find((cap_id){ p->cap }), number)->id;
		return;
	}
	session_about about = { .window = number };
	switch(between(0, 40)){
		case 0:
			free(w->drawn);
			free(w->shown);
			memset(w, 0, sizeof(*w));
			say(p, SESSION_CLOSE, &about, sizeof(about));
			break;
		case 1: case 2: {
			session_size m = { .window = number, .width = one_in(40) ? (u32)between(1, 5000) : (u32)between(1, 200), .height = between(1, 150) };
			w->width = m.width;
			w->height = m.height;
			free(w->drawn);
			w->drawn = calloc(m.width * m.height, 4);
			say(p, SESSION_SIZE, &m, sizeof(m));
			break;
		}
		case 3: {
			session_title m = { .window = number };
			snprintf(m.title, sizeof(m.title), "now %d", rand());
			memcpy(w->title, m.title, sizeof(w->title));
			say(p, SESSION_TITLE, &m, sizeof(m));
			break;
		}
		case 4: {
			session_limits m = { .window = number, .least_width = between(0, 50), .most_width = between(0, 500) };
			say(p, SESSION_LIMITS, &m, sizeof(m));
			break;
		}
		case 12: {
			session_full m = { .window = number, .full = one_in(2) };
			w->full = m.full;
			w->full_known = true;
			say(p, SESSION_FULL, &m, sizeof(m));
			break;
		}
		case 5: case 6: case 7: case 8: case 9: case 10: case 11:
			w->seen = true;
			w->settled = false;
			w->shown_width = w->width;
			w->shown_height = w->height;
			free(w->shown);
			w->shown = malloc((size_t)w->width * w->height * 4);
			memcpy(w->shown, w->drawn, (size_t)w->width * w->height * 4);
			say(p, SESSION_SHOW, &about, sizeof(about));
			break;
		default: draw(p, number);
	}
}

// ---- What the viewers do ----
static void send(struct fake_viewer *v, const u8 *data, size_t size){
	static union {
		graphics_data packet;
		u8 room[sizeof(graphics_data) + GRAPHICS_DATA_MAX];
	} p;
	for(size_t at = 0; at < size && v->cap != 0;){
		size_t part = between(1, one_in(2) ? 9 : 400);
		part = (part < size - at) ? part : size - at;
		p.packet.header = (graphics_packet){ GRAPHICS_DATA, part };
		memcpy(p.packet.data, data + at, part);
		at += part;
		v->sent++;
		viewer_packet(viewer_find((cap_id){ v->cap }), &p.packet, sizeof(p.packet.header) + part);
		viewers_update();
	}
}

static void viewer_says(struct fake_viewer *v, u32 type, const void *payload, u32 length){
	static u8 out[70000];
	const struct xwm_msg_header h = { type, length };
	memcpy(out, &h, sizeof(h));
	memcpy(out + sizeof(h), payload, length);
	const bool wrong = v == &viewers[0] && one_in(400);
	for(int i = 0; (wrong || type == XWM_MSG_SURFACE_CONFIGURE) && i < PROGRAMS; i++) for(int j = 1; j <= NUMBERS; j++) programs[i].window[j].full_known = false;
	if(wrong){ // this one gets it wrong
		v->wrong = true;
		for(int i = between(1, 6); i > 0; i--) out[rand() % (sizeof(h) + length)] = rand();
	}
	send(v, out, sizeof(h) + length);
	if(v->cap != 0 && v->wrong) viewer_gone(viewer_find((cap_id){ v->cap }));
}

static void viewer_step(void){
	stepping = between(0, VIEWERS - 1);
	struct fake_viewer *v = &viewers[stepping];
	if(v->cap == 0){
		if(!one_in(20) || (expected && !one_in(30))) return;
		v->cap = next_cap++;
		viewer_add((cap_id){ v->cap }, v == &viewers[0]);
		engines += v == &viewers[0];
		expected = expected && v != &viewers[0];
		viewers_update();
		return;
	}
	if(!v->attached){
		const struct xwm_attach_ack ack = { between(27, 30) };
		const struct xwm_viewer_output o = { .width = 1024, .height = 768 };
		v->attached = true;
		for(int i = 0; i < PROGRAMS; i++) for(int j = 1; j <= NUMBERS; j++) programs[i].window[j].settled = false;
		viewer_says(v, XWM_MSG_ATTACH_ACK, &ack, sizeof(ack));
		if(v->cap != 0) viewer_says(v, XWM_MSG_VIEWER_OUTPUT, &o, sizeof(o));
		programs_answer();
		return;
	}
	if(v->wants && v->memory == 0 && one_in(3)){
		cap_id caps[2] = { { 0 }, { 0 } };
		graphics_shared m = { .header = { GRAPHICS_SHARED, sizeof(m) - sizeof(graphics_packet) } };
		if(ipmm_create((cap_id){ v->cap }, caps, GRAPHICS_SLOT_SIZE * GRAPHICS_SLOTS)) m.cap = caps[1];
		v->memory = (m.cap.id != 0) ? m.cap.id : ~0u;
		graphics_data *exact = malloc(sizeof(m));
		memcpy(exact, &m, sizeof(m));
		viewer_packet(viewer_find((cap_id){ v->cap }), exact, sizeof(m));
		free(exact);
		return;
	}
	if(one_in(3000)){
		v->wrong = true;
		viewer_gone(viewer_find((cap_id){ v->cap }));
		return;
	}
	struct shown *w = &v->window[between(0, NUMBERS * PROGRAMS)];
	const u32 id = one_in(30) ? (u32)between(0, 50) : w->id;
	static const u8 nothing[66000];
	switch(between(0, 12)){
		case 0: case 1: case 2: {
			static const u32 keys[] = { 30, 42, 29, 16, 57, 103, 0, 999, XWM_KEY_MODIFIERS_ONLY };
			const struct xwm_input_key k = { .surface_id = id, .key = keys[between(0, 8)], .state = between(0, 1), .mods_depressed = between(0, 1) };
			viewer_says(v, XWM_MSG_INPUT_KEY, &k, sizeof(k));
			const struct window *real = window_with_id(id);
			if(k.key == 30 && k.state != 0 && v->cap != 0 && id != 0 && id == w->id && real != NULL){ // (whoever used it before)
				if(real->keyboard != w->active) failed("a window doesn't know if it has the keyboard that's being used");
				typed += w->active;
			}
			break;
		}
		case 3: case 4: case 5: case 6: case 7: {
			struct {
				struct xwm_input_ptr p;
				struct xwm_ptr_scroll scroll;
			} __attribute__((packed)) m = {
				.p = { .surface_id = id, .event_type = between(0, 5), .x = between(-9, 200) * 256, .y = between(-9, 200) * 256, .button = between(0x10F, 0x113), .button_state = between(0, 1) },
				.scroll = { .flags = rand() & 0xFF, .value120 = { between(-240, 240), 0 }, .value = { rand(), rand() } },
			};
			viewer_says(v, XWM_MSG_INPUT_PTR, &m, (m.p.event_type == XWM_PTR_SCROLL) ? sizeof(m) : sizeof(m.p));
			break;
		}
		case 8: case 9: {
			const struct xwm_surface_configure c = { id, one_in(9) ? (u32)rand() : (u32)between(0, 300), between(0, 300), rand() & 0x1F };
			viewer_says(v, XWM_MSG_SURFACE_CONFIGURE, &c, sizeof(c));
			w = (v->cap != 0 && id != 0) ? shown_with(v, id) : NULL;
			if(w != NULL) w->active = c.state & xwm_configure_state_bit(4);
			break;
		}
		case 10: {
			const struct xwm_surface_close c = { id };
			viewer_says(v, XWM_MSG_SURFACE_CLOSE, &c, sizeof(c));
			break;
		}
		case 11: // something that we don't do
			if(one_in(20)) viewer_says(v, XWM_MSG_VIEWER_KEYMAP, nothing, between(0, sizeof(nothing)));
			break;
		default: viewer_says(v, between(0x70, 0x90), nothing, between(0, 300));
	}
}

// Take what's been sent to them
static void take_step(bool all){
	graphics_packet taken = { GRAPHICS_TAKEN, 0 };
	for(int i = 0; i < PROGRAMS; i++){
		struct fake_program *p = &programs[i];
		while(p->cap != 0 && p->events > 0 && (all || one_in(2))){
			p->events--;
			program_packet(program_find((cap_id){ p->cap }), &taken, sizeof(taken));
		}
	}
	for(int i = 0; i < VIEWERS; i++){
		struct fake_viewer *v = &viewers[i];
		while(v->cap != 0 && v->waiting > 0 && (all || !one_in(3 + 4 * i))){
			graphics_data *p = malloc(sizeof(taken));
			memcpy(p, &taken, sizeof(taken));
			v->waiting--;
			memmove(v->in_slot, v->in_slot + 1, sizeof(v->in_slot) - sizeof(v->in_slot[0]));
			viewer_packet(viewer_find((cap_id){ v->cap }), p, sizeof(taken));
			free(p);
			viewers_update();
		}
	}
}

// Everyone has caught up, so they should all have the same
static void compare(void){
	take_step(true);
	for(int i = 0; i < VIEWERS; i++){
		struct fake_viewer *v = &viewers[i];
		int there = 0;
		if(v->cap == 0 || !v->attached) continue;
		for(size_t j = 0; j < sizeof(v->window) / sizeof(v->window[0]); j++) there += v->window[j].id != 0;
		for(int j = 0; j < PROGRAMS; j++) for(int k = 1; k <= NUMBERS; k++){
			const struct picture *w = &programs[j].window[k];
			if(programs[j].cap == 0 || !w->there || !w->seen) continue;
			there--;
			const struct shown *s = shown_with(v, w->id);
			if(s == NULL) failed("a viewer hasn't got a window");
			const struct window *real = window_with_id(w->id);
			if(strcmp(s->title, w->title) != 0) failed("a title is wrong");
			// (if it's drawing it could have been any part of the way there, but it can't see any of what's not finished)
			if(real->drawing && !w->settled) continue;
			if(s->pixels == NULL || s->next != NULL || s->width != w->shown_width || s->height != w->shown_height) failed("a window has the wrong size");
			for(size_t at = 0; at < (size_t)s->width * s->height; at++) if(s->pixels[at] != (w->shown[at] | 0xFF000000u)) failed("a window has the wrong pixels");
			if(w->full_known && !real->drawing && s->full != w->full) failed("a viewer doesn't know if a window's to have all of the screen");
			compared++;
		}
		if(there != 0) failed("a viewer has a window that's gone");
	}
	for(int j = 0; j < PROGRAMS; j++) for(int k = 1; k <= NUMBERS; k++){
		struct picture *w = &programs[j].window[k];
		if(programs[j].cap != 0 && w->there && w->seen) w->settled = w->settled || !window_with_id(w->id)->drawing;
	}
}

static void gone(struct fake_viewer *v, struct fake_program *p){
	for(int i = 0; v != NULL && i < VIEWERS; i++) if(v[i].cap != 0){
		v[i].wrong = true;
		viewer_gone(viewer_find((cap_id){ v[i].cap }));
	}
	if(p != NULL && p->cap != 0){
		p->wrong = true;
		program_gone(program_find((cap_id){ p->cap }));
	}
}

int main(int argc, char **argv){
	if(argc != 3) return 2;
	srand(atoi(argv[1]));
	for(int time = 0; time < atoi(argv[2]); time++){
		if(one_in(3)) viewer_step();
		else program_step();
		now += one_in(2);
		if(one_in(5000)){ // the engine's gone, and so has everyone else. And there's a new program
			gone(viewers, NULL);
			gone(NULL, &programs[1]);
			expected = true;
		}
		if(expected && one_in(300)){ // it isn't coming
			for(int i = 0; i < PROGRAMS; i++) waited += programs[i].cap != 0 && !program_find((cap_id){ programs[i].cap })->answered;
			expected = false;
			programs_answer();
		}
		input_again();
		viewers_update();
		programs_check();
		take_step(false);
		if(one_in(200)) compare();
	}
	compare();
	for(int i = 0; i < PROGRAMS; i++) gone(NULL, &programs[i]);
	gone(viewers, NULL);
	for(int i = 0; i < 64; i++) if(memories[i].ours != 0) failed("some memory's still shared");
	if(engines == 0 || engines_gone != engines) failed("an engine went, and nobody will look for another");
	if(slots_drawn == 0 || slots_sent == 0) failed("nothing went through shared memory");
	if(windows != NULL || compared == 0 || events == 0 || agains == 0 || pastes == 0 || fulls == 0 || waited == 0 || typed == 0) failed("nothing was tried, or a window is left");
	printf("session: PASS (%u frames, %u events, and %u windows were the same)\n", (unsigned)frames, (unsigned)events, (unsigned)compared);
	return 0;
}
