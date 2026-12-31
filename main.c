//              ---- main.c ----
// this source code (making up part of the session)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// A user's windows, which stay whatever is showing them. The first of their programs that wants one starts this

#include <pthread.h>

#include "stdlib.h"
#include "string.h"
#include "sys/os.h"
#include "extra/diag.h"
#include "auth/auth.h"
#include "vfs/file.h"

#include "session.h"

// Any of the packets that auth, a program or a viewer sends
union packet {
	graphics_packet header; // (auth's is the same)
	graphics_data data;
	u8 data_room[sizeof(graphics_data) + GRAPHICS_DATA_MAX];
	u8 text_room[sizeof(session_text) + SESSION_TEXT];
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

// ---- Time ----
// A thread sends us a message every TICK, but only while a key's held. It waits for us to ask for each. (That isn't with a
// message, as we get every one that's for this program)
#define TICK 20 // (ms)
static cap_id ticks[2]; // (ours, and the thread's)
static bool tick_asked = false; // (tick_lock is for this)
static pthread_mutex_t tick_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t tick_wanted = PTHREAD_COND_INITIALIZER;

static bool ticking = false; // one's on its way

static void *send_ticks(void *unused){
	(void)unused;
	while(1){
		char nothing = 0;
		pthread_mutex_lock(&tick_lock);
		while(!tick_asked){
			pthread_cond_wait(&tick_wanted, &tick_lock);
		}
		tick_asked = false;
		pthread_mutex_unlock(&tick_lock);
		thread_sleep(TICK);
		ipc_reply(ticks[1], &nothing, sizeof(nothing), NULL, 0);
	}
	return NULL;
}

static void ticks_start(void){
	pthread_t thread;
	if(!create_cap((cap_id){ 0 }, ticks) || pthread_create(&thread, NULL, send_ticks, NULL) != 0){
		printf("SESSION: keys that are held won't repeat\n");
		ticking = true; // (so it isn't asked)
	}
}

static void ticks_update(void){
	if(!ticking && input_again()){
		ticking = true;
		pthread_mutex_lock(&tick_lock);
		tick_asked = true;
		pthread_cond_signal(&tick_wanted);
		pthread_mutex_unlock(&tick_lock);
	}
}

// Some can come while we wait for something else from auth. (They have to be known before they say anything)
static void clients_kept(void){
	for(auth_service_cap kept; auth_kept_client(&kept);){
		client_add(kept.cap);
	}
}

int main(void){
	set_description("session");
	if(!auth_init_connect() || !auth_offer_service(SESSION_SERVICE)){
		return 1; // (there's one already: two programs can both find that there isn't one, and start it)
	}
	printf("SESSION: started\n");
	remote_start();
	vfs_files_for_libc();
	auth_restore_lock_time();
	ticks_start();
	clients_kept();
	bool used = false;
	while(!used || programs_any() || viewers_any(false)){
		static union packet p;
		cap_id from = { CAP_ALL };
		const size_t size = ipc_recv(&from, &p, sizeof(p), NULL, 0, true);
		if(size > 0 && from.id == ticks[0].id){
			ticking = false;
		}else if(size >= sizeof(p.header)){
			handle_message(from, &p, size);
		}else if(size == 0 && from.id != CAP_ALL){
			cap_gone(from);
		}else{
			yield(); // (NPM's doesn't wait)
		}
		clients_kept();
		used = used || programs_any() || viewers_any(false);
		programs_answer();
		programs_check();
		viewers_update();
		ticks_update();
	}
	printf("SESSION: nothing needs it any more\n");
	return 0;
}
