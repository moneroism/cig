#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# test/bootmenu.sh: the systems found for the boot menu, and limine.conf (src/smoke/bootmenu.c)
set -euo pipefail
cd "$(dirname "$0")/.."; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
san=-fsanitize=address,undefined   # where the compiler has them
echo "int main(void){return 0;}" | ${CC:-cc} $san -x c -o "$T/s" - 2>/dev/null || san=
${CC:-cc} -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -g $san -Wall -Wextra -Wno-unused-parameter \
    -o "$T/t" test/bootmenu.c bootmenu.c bootentry.c util.c ../mem/mem.c ../efi/efi.c
ASAN_OPTIONS=detect_leaks=0 "$T/t" "$T/esp"
