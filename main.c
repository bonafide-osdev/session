//              ---- main.c ----
// this source code (making up part of the session)
// is copyright 2026-2027 Scott Parlane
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

// This machine's screens should show the windows. (If it has any: it's only there in a graphics mode)
static void find_engine(void){
	if(!viewers_any(true)){
		const cap_id engine = auth_get_service(GRAPHICS_SERVICE);
		if(engine.id != CAP_ALL){
			viewer_add(engine, true);
		}
	}
}

static void client_add(cap_id cap){
	program_add(cap);
	find_engine();
}

// If it stops, it's started again. (It isn't if that happens too often, but someone could do it later)
#define ENGINE_SOON 1000 // (100ths of a second, as these all are) how long that could take
#define LOOK_SOON 50 // how often to look for it until then
#define LOOK_LATER 500 // and after that
static u64 engine_gone_at = 0; // (0: it hasn't)
static u64 looked_at = 0;

static u64 now(void){
	u64 time = 0;
	get_time(&time);
	return time;
}

void engine_gone(void){
	engine_gone_at = looked_at = now();
}

bool engine_expected(void){
	return engine_gone_at != 0 && now() - engine_gone_at < ENGINE_SOON;
}

static void look_for_engine(void){
	if(engine_gone_at != 0 && now() - looked_at >= (engine_expected() ? LOOK_SOON : LOOK_LATER)){
		looked_at = now();
		find_engine();
	}
	if(viewers_any(true)){
		engine_gone_at = 0;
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
// A thread sends us a message every TICK, but only while a key's held (or a slower one, if we're looking for the graphics engine). It waits for us to ask for each. (That isn't with a
// message, as we get every one that's for this program)
#define TICK 20 // (ms)
#define TICK_ENGINE 500
static cap_id ticks[2]; // (ours, and the thread's)
static bool tick_asked = false; // (tick_lock is for these)
static u32 tick_time = TICK;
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
		const u32 time = tick_time;
		pthread_mutex_unlock(&tick_lock);
		thread_sleep(time);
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
	const bool again = input_again();
	if(!ticking && (again || engine_gone_at != 0)){
		ticking = true;
		pthread_mutex_lock(&tick_lock);
		tick_asked = true;
		tick_time = again ? TICK : TICK_ENGINE;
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
			look_for_engine();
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
