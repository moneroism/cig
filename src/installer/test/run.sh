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
cc -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/disk_test" disk_test.c ../disk.c
"$t/disk_test" > "$t/c.txt" || { cat "$t/c.txt"; exit 1; }
diff -u expected.txt "$t/c.txt" || exit 1
echo "as expected: $(grep -c '^==' expected.txt) scenarios"
cc -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -Wno-unused-parameter -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/wifi_test" wifi_test.c ../wifi.c
"$t/wifi_test"
cc -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/fwlog_test" fwlog_test.c ../fwlog.c
"$t/fwlog_test"
cc -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/skipped_test" skipped_test.c ../skipped.c
"$t/skipped_test"
cc -std=c17 -D_GNU_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/osprobe_test" osprobe_test.c ../osprobe.c ../disk.c
mkdir "$t/esp" && "$t/osprobe_test" "$t/esp"
cc -std=c17 -D_GNU_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/started_test" started_test.c ../started.c ../../efi/efi.c
"$t/started_test"
cc -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/zone_test" zone_test.c ../zone.c
"$t/zone_test"
# every account a package creates is refused as the user's name: adduser would fail at the end
names=$(sed -n '/taken\[\] = {/,/};/p' ../main.c)
for a in $(sed -n -E 's/^ *(addgroup|adduser) .*-S .* ?([a-z_][a-z0-9_-]*)$/\2/p; s/^ *addgroup -S ([a-z_0-9-]+).*/\1/p' ../../../packages/*/recipe | sort -u); do
    case "$names" in *"\"$a\""*) ;; *) echo "FAIL: the system account $a could be chosen as the user (main.c: taken)"; exit 1 ;; esac
done
echo "system accounts: all refused as the user's name"
# the real screens are tested in a VM: screens.py, live.sh (docs/testing-installer.md)
