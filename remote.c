//              ---- remote.c ----
// this source code (making up part of the session)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

#include <unistd.h>

#include "loader/start.h"

void remote_start(void);

// The user's other machines can have wanted to see these windows. (It ends again if that isn't on, or if it's running already)
void remote_start(void){
	char name[] = "remote", what[] = "serve", *arguments[] = { name, what };
	program_run_with(&(program_details){ .name = "remote", .count = 2, .arguments = arguments, .environment = environ, .files = "" }, NULL);
}
