# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# iwl-shipped.awk <shipped names> <wanted names> - the wanted names, with each Intel WiFi
# microcode that is not shipped replaced by the newest shipped version below it.
# iwlwifi names only the newest version it can use (iwlwifi-ty-a0-gf-a0-100.ucode) and tries
# older ones until one exists (-89): the named file alone would mean no WiFi (GitHub issue #3).
# Versions are numbers; from 101 on "c<number>" (all newer than the plain ones).
function split_name(f) {   # sets base and ver; false for other files
    if (f !~ /^iwlwifi-.*-c?[0-9]+\.ucode$/) return 0
    ver = f; sub(/\.ucode$/, "", ver); sub(/^.*-/, "", ver)
    base = substr(f, 1, length(f) - length(ver) - 7)
    ver = ver ~ /^c/ ? 1000 + substr(ver, 2) : ver + 0
    return 1
}
FILENAME == ARGV[1] { have[$0] = 1; if (split_name($0)) { n[base]++; v[base, n[base]] = ver; name[base, n[base]] = $0 }; next }
($0 in have) || !split_name($0) { print; next }
{
    best = 0; pick = $0; b = base; max = ver
    for (i = 1; i <= n[b]; i++) if (v[b, i] <= max && v[b, i] > best) { best = v[b, i]; pick = name[b, i] }
    print pick
}
