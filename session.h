//              ---- session.h ----
// this source code (making up part of the session)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

#ifndef session_h
#define session_h

#include "sys/types.h"
#include "sys/cap.h"
#include "draw/draw.h"
#include "graphics/session.h"
#include "graphics/xwm.h"

#define WINDOWS 256 // the most that there can be
#define PIXELS (64 * 1024 * 1024) // and that they can have, for all of them

// ---- rects.c: which parts of a window have changed ----
#define RECTS 8
struct part {
	int x, y, width, height;
};
struct parts {
	int count;
	struct part part[RECTS];
};
void parts_add(struct parts *to, struct part p);

// ---- program.c ----
#define EVENTS 256 // the most that can wait for a program to take them
#define EVENTS_SPARE 64 // the last of those are only for what it has to know (a key being let go, say)

struct program {
	struct program *next;
	cap_id cap;
	bool hello; // it's said that (or it might not be a program)
	bool answered; // and it's been told what screen there is
	bool bad; // it's to be dropped
	cap_id shared_cap;
	const u8 *shared; // the memory that it can put pixels in (NULL: there isn't any)
	bool asked; // it's asked for that
	char *copying; // what it's copying, until it's all here
	u32 copy_total, copy_at;
	int waiting; // how many events it hasn't taken yet
	session_event events[EVENTS]; // what else there is to send, from first
	int first, count;
};
struct window;

struct program *program_find(cap_id cap);
// Someone has a cap for us. It could be a viewer: we find out from what it says first
void program_add(cap_id cap);
void program_packet(struct program *p, const void *packet, size_t size);
void program_gone(struct program *p);
bool programs_any(void);
// Something happened to one of its windows
void program_event(struct program *p, const session_event *e, bool needed);
// Has it dealt with all that it's been told ?
bool program_idle(const struct program *p);
// Tell those that are waiting to hear what screen there is, or that nothing will ever show their windows
void programs_answer(void);
// Drop those that are bad
void programs_check(void);

// ---- window.c ----
// What someone's doing in a window. There can be several people at one viewer, each using another window
struct used {
	u8 held[256 / 8]; // which keys are (a bit for each)
	u8 again; // the last of those that was pressed, if it still is (0: it isn't)
	u64 again_at; // when it's to be said again
	u32 modifiers; // SESSION_MODIFIER_*
	bool mouse; // it's in here
	u32 buttons;
	int x, y;
};

struct window {
	struct window *next;
	struct program *program;
	u32 number; // what it calls it
	u32 id; // and what viewers do
	draw_picture picture;
	bool drawing; // some of what it's drawn isn't to be seen yet
	bool shown; // it's shown something
	struct parts changed; // since it last did
	char title[64];
	struct xwm_surface_size_limits limits;
	bool keyboard; // it's been told that keys are for it
	bool full; // it has all of the screen (or it's to)
	struct used used;
};

extern struct window *windows;
struct window *window_of(const struct program *p, u32 number);
struct window *window_with_id(u32 id);
// What a program says about them. false: it can't say that
bool window_make(struct program *p, const session_window *m);
bool window_size(struct window *w, u32 width, u32 height);
bool window_draw(struct window *w, const session_draw *m, size_t pixels, bool fill);
bool window_draw_shared(struct window *w, const session_draw_shared *m);
void window_show(struct window *w);
void window_close(struct window *w);
void windows_gone(const struct program *p);

// Is this the program that's being used ?
bool program_has_keyboard(const struct program *p);

// ---- copy.c ----
// What was copied last. false: a program can't say that
bool copy_take(struct program *p, const session_text *m, size_t size);
bool copy_give(const struct program *p, const session_paste *m);

// ---- viewer.c ----
#define VIEWER_OUT (128 * 1024)
#define VIEWER_KEEP 256 // the most of a message that we need

// What a viewer knows about a window
struct view {
	struct view *next;
	struct window *window; // (NULL: it's gone, and the viewer has to be told)
	u32 id;
	bool told; // it knows that there is one
	bool titled, limited; // it has the last of these
	bool active; // the viewer's keyboard is for it
	bool filled; // and it knows if the window's to have all of the screen
	bool whole; // it needs all of the picture
	u32 row; // and this is where the rest of that starts
	struct parts parts; // or only these
	u32 width, height; // the last size that it was sent, or that it asked for
};

struct viewer {
	struct viewer *next;
	cap_id cap;
	bool engine; // it's this machine's graphics engine
	bool attached;
	bool bad;
	int width, height; // its screen (0: it hasn't said)
	int waiting; // how many packets it hasn't taken yet
	u8 out[VIEWER_OUT]; // what else there is to send
	size_t out_at, out_length; // (from one to the other)
	bool asked; // to share memory
	cap_id shared_cap;
	u8 *shared; // (NULL: we don't)
	u32 slot; // which is next
	struct view *views; // (the next one that gets a turn is first)
	struct { // the message that it's sending
		struct xwm_msg_header header;
		size_t got; // of that and then of the message
		u8 message[VIEWER_KEEP];
	} in;
};

struct viewer *viewer_find(cap_id cap);
void viewer_add(cap_id cap, bool engine);
void viewer_packet(struct viewer *v, const graphics_data *p, size_t size);
void viewer_gone(struct viewer *v);
// Is there one ? engine: that's the graphics engine, or that isn't
bool viewers_any(bool engine);
// The graphics engine has gone, so look for another
void engine_gone(void);
// There could be another soon
bool engine_expected(void);
// One whose screen's size is known (NULL: there isn't one yet)
const struct viewer *viewer_ready(void);
void viewers_window(struct window *w); // there's a new one
void viewers_changed(const struct window *w, const struct parts *parts); // these parts of it. (NULL: all of it, and its size)
void viewers_title(const struct window *w);
void viewers_limits(const struct window *w);
void viewers_full(const struct window *w);
void viewers_window_gone(const struct window *w);
struct view *view_of(struct viewer *v, const struct window *w);
// Send them what they need, as far as they have room for it, and drop those that are bad
void viewers_update(void);

// ---- input.c ----
// Any of the messages that aren't about the connection. (size: how much of it there is here)
void input_message(struct viewer *v, u32 type, const u8 *message, size_t size);
// Say again that a key is held, if it's time to. false: none is. (Or call this every few hundredths of a second)
bool input_again(void);
void input_forget_viewer(const struct viewer *v);

// ---- remote.c ----
void remote_start(void);

#endif
