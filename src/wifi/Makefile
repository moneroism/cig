# SPDX-License-Identifier: GPL-3.0-or-later
# cig-wifi - the WiFi menu (C, ncurses); its screens and the scan are the installer's
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -I. -I../installer \
           -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wvla -Wno-unused-parameter \
           -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS ?= -Wl,-z,relro,-z,now
LDFLAGS += -pie
LIBS    = -lncursesw
OBJ     = main.o conf.o ui.o sys.o wifi.o fwlog.o

cig-wifi: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDFLAGS) $(LIBS)

$(OBJ): conf.h ../installer/sys.h ../installer/ui.h ../installer/wifi.h ../installer/fwlog.h

ui.o sys.o wifi.o fwlog.o: %.o: ../installer/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

test:
	./test/run.sh

clean:
	rm -f cig-wifi $(OBJ)

.PHONY: test clean
