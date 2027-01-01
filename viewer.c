//              ---- viewer.c ----
// this source code (making up part of the session)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// Whatever shows the windows: the graphics engine, and any others. We keep what each still has to be told, and not the
// messages themselves. So one that's slow gets how things are when it's ready, and doesn't hold up the others or use any
// more memory

#include "stdlib.h"
#include "string.h"
#include "sys/os.h"
#include "extra/diag.h"

#include "session.h"

#define ENOUGH 16384 // when there's this much to send, more can wait
#define ENOUGH_SHARED 65536 // (if it's in memory that we share)
#define SLICE 16384 // about how many bytes of pixels are in one message
#define PIXEL_FORMAT 1 // (WL_SHM_FORMAT_XRGB8888)

static struct viewer *viewers = NULL;

struct viewer *viewer_find(cap_id cap){
	struct viewer *v = viewers;
	while(v != NULL && v->cap.id != cap.id){
		v = v->next;
	}
	return v;
}

bool viewers_any(bool engine){
	for(const struct viewer *v = viewers; v != NULL; v = v->next){
		if(v->engine == engine && !v->bad){
			return true;
		}
	}
	return false;
}

const struct viewer *viewer_ready(void){
	const struct viewer *v = viewers;
	while(v != NULL && (v->width == 0 || v->bad)){
		v = v->next;
	}
	return v;
}

static void bad(struct viewer *v, const char *why){
	if(!v->bad){
		printf("SESSION: a viewer %s\n", why);
	}
	v->bad = true;
}

// ---- What each has to be told ----
struct view *view_of(struct viewer *v, const struct window *w){
	struct view *view = v->views;
	while(view != NULL && view->window != w){
		view = view->next;
	}
	return view;
}

static void add_view(struct viewer *v, struct window *w){
	struct view *view = calloc(1, sizeof(*view));
	if(view == NULL){
		bad(v, "needs more memory than there is");
		return;
	}
	view->window = w;
	view->id = w->id;
	view->whole = true;
	view->filled = !w->full;
	view->width = w->picture.width;
	view->height = w->picture.height;
	view->next = v->views;
	v->views = view;
}

void viewers_window(struct window *w){
	for(struct viewer *v = viewers; v != NULL; v = v->next){
		add_view(v, w);
	}
}

void viewers_changed(const struct window *w, const struct parts *parts){
	for(struct viewer *v = viewers; v != NULL; v = v->next){
		struct view *view = view_of(v, w);
		if(view != NULL && parts == NULL){
			view->whole = true;
			view->row = 0;
			view->parts.count = 0;
		}
		// (what comes after the rows that have been sent will be right by then)
		for(int i = 0; view != NULL && parts != NULL && (!view->whole || view->row > 0) && i < parts->count; i++){
			parts_add(&view->parts, parts->part[i]);
		}
	}
}

void viewers_title(const struct window *w){
	for(struct viewer *v = viewers; v != NULL; v = v->next){
		struct view *view = view_of(v, w);
		if(view != NULL){
			view->titled = false;
		}
	}
}

void viewers_limits(const struct window *w){
	for(struct viewer *v = viewers; v != NULL; v = v->next){
		struct view *view = view_of(v, w);
		if(view != NULL){
			view->limited = false;
		}
	}
}

void viewers_full(const struct window *w){
	for(struct viewer *v = viewers; v != NULL; v = v->next){
		struct view *view = view_of(v, w);
		if(view != NULL){
			view->filled = false;
		}
	}
}

void viewers_window_gone(const struct window *w){
	for(struct viewer *v = viewers; v != NULL; v = v->next){
		struct view *view = view_of(v, w);
		if(view != NULL){
			view->window = NULL;
		}
	}
}

void viewer_add(cap_id cap, bool engine){
	const struct xwm_hello hello = { .version = XWM_PROTOCOL_VERSION, .session_name = "BFOS", .min_version = XWM_FRAME_BANDS_VERSION };
	const struct xwm_msg_header header = { XWM_MSG_HELLO, sizeof(hello) };
	struct viewer *v = calloc(1, sizeof(*v));
	if(v == NULL){
		printf("SESSION: no memory for a viewer\n");
		cap_destroy(cap);
		return;
	}
	v->cap = cap;
	v->engine = engine;
	v->next = viewers;
	viewers = v;
	memcpy(v->out, &header, sizeof(header));
	memcpy(v->out + sizeof(header), &hello, sizeof(hello));
	v->out_length = sizeof(header) + sizeof(hello);
	for(struct window *w = windows; w != NULL; w = w->next){
		add_view(v, w);
	}
}

void viewer_gone(struct viewer *v){
	struct viewer **at = &viewers;
	while(*at != v){
		at = &(*at)->next;
	}
	*at = v->next;
	input_forget_viewer(v);
	if(v->engine){ // (we can find that out by sending it something, before we're told)
		engine_gone();
	}
	while(v->views != NULL){
		struct view *view = v->views;
		v->views = view->next;
		free(view);
	}
	if(v->shared != NULL){
		cap_destroy(v->shared_cap);
	}
	cap_destroy(v->cap);
	free(v);
}

