#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# run.sh - the partition scenarios through the layout code; the results (problems found,
# sfdisk tables) must match expected.txt, which matched the shell installer exactly when
# that was retired (2026-10-05). Then the WiFi scan parser (wifi_test.c) and the choice of each
# driver's firmware (fwlog_test.c), and the questions about skipped steps (skipped_test.c).
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cc -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/disk_test" disk_test.c ../disk.c
"$t/disk_test" > "$t/c.txt"
diff -u expected.txt "$t/c.txt" && echo "as expected: $(grep -c '^==' expected.txt) scenarios"
cc -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -Wno-unused-parameter -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/wifi_test" wifi_test.c ../wifi.c
"$t/wifi_test"
cc -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/fwlog_test" fwlog_test.c ../fwlog.c
"$t/fwlog_test"
cc -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 \
   -fsanitize=undefined,bounds -fsanitize-trap=all -o "$t/skipped_test" skipped_test.c ../skipped.c
"$t/skipped_test"
