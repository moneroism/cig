#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# run.sh - the partition scenarios through the layout code; the results (problems found,
# sfdisk tables) must match expected.txt, which matched the shell installer exactly when
# that was retired (2026-10-05). Then the WiFi scan parser (wifi_test.c) and the choice of each
# driver's firmware (fwlog_test.c), and the questions about skipped steps (skipped_test.c),
# and which system the firmware starts (started_test.c), and the time zones (zone_test.c).
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
build() {   # build <test> <source>...: with the helpers all of cig's programs share, undefined behaviour as traps
    local name=$1; shift
    cc -std=c17 -D_GNU_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -Wno-unused-parameter -O2 \
        -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/$name" "$name.c" "$@" ../../lib/mem.c
}
build disk_test ../disk.c
"$t/disk_test" > "$t/c.txt" || { cat "$t/c.txt"; exit 1; }
diff -u expected.txt "$t/c.txt" || exit 1
echo "as expected: $(grep -c '^==' expected.txt) scenarios"
build wifi_test ../wifi.c
"$t/wifi_test"
build fwlog_test ../fwlog.c
"$t/fwlog_test"
build skipped_test ../skipped.c
"$t/skipped_test"
build osprobe_test ../osprobe.c ../disk.c
mkdir "$t/esp" && "$t/osprobe_test" "$t/esp"
build started_test ../started.c ../../lib/efi.c
"$t/started_test"
build zone_test ../zone.c
"$t/zone_test"
# every account a package creates is refused as the user's name: adduser would fail at the end
names=$(sed -n '/taken\[\] = {/,/};/p' ../main.c)
for a in $(sed -n -E 's/^ *(addgroup|adduser) .*-S .* ?([a-z_][a-z0-9_-]*)$/\2/p; s/^ *addgroup -S ([a-z_0-9-]+).*/\1/p' ../../../packages/*/recipe | sort -u); do
    case "$names" in *"\"$a\""*) ;; *) echo "FAIL: the system account $a could be chosen as the user (main.c: taken)"; exit 1 ;; esac
done
echo "system accounts: all refused as the user's name"
# the real screens are tested in a VM: screens.py, live.sh (docs/testing-installer.md)
