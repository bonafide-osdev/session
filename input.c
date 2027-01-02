//              ---- input.c ----
// this source code (making up part of the session)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// Keys and the mouse. Each viewer can have its own, but programs only see one of each: those of whichever was used last.
// That one also says how large windows are. When another is used, what's held on the old one is let go first

#include "string.h"
#include "sys/os.h"
#include "con/evdev.h"
#include "con/keys.h"

#include "session.h"

#define BUTTONS 5 // (Linux's numbers for them start with 0x110)
#define FIRST_BUTTON 0x110

static struct viewer *control = NULL; // (NULL: nobody's used any yet)

// (in hundredths of a second)
#define AGAIN_FIRST 40
#define AGAIN_NEXT 4

static void tell(const struct window *w, u32 what, u32 number, u32 pressed, int x, int y, bool needed){
	const session_event e = {
		{ SESSION_EVENT, sizeof(e) - sizeof(e.header) }, w->number, what, number, pressed, x, y, w->used.modifiers,
	};
	program_event(w->program, &e, needed);
}

static bool keys_held(const struct window *w){
	static const u8 none[sizeof(w->used.held)];
	return memcmp(w->used.held, none, sizeof(none)) != 0;
}

static void release_keys(struct window *w){
	struct used *u = &w->used;
	for(int key = 0; key < 256; key++){
		if(u->held[key / 8] >> (key % 8) & 1){
			tell(w, SESSION_EVENT_KEY, key, false, 0, 0, true);
		}
	}
	memset(u->held, 0, sizeof(u->held));
	u->again = 0;
}

static void leave(struct window *w){
	struct used *u = &w->used;
	for(int i = 0; i < BUTTONS; i++){
		if(u->buttons >> i & 1){
			tell(w, SESSION_EVENT_BUTTON, i, false, u->x, u->y, true);
		}
	}
	u->buttons = 0;
	if(u->mouse){
		u->mouse = false;
		tell(w, SESSION_EVENT_GONE, 0, false, 0, 0, true);
	}
}

static void set_keyboard(struct window *w, bool has){
	if(w->keyboard != has){
		if(!has){
			release_keys(w);
			w->used.modifiers = 0;
		}
		w->keyboard = has;
		tell(w, SESSION_EVENT_KEYBOARD, 0, has, 0, 0, true);
	}
}

static void take_control(struct viewer *v){
	if(control != v){
		for(struct window *w = windows; w != NULL; w = w->next){
			release_keys(w);
			leave(w);
			set_keyboard(w, false);
			w->used.modifiers = 0;
		}
		control = v;
		for(struct window *w = windows; w != NULL && v != NULL; w = w->next){
			const struct view *view = view_of(v, w);
			if(view != NULL && view->active){ // (it won't say so again)
				set_keyboard(w, true);
			}
		}
	}
}

void input_forget_viewer(const struct viewer *v){
	if(control == v){
		take_control(NULL);
	}
}

// ---- Keys ----
// USB's number for one of Linux's (0: it hasn't got one)
static u8 key_of(u32 number){
	for(int key = 1; key < 256; key++){
		if(evdev_numbers[key] == number && number != 0){
			return key;
		}
	}
	return 0;
}

static u32 modifiers_of(const struct xwm_input_key *m){
	enum { shift = 0x01, lock = 0x02, ctrl = 0x04, alt = 0x08, num_lock = 0x10, super = 0x40 }; // (as keymaps have them)
	const u32 down = m->mods_depressed | m->mods_latched | m->mods_locked;
	return ((down & shift) ? SESSION_MODIFIER_SHIFT : 0) | ((down & ctrl) ? SESSION_MODIFIER_CTRL : 0) |
		((down & alt) ? SESSION_MODIFIER_ALT : 0) | ((down & super) ? SESSION_MODIFIER_SUPER : 0) |
		((down & lock) ? SESSION_MODIFIER_CAPS_LOCK : 0) | ((down & num_lock) ? SESSION_MODIFIER_NUM_LOCK : 0);
}

static void on_key(struct viewer *v, struct window *w, const struct xwm_input_key *m){
	struct used *u = &w->used;
	const bool only_modifiers = m->key == XWM_KEY_MODIFIERS_ONLY;
	const u8 key = only_modifiers ? 0 : key_of(m->key), bit = 1 << (key % 8);
	if(key != 0 && m->state != 0){
		take_control(v);
	}
	if(control != v){
		return;
	}
	if(only_modifiers || m->mods_depressed != 0 || m->mods_locked != 0){ // (some only say so by themselves)
		w->used.modifiers = modifiers_of(m);
	}
	if(key == 0){
		return;
	}
	if(m->state != 0){
		u->held[key / 8] |= bit;
		tell(w, SESSION_EVENT_KEY, key, true, 0, 0, false);
		if(key < KEY_LEFT_CTRL && key != KEY_CAPS_LOCK && key != KEY_NUM_LOCK){ // (not those that only change the others)
			u->again = key;
			get_time(&u->again_at);
			u->again_at += AGAIN_FIRST;
		}
	}else if(u->held[key / 8] & bit){
		u->held[key / 8] &= ~bit;
		tell(w, SESSION_EVENT_KEY, key, false, 0, 0, true);
		u->again = (u->again == key) ? 0 : u->again;
	}
}

