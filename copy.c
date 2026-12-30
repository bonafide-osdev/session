//              ---- copy.c ----
// this source code (making up part of the session)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// The text that was copied last, for any of the user's windows

#include "stdlib.h"
#include "string.h"
#include "sys/os.h"

#include "session.h"

static char *text = NULL; // (NULL: nothing has been)
static u32 length = 0, number = 0;

bool program_has_keyboard(const struct program *p){
	const struct window *w = windows;
	while(w != NULL && !(w->program == p && w->keyboard)){
		w = w->next;
	}
	return w != NULL;
}

bool copy_take(struct program *p, const session_text *m, size_t size){
	if(size > SESSION_TEXT || m->total > SESSION_COPY_MAX || m->at > m->total || size > m->total - m->at){
		return false;
	}
	if(m->at == 0){
		free(p->copying);
		p->copying = malloc((size_t)m->total + 1); // (so it's never for nothing)
		p->copy_total = m->total;
		p->copy_at = 0;
	}else if(m->at != p->copy_at || m->total != p->copy_total || size == 0){
		return false;
	}
	if(p->copying != NULL){
		memcpy(p->copying + m->at, m->text, size);
	}
	p->copy_at += size;
	if(p->copy_at < p->copy_total){
		return true;
	}
	if(p->copying != NULL && program_has_keyboard(p)){
		free(text);
		text = p->copying;
		length = p->copy_total;
		number++;
	}else{
		free(p->copying);
	}
	p->copying = NULL;
	p->copy_at = p->copy_total = 0;
	return true;
}

bool copy_give(const struct program *p, const session_paste *m){
	static union {
		session_text m;
		u8 room[sizeof(session_text) + SESSION_TEXT];
	} answer;
	const bool can = text != NULL && program_has_keyboard(p);
	const u32 total = can ? length : 0, left = (m->at < total) ? total - m->at : 0;
	const size_t size = (left < SESSION_TEXT) ? left : SESSION_TEXT;
	answer.m = (session_text){
		.header = { SESSION_PASTED, sizeof(session_text) - sizeof(graphics_packet) + size }, .number = can ? number : 0, .total = total, .at = m->at,
	};
	if(size > 0){
		memcpy(answer.m.text, text + m->at, size);
	}
	return ipc_reply(p->cap, &answer, sizeof(session_text) + size, NULL, 0);
}
