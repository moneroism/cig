# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# pledge - OpenBSD-style pledge and unveil on Linux (seccomp + Landlock), C, libc only.
#   pledge     the command
#   pledge.so  its LD_PRELOAD part for dynamically linked programs
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
           -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wmissing-prototypes -Wvla -Wno-unused-parameter \
           -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIC
LDFLAGS ?= -Wl,-z,relro,-z,now
PRELOAD ?= /usr/lib/cig/pledge.so
CFLAGS  += -DPLEDGE_PRELOAD='"$(PRELOAD)"'

all: pledge pledge.so

pledge: main.c pledge.c pledge.h
	$(CC) $(CFLAGS) -pie -o $@ main.c pledge.c $(LDFLAGS) -pie

pledge.so: preload.c pledge.c pledge.h
	$(CC) $(CFLAGS) -shared -o $@ preload.c pledge.c $(LDFLAGS)

# test/api: pledge() and unveil() called by a program itself
test/api: test/api.c pledge.c pledge.h
	$(CC) $(CFLAGS) -I. -pie -o $@ test/api.c pledge.c $(LDFLAGS) -pie

# needs Landlock and seccomp in the running kernel; the preload from this folder
test:
	$(MAKE) clean
	$(MAKE) PRELOAD=$(CURDIR)/pledge.so all test/api
	sh test/run.sh $(CURDIR)

clean:
	rm -f pledge pledge.so test/api

.PHONY: all test clean
