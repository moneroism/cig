# SPDX-License-Identifier: GPL-3.0-or-later
# smoke - cig's package manager (C). Strict warnings, hardened by default.
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
           -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wmissing-prototypes -Wvla -Wno-unused-parameter \
           -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE
LDFLAGS ?= -Wl,-z,relro,-z,now
LDFLAGS += -pie
OBJ     = main.o util.o sha256.o inventory.o install.o claims.o takeover.o pending.o rollback.o bootentry.o bootmenu.o box.o efi.o plan.o remove.o audit.o symbols.o apart.o services.o ima.o libre.o mem.o apk.o

smoke: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDFLAGS) -lcrypto

$(OBJ): smoke.h ../mem/mem.h

# memory and strings, shared with the installer
mem.o: ../mem/mem.c
	$(CC) $(CFLAGS) -c -o $@ ../mem/mem.c

apk.o: ../apk/apk.c ../apk/apk.h
	$(CC) $(CFLAGS) -c -o $@ ../apk/apk.c

# the libre-meter, shared with the installer
libre.o: ../libre/libre.c ../libre/libre.h
	$(CC) $(CFLAGS) -c -o $@ ../libre/libre.c

main.o: ../libre/libre.h

# UEFI boot entries, shared with the installer
efi.o: ../efi/efi.c ../efi/efi.h
	$(CC) $(CFLAGS) -c -o $@ ../efi/efi.c

bootentry.o bootmenu.o: bootmenu.h ../efi/efi.h

# debug build: AddressSanitizer + UndefinedBehaviorSanitizer
asan:
	$(MAKE) clean
	$(MAKE) CFLAGS="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer" \
	        LDFLAGS="-fsanitize=address,undefined"

# dependency resolution against made-up packages (no root, no network)
test: smoke
	bash test/deps.sh ./smoke
	bash test/split.sh
	bash test/pool.sh
	bash test/twostep.sh
	bash test/rollback.sh ./smoke
	bash test/bootmenu.sh
	bash test/box.sh ./smoke
	bash test/apart.sh ./smoke
	bash test/network.sh

clean:
	rm -f smoke $(OBJ)

.PHONY: asan clean test
