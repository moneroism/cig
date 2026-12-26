#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# run.sh - the settings and replies cig-wifi reads and writes (conf_test.c), built to stop at
# any undefined behaviour
set -eu
cd "$(dirname "$0")"
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
${CC:-cc} -std=c17 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter -Wno-format-nonliteral -I.. -I../../installer \
   ${SAN:--fsanitize=undefined,bounds -fsanitize-trap=all} -o "$t/conf_test" conf_test.c ../conf.c ../../installer/wifi.c
"$t/conf_test"
