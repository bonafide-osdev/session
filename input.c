//              ---- input.c ----
// this source code (making up part of the session)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// Keys and the mouse. Each viewer can have its own, but programs only see one of each: those of whichever was used last.
// That one also says how large windows are. When another is used, what's held on the old one is let go first

#include "string.h"
#include "con/evdev.h"

#include "session.h"

#define BUTTONS 5 // (Linux's numbers for them start with 0x110)
#define FIRST_BUTTON 0x110

static struct viewer *control = NULL; // (NULL: nobody's used any yet)
static struct window *keys_for = NULL; // what the keys that are held were for
static u8 held[256 / 8];
static struct window *over = NULL; // where the mouse is
static u32 buttons = 0;
static int at_x, at_y;
static u32 modifiers = 0;

static void tell(const struct window *w, u32 what, u32 number, bool pressed, int x, int y, bool needed){
	const session_event e = {
		{ SESSION_EVENT, sizeof(e) - sizeof(e.header) }, w->number, what, number, pressed, x, y, modifiers,
	};
	program_event(w->program, &e, needed);
}

static void release_keys(void){
	for(int key = 0; key < 256 && keys_for != NULL; key++){
		if(held[key / 8] >> (key % 8) & 1){
			tell(keys_for, SESSION_EVENT_KEY, key, false, 0, 0, true);
		}
	}
	memset(held, 0, sizeof(held));
	keys_for = NULL;
}

static void leave(void){
	for(int i = 0; i < BUTTONS && over != NULL; i++){
		if(buttons >> i & 1){
			tell(over, SESSION_EVENT_BUTTON, i, false, at_x, at_y, true);
		}
	}
	if(over != NULL){
		tell(over, SESSION_EVENT_GONE, 0, false, 0, 0, true);
	}
	over = NULL;
	buttons = 0;
}

static void set_keyboard(struct window *w, bool has){
	if(w->keyboard != has){
		w->keyboard = has;
		tell(w, SESSION_EVENT_KEYBOARD, 0, has, 0, 0, true);
	}
}

static void take_control(struct viewer *v){
	if(control != v){
		release_keys();
		leave();
		for(struct window *w = windows; w != NULL; w = w->next){
			set_keyboard(w, false);
		}
		modifiers = 0;
		control = v;
	}
}

void input_forget_viewer(const struct viewer *v){
	if(control == v){
		take_control(NULL);
	}
}

void input_forget_window(const struct window *w){
	if(keys_for == w){
		keys_for = NULL;
		memset(held, 0, sizeof(held));
	}
	if(over == w){
		over = NULL;
		buttons = 0;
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

static void set_modifiers(const struct xwm_input_key *m){
	enum { shift = 0x01, lock = 0x02, ctrl = 0x04, alt = 0x08, num_lock = 0x10, super = 0x40 }; // (as keymaps have them)
	const u32 down = m->mods_depressed | m->mods_latched | m->mods_locked;
	modifiers = ((down & shift) ? SESSION_MODIFIER_SHIFT : 0) | ((down & ctrl) ? SESSION_MODIFIER_CTRL : 0) |
		((down & alt) ? SESSION_MODIFIER_ALT : 0) | ((down & super) ? SESSION_MODIFIER_SUPER : 0) |
		((down & lock) ? SESSION_MODIFIER_CAPS_LOCK : 0) | ((down & num_lock) ? SESSION_MODIFIER_NUM_LOCK : 0);
}

static void on_key(struct viewer *v, struct window *w, const struct xwm_input_key *m){
	const bool only_modifiers = m->key == XWM_KEY_MODIFIERS_ONLY;
	const u8 key = only_modifiers ? 0 : key_of(m->key), bit = 1 << (key % 8);
	if(key != 0 && m->state != 0){
		take_control(v);
	}
	if(control != v){
		return;
	}
	if(only_modifiers || m->mods_depressed != 0 || m->mods_locked != 0){ // (some only say so by themselves)
		set_modifiers(m);
	}
	if(key == 0){
		return;
	}
	if(m->state != 0){
		if(keys_for != w){
			release_keys();
		}
		keys_for = w;
		held[key / 8] |= bit;
		tell(w, SESSION_EVENT_KEY, key, true, 0, 0, false);
	}else if(keys_for == w && (held[key / 8] & bit)){
		held[key / 8] &= ~bit;
		tell(w, SESSION_EVENT_KEY, key, false, 0, 0, true);
	}
}

// ---- The mouse ----
static void on_button(struct viewer *v, struct window *w, u32 number, bool pressed){
	const u32 button = number - FIRST_BUTTON;
	if(button >= BUTTONS || (!pressed && (over != w || !(buttons >> button & 1)))){
		return;
	}
	if(pressed && (over != w || control != v)){
		return; // (it didn't say that it was in there)
	}
	buttons = pressed ? (buttons | 1u << button) : (buttons & ~(1u << button));
	tell(w, SESSION_EVENT_BUTTON, button, pressed, at_x, at_y, !pressed);
}

static void on_pointer(struct viewer *v, struct window *w, const struct xwm_input_ptr *m, const struct xwm_ptr_scroll *scroll){
	const u32 type = m->event_type;
	// (moving one around doesn't take over from someone who's holding something)
	const bool busy = control != v && (keys_for != NULL || buttons != 0);
	if(busy && !(type == XWM_PTR_BUTTON && m->button_state != 0)){
		return;
	}
	if(type == XWM_PTR_LEAVE){
		if(control == v && over == w){
			leave();
		}
		return;
	}
	take_control(v);
	if(type != XWM_PTR_SCROLL){
		const int x = m->x >> 8, y = m->y >> 8; // (it has 8 bits after the point)
		const bool moved = over != w || x != at_x || y != at_y;
		if(over != w){
			leave();
			over = w;
		}
		at_x = x;
		at_y = y;
		if(moved){
			tell(w, SESSION_EVENT_MOVE, 0, false, x, y, false);
		}
	}
	if(type == XWM_PTR_BUTTON){
		on_button(v, w, m->button, m->button_state != 0);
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
	enum { activated = 4 }; // (as xdg_toplevel has them)
	const bool active = m->state & xwm_configure_state_bit(activated);
	struct view *view = view_of(v, w);
	if(active){
		take_control(v);
	}
	if(control != NULL && control != v){
		return;
	}
	set_keyboard(w, active);
	// (it often only says what size it's showing, which the program could have changed since then)
	if(view != NULL && m->width > 0 && m->height > 0 && m->width <= SESSION_SIZE_MAX && m->height <= SESSION_SIZE_MAX &&
			(m->width != view->width || m->height != view->height)){
		view->width = m->width;
		view->height = m->height;
		tell(w, SESSION_EVENT_SIZE, 0, false, m->width, m->height, true);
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
