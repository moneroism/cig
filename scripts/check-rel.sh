#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# check-rel.sh <older repo> [<repo>] - the packages that changed without a new version or rel. smoke
# update compares only those, so such a change would never reach an installed system. Looked at:
# the package's files/, and what its recipe takes from the repository ($CIG_REPO/src/...). A changed
# recipe alone is named, but no error: it may be a comment. cig-tools is new with every update
# (UPDATE in lib/sync.sh), the installer and the live system come on a new ISO.
set -euo pipefail
OLD=$(readlink -f "${1:?usage: check-rel.sh <older repo> [<repo>]}")
NEW=$(readlink -f "${2:-$(dirname "$(readlink -f "$0")")/..}")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
state() { CIG_VAR="$T" "$1/cigbuild" pkgfile "$2" 2>/dev/null; }
bad= seen=
for r in "$NEW"/packages/*/recipe; do
    p=${r%/recipe}; p=${p##*/}
    [ -f "$OLD/packages/$p/recipe" ] || continue
    case "$p" in cig-tools|cig-installer|cig-live) continue ;; esac
    what=
    for f in "packages/$p/files" $(grep -oE 'CIG_REPO/src/[A-Za-z0-9_-]+' "$r" | sort -u | cut -d/ -f2-); do
        [ -e "$OLD/$f" ] || [ -e "$NEW/$f" ] || continue
        diff -r "$OLD/$f" "$NEW/$f" > /dev/null 2>&1 || what="$what $f"
    done
    [ -n "$what" ] || ! cmp -s "$OLD/packages/$p/recipe" "$r" || continue
    [ "$(state "$OLD" "$p")" = "$(state "$NEW" "$p")" ] || continue
    if [ -n "$what" ]; then bad=1; echo "$p: changed, but not its version or rel:$what"
    else seen="$seen $p"; fi
done
[ -z "$seen" ] || echo "only the recipe's text changed, installed systems stay as they are:$seen" | fold -s -w 100
[ -z "$bad" ]
