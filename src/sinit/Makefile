# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# sinit - PID 1, C, libc only, static. Installed by packages/sinit.
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c17 -D_GNU_SOURCE \
           -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wmissing-prototypes -Wvla -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS ?= -Wl,-z,relro,-z,now

sinit: sinit.c
	$(CC) $(CFLAGS) -o $@ sinit.c $(LDFLAGS) -static-pie

# as PID 1 of a PID namespace of its own, without root (unshare from util-linux)
test:
	python3 test/run.py "$(CC)" sinit.c

clean:
	rm -f sinit

.PHONY: test clean
