#!/bin/sh
# SPDX-FileCopyrightText: 2026 Scott Parlane
# SPDX-License-Identifier: GPL-3.0-only
# go.sh INCLUDE LIBDRAW WORK [SEED [TIMES]]: build the test, and run it. It's for Linux. INCLUDE is lib's include directory,
# LIBDRAW is libdraw's, and WORK is where to put it all
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$3/include/sys" "$3/include/extra"
cp "$here/types.h" "$3/include/sys/"
echo '#include <stdio.h>' > "$3/include/extra/diag.h"
gcc -std=gnu99 -O1 -g -Wall -Wextra -Wshadow -Wvla -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
	-I"$3/include" -I"$here/.." -I"$2" -idirafter "$1" -o "$3/test" "$here/test.c" "$1/../shared.c" "$2/picture.c" \
	"$here/../program.c" "$here/../window.c" "$here/../viewer.c" "$here/../input.c" "$here/../rects.c" "$here/../copy.c"
"$3/test" "${4:-1}" "${5:-200000}" > "$3/log" || { tail -n 20 "$3/log"; exit 1; }
tail -n 1 "$3/log"
