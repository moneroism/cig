# SPDX-License-Identifier: GPL-3.0-or-later
# what several of cig's programs share; each builds it itself. Here: only the libre-meter's tests.
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
           -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wmissing-prototypes -Wvla -Wno-unused-parameter

libre-test: test/libre_test.c libre.c libre.h mem.c mem.h
	$(CC) $(CFLAGS) -o $@ test/libre_test.c libre.c mem.c

# the repository's own data (libre/) and a small firmware index
test: libre-test
	./libre-test ../.. test/firmware.licenses

clean:
	rm -f libre-test

.PHONY: test clean