// ---- Telling them ----
static void add_bytes(struct viewer *v, const void *data, size_t size){
	memcpy(v->out + v->out_length, data, size); // (there's always room: see ENOUGH)
	v->out_length += size;
}

static void say(struct viewer *v, u32 type, const void *payload, size_t size){
	const struct xwm_msg_header header = { type, size };
	add_bytes(v, &header, sizeof(header));
	add_bytes(v, payload, size);
}

// Some rows of its picture. (A row fits in what's left of out, whatever its width)
static int say_rows(struct viewer *v, const struct view *view, struct part p, bool band){
	const draw_picture *from = &view->window->picture;
	const size_t row = p.width * sizeof(draw_colour);
	const int most = (SLICE > row) ? SLICE / row : 1, rows = (p.height < most) ? p.height : most;
	const struct xwm_frame f = {
		.surface_id = view->id, .width = from->width, .height = from->height, .format = PIXEL_FORMAT,
		.encoding = XWM_ENC_RAW | (band ? XWM_FRAME_BAND : 0), .num_rects = 1, .pixel_data_bytes = rows * row, .buffer_scale = 1,
	};
	const struct xwm_rect r = { p.x, p.y, p.width, rows };
	const struct xwm_msg_header header = { XWM_MSG_FRAME, sizeof(f) + sizeof(r) + rows * row };
	add_bytes(v, &header, sizeof(header));
	add_bytes(v, &f, sizeof(f));
	add_bytes(v, &r, sizeof(r));
	for(int y = 0; y < rows; y++){
		add_bytes(v, from->pixels + (size_t)(p.y + y) * from->row + p.x, row);
	}
	return rows;
}

static void say_new(struct viewer *v, struct view *view){
	const struct window *w = view->window;
	const struct xwm_surface_new new = {
		.surface_id = view->id, .width = w->picture.width, .height = w->picture.height, .format = PIXEL_FORMAT, .role = XWM_SURFACE_ROLE_TOPLEVEL,
	};
	const struct xwm_surface_decoration frame = { view->id, XWM_DECORATION_SERVER_SIDE };
	say(v, XWM_MSG_SURFACE_NEW, &new, sizeof(new));
	say(v, XWM_MSG_SURFACE_DECORATION, &frame, sizeof(frame));
	view->told = true;
}

// The next thing that it needs about this window. false: there isn't anything
static bool say_next(struct viewer *v, struct view *view){
	const struct window *w = view->window;
	if(!view->told){
		if(!w->shown){
			return false;
		}
		say_new(v, view);
	}else if(!view->titled){
		struct xwm_surface_title t = { .surface_id = view->id };
		memcpy(t.title, w->title, sizeof(w->title));
		say(v, XWM_MSG_SURFACE_TITLE, &t, sizeof(t));
		view->titled = true;
	}else if(!view->limited){
		say(v, XWM_MSG_SURFACE_SIZE_LIMITS, &w->limits, sizeof(w->limits));
		view->limited = true;
	}else if(w->drawing){
		return false;
	}else if(view->whole){
		view->row += say_rows(v, view, (struct part){ 0, view->row, w->picture.width, w->picture.height - view->row }, true);
		view->whole = view->row < w->picture.height;
		if(!view->whole){
			view->width = w->picture.width;
			view->height = w->picture.height;
		}
	}else if(!view->filled){ // (it has a picture by now, so there's a size for it to go back to)
		const struct xwm_surface_fullscreen full = { view->id, w->full };
		say(v, XWM_MSG_SURFACE_FULLSCREEN, &full, sizeof(full));
		view->filled = true;
	}else if(view->parts.count > 0){
		struct part *p = &view->parts.part[0];
		const int rows = say_rows(v, view, *p, false);
		p->y += rows;
		p->height -= rows;
		if(p->height == 0){
			*p = view->parts.part[--view->parts.count];
		}
	}else{
		return false;
	}
	return true;
}

// Find something to say. Each window gets a turn, so that one that's always changing doesn't hold up the others
static bool fill(struct viewer *v){
	for(struct view **at = &v->views; *at != NULL; at = &(*at)->next){
		struct view *view = *at;
		if(view->window == NULL){
			const struct xwm_surface_del del = { view->id };
			if(view->told){
				say(v, XWM_MSG_SURFACE_DEL, &del, sizeof(del));
			}
			*at = view->next;
			free(view);
			return true;
		}
		if(say_next(v, view)){
			struct view **end = at;
			*at = view->next;
			while(*end != NULL){
				end = &(*end)->next;
			}
			*end = view;
			view->next = NULL;
			return true;
		}
	}
	return false;
}

// The graphics engine is always on this machine, so what's long can be in memory that we share. (It says if it can some time
// after this)
static void ask_to_share(struct viewer *v){
	graphics_packet m = { GRAPHICS_SHARE, 0 };
	if(v->engine && !v->asked && v->out_length > GRAPHICS_DATA_MAX){
		v->asked = ipc_reply(v->cap, &m, sizeof(m), NULL, 0);
	}
}