bool input_again(void){
	bool any = false;
	u64 now = 0;
	get_time(&now);
	for(struct window *w = windows; w != NULL; w = w->next){
		struct used *u = &w->used;
		if(u->again != 0 && now >= u->again_at){
			u->again_at = now + AGAIN_NEXT;
			if(program_idle(w->program)){ // (or it would still be doing them after the key's let go)
				tell(w, SESSION_EVENT_KEY, u->again, SESSION_KEY_AGAIN, 0, 0, false);
			}
		}
		any = any || u->again != 0;
	}
	return any;
}

// ---- The mouse ----
static void on_button(struct window *w, u32 number, bool pressed){
	struct used *u = &w->used;
	const u32 button = number - FIRST_BUTTON;
	if(button >= BUTTONS || (!pressed && !(u->buttons >> button & 1))){
		return;
	}
	u->buttons = pressed ? (u->buttons | 1u << button) : (u->buttons & ~(1u << button));
	tell(w, SESSION_EVENT_BUTTON, button, pressed, u->x, u->y, !pressed);
}

static bool anything_held(void){
	for(const struct window *w = windows; w != NULL; w = w->next){
		if(keys_held(w) || w->used.buttons != 0){
			return true;
		}
	}
	return false;
}

static void on_pointer(struct viewer *v, struct window *w, const struct xwm_input_ptr *m, const struct xwm_ptr_scroll *scroll){
	const u32 type = m->event_type;
	struct used *u = &w->used;
	// (moving one around doesn't take over from someone who's holding something)
	if(control != v && anything_held() && !(type == XWM_PTR_BUTTON && m->button_state != 0)){
		return;
	}
	if(type == XWM_PTR_LEAVE){
		if(control == v){
			leave(w);
		}
		return;
	}
	take_control(v);
	if(type != XWM_PTR_SCROLL){
		const int x = m->x >> 8, y = m->y >> 8; // (it has 8 bits after the point)
		const bool moved = !u->mouse || x != u->x || y != u->y;
		u->mouse = true;
		u->x = x;
		u->y = y;
		if(moved){
			tell(w, SESSION_EVENT_MOVE, 0, false, x, y, false);
		}
	}
	if(type == XWM_PTR_BUTTON){
		on_button(w, m->button, m->button_state != 0);
	}else if(scroll != NULL){
		int turned[2] = { 0, 0 }; // (down, and to the right)
		for(int i = 0; i < 2; i++){
			// (a wheel says how far in the first of these. What doesn't have notches only has the second, about 15 for each)
			if(scroll->flags & (XWM_SCROLL_VALUE120 << i)){
				turned[i] = scroll->value120[i];
			}else if(scroll->flags & (XWM_SCROLL_VALUE << i)){
				turned[i] = scroll->value[i] / 32;
			}
		}
		if(turned[0] != 0 || turned[1] != 0){
			tell(w, SESSION_EVENT_WHEEL, 0, false, turned[1], turned[0], false);
		}
	}
}

// ---- What size windows are, and who the keyboard is for ----
static void on_configure(struct viewer *v, struct window *w, const struct xwm_surface_configure *m){
	enum { fullscreen = 2, activated = 4 }; // (as xdg_toplevel has them)
	const bool active = m->state & xwm_configure_state_bit(activated);
	struct view *view = view_of(v, w);
	if(view != NULL){
		view->active = active;
	}
	if(active){
		take_control(v);
	}
	if(control != NULL && control != v){
		return;
	}
	set_keyboard(w, active);
	// (it often only says what size it's showing, which the program could have changed since then)
	const bool full = (m->state & xwm_configure_state_bit(fullscreen)) != 0, same = view == NULL || !view->filled || full == w->full;
	if(view != NULL && m->width > 0 && m->height > 0 && m->width <= SESSION_SIZE_MAX && m->height <= SESSION_SIZE_MAX &&
			(m->width != view->width || m->height != view->height || !same)){
		w->full = same ? w->full : full;
		view->width = m->width;
		view->height = m->height;
		tell(w, SESSION_EVENT_SIZE, 0, w->full, m->width, m->height, true);
	}
}

void input_message(struct viewer *v, u32 type, const u8 *message, size_t size){
	union {
		u32 id; // (they all start with this)
		struct xwm_input_key key;
		struct {
			struct xwm_input_ptr pointer;
			struct xwm_ptr_scroll scroll;
		} __attribute__((packed)) p;
		struct xwm_surface_configure configure;
	} m;
	memset(&m, 0, sizeof(m));
	memcpy(&m, message, (size < sizeof(m)) ? size : sizeof(m));
	struct window *w = (size >= sizeof(m.id)) ? window_with_id(m.id) : NULL;
	struct view *view = (w != NULL) ? view_of(v, w) : NULL;
	if(view == NULL || !view->told){
		return; // (it could have closed just then)
	}
	if(type == XWM_MSG_INPUT_KEY && size >= sizeof(m.key)){
		on_key(v, w, &m.key);
	}else if(type == XWM_MSG_INPUT_PTR && size >= sizeof(m.p.pointer)){
		on_pointer(v, w, &m.p.pointer, (m.p.pointer.event_type == XWM_PTR_SCROLL && size >= sizeof(m.p)) ? &m.p.scroll : NULL);
	}else if(type == XWM_MSG_SURFACE_CONFIGURE && size >= sizeof(m.configure)){
		on_configure(v, w, &m.configure);
	}else if(type == XWM_MSG_SURFACE_CLOSE){
		tell(w, SESSION_EVENT_CLOSE, 0, false, 0, 0, true);
	}
}
