# SPDX-License-Identifier: GPL-3.0-or-later
# cig-install - the installer (C, ncurses). Strict warnings, hardened by default.
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
           -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wvla -Wno-unused-parameter \
           -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS ?= -Wl,-z,relro,-z,now
LDFLAGS += -pie
LIBS    = -lncursesw
OBJ     = main.o ui.o diskui.o disk.o install.o sys.o libreui.o wifi.o fwlog.o alpineui.o libre.o efi.o skipped.o osprobe.o started.o zone.o mem.o apk.o

cig-install: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDFLAGS) $(LIBS)

$(OBJ): disk.h state.h sys.h ui.h libreui.h wifi.h fwlog.h alpineui.h skipped.h osprobe.h started.h zone.h ../libre/libre.h ../efi/efi.h ../mem/mem.h

# memory and strings, shared with smoke
mem.o: ../mem/mem.c
	$(CC) $(CFLAGS) -c -o $@ ../mem/mem.c

apk.o: ../apk/apk.c ../apk/apk.h
	$(CC) $(CFLAGS) -c -o $@ ../apk/apk.c

# the libre-meter, shared with smoke
libre.o: ../libre/libre.c ../libre/libre.h
	$(CC) $(CFLAGS) -c -o $@ ../libre/libre.c

# UEFI boot entries, shared with smoke
efi.o: ../efi/efi.c ../efi/efi.h
	$(CC) $(CFLAGS) -c -o $@ ../efi/efi.c

test: disk.o
	./test/run.sh

clean:
	rm -f cig-install $(OBJ)

.PHONY: test clean
