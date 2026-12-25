# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# pledge - OpenBSD-style pledge and unveil on Linux (seccomp + Landlock), C, libc only.
#   pledge     the command
#   pledge.so  its LD_PRELOAD part for dynamically linked programs
#   bwrap      starts GNOME's image loaders shut in, without user namespaces (glycin.c)
#   pledge-ui  pledge -i: profiles and pledged processes (the one part with ncurses)
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
           -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wmissing-prototypes -Wvla -Wno-unused-parameter \
           -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIC
LDFLAGS ?= -Wl,-z,relro,-z,now
PRELOAD ?= /usr/lib/cig/pledge.so
UI      ?= /usr/lib/cig/pledge-ui
CFLAGS  += -DPLEDGE_PRELOAD='"$(PRELOAD)"' -DPLEDGE_UI='"$(UI)"'

all: pledge pledge.so pledge-ui bwrap

pledge: main.c pledge.c learn.c profile.c box.c pledge.h learn.h box.h
	$(CC) $(CFLAGS) -pie -o $@ main.c pledge.c learn.c profile.c box.c $(LDFLAGS) -pie

pledge-ui: ui.c pledge.c pledge.h learn.h
	$(CC) $(CFLAGS) -pie -o $@ ui.c pledge.c $(LDFLAGS) -pie -lncursesw

# static: glycin has already limited its memory, below what hardened_malloc (which musl loads into
# dynamic programs) reserves at the start
bwrap: glycin.c pledge.c pledge.h
	$(CC) $(CFLAGS) -static-pie -o $@ glycin.c pledge.c $(LDFLAGS) -static-pie

pledge.so: preload.c pledge.c pledge.h
	$(CC) $(CFLAGS) -shared -o $@ preload.c pledge.c $(LDFLAGS)

# test/api: pledge() and unveil() called by a program itself
test/api: test/api.c pledge.c pledge.h
	$(CC) $(CFLAGS) -I. -pie -o $@ test/api.c pledge.c $(LDFLAGS) -pie

# test/box/pledge: pledge with settings, a home and an owner of the test's own
TBOX = $(CURDIR)/test/box.d
test/box/pledge: main.c pledge.c learn.c profile.c box.c test/home.c pledge.h learn.h box.h
	mkdir -p test/box
	$(CC) $(CFLAGS) -DBOX_SETTINGS='"$(TBOX)/etc"' -DPROFILE_OWNER=$$(id -u) -Dgetpwuid=test_home -pie -o $@ \
		main.c pledge.c learn.c profile.c box.c test/home.c $(LDFLAGS) -pie

# needs Landlock and seccomp in the running kernel; the preload from this folder
test:
	sh test/default.sh
	$(MAKE) clean
	$(MAKE) PRELOAD=$(CURDIR)/pledge.so all test/api test/box/pledge
	sh test/run.sh $(CURDIR)
	sh test/glycin.sh $(CURDIR)
	sh test/box.sh $(CURDIR)/test/box/pledge $(TBOX)

clean:
	rm -f pledge pledge.so pledge-ui bwrap test/api
	rm -rf test/box test/box.d

.PHONY: all test clean