// The next part of what there is
static bool send(struct viewer *v){
	const size_t most = (v->shared != NULL) ? GRAPHICS_SLOT_SIZE : GRAPHICS_DATA_MAX, left = v->out_length - v->out_at;
	const size_t size = (left < most) ? left : most;
	const u8 *from = v->out + v->out_at;
	v->out_at += size;
	if(v->shared != NULL){ // (each slot is used in turn, so this one's been dealt with)
		graphics_data_shared m = { { GRAPHICS_DATA_SHARED, sizeof(m) - sizeof(m.header) }, v->slot, size };
		memcpy(v->shared + v->slot * GRAPHICS_SLOT_SIZE, from, size);
		v->slot = (v->slot + 1) % GRAPHICS_SLOTS;
		return ipc_reply(v->cap, &m, sizeof(m), NULL, 0);
	}
	struct {
		graphics_packet header;
		u8 data[GRAPHICS_DATA_MAX];
	} m;
	m.header = (graphics_packet){ GRAPHICS_DATA, size };
	memcpy(m.data, from, size);
	return ipc_reply(v->cap, &m, sizeof(m.header) + size, NULL, 0);
}

static void update(struct viewer *v){
	while(!v->bad && v->waiting < GRAPHICS_DATA_WAITING){
		if(v->out_at == v->out_length){
			v->out_at = v->out_length = 0;
			while(v->attached && v->out_length < ((v->shared != NULL) ? ENOUGH_SHARED : ENOUGH) && fill(v));
		}
		if(v->out_at == v->out_length){
			return;
		}
		ask_to_share(v);
		if(!send(v)){
			bad(v, "isn't there");
			return;
		}
		v->waiting++;
	}
}

void viewers_update(void){
	struct viewer *next;
	for(struct viewer *v = viewers; v != NULL; v = next){
		next = v->next;
		update(v);
		if(v->bad){
			viewer_gone(v);
		}
	}
}

// ---- What they say ----
static void message(struct viewer *v, u32 type, const u8 *data, size_t size){
	if(type == XWM_MSG_ATTACH_ACK){
		struct xwm_attach_ack ack = { XWM_PROTOCOL_MIN_VERSION };
		if(size >= sizeof(ack)){
			memcpy(&ack, data, sizeof(ack));
		}
		// (what we send is the same for all of the versions that it can be)
		if(xwm_agree_version(XWM_FRAME_BANDS_VERSION, XWM_PROTOCOL_VERSION, 0, ack.version) == 0){
			bad(v, "has another version of the protocol");
		}
		v->attached = true;
	}else if(!v->attached){
		bad(v, "didn't say which version it has");
	}else if(type == XWM_MSG_VIEWER_OUTPUT && size >= sizeof(struct xwm_viewer_output)){
		struct xwm_viewer_output o;
		memcpy(&o, data, sizeof(o));
		if(o.width > 0 && o.height > 0){
			v->width = o.width;
			v->height = o.height;
		}
	}else{
		input_message(v, type, data, size);
	}
}

// Its messages can be in any number of pieces. We only need the start of each
static void take(struct viewer *v, const u8 *data, size_t size){
	const size_t header = sizeof(v->in.header);
	while(size > 0 && !v->bad){
		size_t part;
		if(v->in.got < header){
			part = (header - v->in.got < size) ? header - v->in.got : size;
			memcpy((u8 *)&v->in.header + v->in.got, data, part);
		}else{
			const size_t at = v->in.got - header, left = v->in.header.payload_length - at;
			part = (left < size) ? left : size;
			if(at < VIEWER_KEEP){
				memcpy(v->in.message + at, data, (VIEWER_KEEP - at < part) ? VIEWER_KEEP - at : part);
			}
		}
		data += part;
		size -= part;
		v->in.got += part;
		if(v->in.got >= header && v->in.header.payload_length > XWM_MAX_VIEWER_PAYLOAD){
			bad(v, "said something that's too long");
		}else if(v->in.got >= header && v->in.got - header == v->in.header.payload_length){
			const size_t length = v->in.header.payload_length;
			v->in.got = 0;
			message(v, v->in.header.msg_type, v->in.message, (length < VIEWER_KEEP) ? length : VIEWER_KEEP);
		}
	}
}

void viewer_packet(struct viewer *v, const graphics_data *p, size_t size){
	graphics_packet taken = { GRAPHICS_TAKEN, 0 };
	if(p->header.type == GRAPHICS_TAKEN && v->waiting > 0){
		v->waiting--;
	}else if(p->header.type == GRAPHICS_DATA && p->header.data_length == size - sizeof(p->header)){
		take(v, p->data, p->header.data_length);
		if(!v->bad && !ipc_reply(v->cap, &taken, sizeof(taken), NULL, 0)){
			bad(v, "isn't there");
		}
	}else if(p->header.type == GRAPHICS_SHARED && size == sizeof(graphics_shared) && v->engine && v->asked && v->shared == NULL){
		v->shared = graphics_shared_memory((const graphics_shared *)p);
		v->shared_cap = ((const graphics_shared *)p)->cap;
	}else{
		bad(v, "said something that isn't in the protocol");
	}
}
