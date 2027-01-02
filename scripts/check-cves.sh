#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# check-cves.sh [<pkg>...] - the recipes against Alpine Linux's list of security fixes
# (secdb.alpinelinux.org, the edge branch): which release, or which patch, fixes which CVE.
# check-updates.sh finds new releases; this also finds fixes upstream has no release with yet
# (2026-12-23: nine in musl and busybox). Reports a recipe whose version is older than the fixed
# one, or the same where Alpine added a patch, unless the recipe names the CVE (in a comment:
# patched in files/security, or why it does not matter).
#
# Only a hint: Alpine may follow another release series (its fixed version is then higher than
# the series' own fix), and packages Alpine never had a fix for are not in the list at all.
# Exit 1: something was reported; 2: a recipe could not be read. Needs curl and python3 (host).
set -euo pipefail
CIG_REPO=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd); export CIG_REPO
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
for r in main community; do
    curl -fsSL -m 60 "https://secdb.alpinelinux.org/edge/$r.json" -o "$t/$r.json"
done
[ $# -gt 0 ] || set -- $(cd "$CIG_REPO/packages" && ls)
for p; do
    v=$(bash -c 'PKGDIR=$CIG_REPO/packages/$1; . "$PKGDIR/recipe" >/dev/null 2>&1; echo "$version"' _ "$p") || true
    [ -n "$v" ] || { echo "check-cves.sh: cannot read the recipe of $p" >&2; exit 2; }
    echo "$p $v $(grep -oE '(CVE|OVE)-[0-9]+-[0-9]+' "$CIG_REPO/packages/$p/recipe" | sort -u | tr '\n' ' ' || true)"
done > "$t/recipes"
python3 -I - "$t" <<'PY'
import json, re, sys
d = sys.argv[1]
db = {}
for r in ("main", "community"):
    for p in json.load(open(f"{d}/{r}.json"))["packages"]:
        db.setdefault(p["pkg"]["name"], {}).update(p["pkg"]["secfixes"])
names = {"gpgv": "gnupg", "python": "python3", "opendoas": "doas", "nodejs": "nodejs-current",
         "python-pyyaml": "py3-yaml", "python-mako": "py3-mako"}

def key(v):
    return [(1, int(x)) if x.isdigit() else (0, x) for x in re.findall(r"\d+|[a-z]+", v.lower())]

found = known = 0
for line in open(f"{d}/recipes"):
    name, version, *have = line.split()
    fixes = db.get(names.get(name, name)) or db.get(name.lower())
    if fixes is None:
        continue
    known += 1
    for fixed, cves in fixes.items():
        release, _, rel = fixed.rpartition("-r")
        if release in ("", "0"):
            continue
        same = release == version
        if not (key(version) < key(release) or same and rel != "0"):
            continue
        left = sorted({c.split()[0] for c in cves} - set(have))
        if left:
            found += 1
            print(f"{name} {version}: {'patched in Alpine' if same else 'fixed in'} {fixed}: {' '.join(left)}")
print(f"{known} recipes are in Alpine's list, {found} reports", file=sys.stderr)
sys.exit(1 if found else 0)
PY
