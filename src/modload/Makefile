# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# cig-modload - drivers for the devices present, C, libc only. Installed by cig-base.
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c17 -D_GNU_SOURCE \
           -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wmissing-prototypes -Wvla -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS ?= -Wl,-z,relro,-z,now

cig-modload: modload.c
	$(CC) $(CFLAGS) -o $@ modload.c $(LDFLAGS) -pie

test: cig-modload
	sh test/run.sh $(CURDIR)/cig-modload

clean:
	rm -f cig-modload

.PHONY: test clean
