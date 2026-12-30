//              ---- main.c ----
// this source code (making up part of the session)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// A user's windows, which stay whatever is showing them. The first of their programs that wants one starts this

#include "stdlib.h"
#include "string.h"
#include "sys/os.h"
#include "extra/diag.h"
#include "auth/auth.h"

#include "session.h"

// Any of the packets that auth, a program or a viewer sends
union packet {
	graphics_packet header; // (auth's is the same)
	graphics_data data;
	u8 data_room[sizeof(graphics_data) + GRAPHICS_DATA_MAX];
	u8 draw_room[sizeof(session_draw) + SESSION_PIXELS * sizeof(draw_colour)];
	struct {
		auth_packet header;
		auth_service_cap client;
	} auth;
};

// Someone's coming, so this machine's screens should show the windows. (If it has any: it's only there in a graphics mode)
static void client_add(cap_id cap){
	program_add(cap);
	if(!viewers_any(true)){
		const cap_id engine = auth_get_service(GRAPHICS_SERVICE);
		if(engine.id != CAP_ALL){
			viewer_add(engine, true);
		}
	}
}

static void handle_message(cap_id from, const union packet *p, size_t size){
	struct program *program = program_find(from);
	struct viewer *viewer = viewer_find(from);
	if(from.id == auth_get_cap().id){
		if(size == sizeof(p->auth) && p->header.type == AUTH_SERVICE_CAP){
			client_add(p->auth.client.cap);
		}
	}else if(program != NULL){
		program_packet(program, p, size);
	}else if(viewer != NULL){
		viewer_packet(viewer, &p->data, size);
	}
}

static void cap_gone(cap_id cap){
	struct program *program = program_find(cap);
	struct viewer *viewer = viewer_find(cap);
	if(program != NULL){
		program_gone(program);
	}else if(viewer != NULL){
		viewer_gone(viewer);
	}
}

int main(void){
	set_description("session");
	if(!auth_init_connect() || !auth_offer_service(SESSION_SERVICE)){
		return 1; // (there's one already: two programs can both find that there isn't one, and start it)
	}
	printf("SESSION: started\n");
	bool used = false;
	while(!used || programs_any() || viewers_any(false)){
		static union packet p;
		cap_id from = { CAP_ALL };
		const size_t size = ipc_recv(&from, &p, sizeof(p), NULL, 0, true);
		if(size >= sizeof(p.header)){
			handle_message(from, &p, size);
		}else if(size == 0 && from.id != CAP_ALL){
			cap_gone(from);
		}else{
			yield(); // (NPM's doesn't wait)
		}
		// (some can come while we wait for something else from auth)
		for(auth_service_cap kept; auth_kept_client(&kept);){
			client_add(kept.cap);
		}
		used = used || programs_any() || viewers_any(false);
		programs_answer();
		programs_check();
		viewers_update();
	}
	printf("SESSION: nothing needs it any more\n");
	return 0;
}
