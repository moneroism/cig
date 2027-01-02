# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# The install medium checks itself: medium-seal writes the hash tree when the ISO is made
# (scripts/build-media.sh), medium-open is in the medium's initramfs (scripts/build-initramfs.sh).
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c17 -D_GNU_SOURCE \
           -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wmissing-prototypes -Wvla -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS ?= -Wl,-z,relro,-z,now
O       ?= .

all: $(O)/medium-open $(O)/medium-seal

$(O)/medium-open: open.c
	$(CC) $(CFLAGS) -o $@ open.c $(LDFLAGS) -pie

$(O)/medium-seal: seal.c
	$(CC) $(CFLAGS) -o $@ seal.c $(LDFLAGS) -pie -lcrypto

test: $(O)/medium-seal
	python3 -I test/seal.py $(abspath $(O))/medium-seal

clean:
	rm -f $(O)/medium-open $(O)/medium-seal

.PHONY: all test clean
