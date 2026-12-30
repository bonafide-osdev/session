//              ---- rects.c ----
// this source code (making up part of the session)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// Which parts of a window have changed: a few rectangles that cover them all

#include "session.h"

static int least(int a, int b){
	return (a < b) ? a : b;
}

static struct part join(struct part a, struct part b){
	const int x = least(a.x, b.x), y = least(a.y, b.y);
	return (struct part){
		x, y, -least(-(a.x + a.width), -(b.x + b.width)) - x, -least(-(a.y + a.height), -(b.y + b.height)) - y,
	};
}

static long size_of(struct part p){
	return (long)p.width * p.height;
}

void parts_add(struct parts *to, struct part p){
	// (joining two can make one that's worth joining to another)
	for(int i = 0; i < to->count;){
		const struct part both = join(to->part[i], p);
		if(size_of(both) <= size_of(to->part[i]) + size_of(p) || to->count == RECTS){
			p = both;
			to->part[i] = to->part[--to->count];
			i = 0;
		}else{
			i++;
		}
	}
	to->part[to->count++] = p;
}
