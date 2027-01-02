#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
#
# publish-update.sh [--sign-only <folder>] - the current commit as an update for every cig 0.7.0 and
# later: recipes, cigbuild, smoke, without a new version and without an ISO. smoke update fetches
# it (lib/sync.sh explains what devices check). Run on the host by the owner of the release key,
# with GitHub's gh logged in, after git push and scripts/publish-packages.sh:
#   1. it says what changed since the last update, and stops if
#      - a component's files changed, but not its version or rel: smoke update would not notice
#      - a package of this commit is not in the package pool: who takes prebuilt ones could not update
#   2. the commit and the file UPDATE (now, YYYYMMDDhhmm, UTC) as cig-release.tar.gz, signed and
#      checked as devices check it; both in one file, cig-update.tar
#   3. after a question it is uploaded to the release "updates" of moneroism/cig (CIG_UPDATE_REPO)
# --sign-only: step 2 alone, into <folder>, nothing is asked or uploaded (tests, offline updates).
set -euo pipefail
die() { echo "publish-update: $*" >&2; exit 1; }
REPO="$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)"
HUB=${CIG_UPDATE_REPO:-moneroism/cig}
TAG=updates
OUT=
if [ "${1:-}" = --sign-only ]; then OUT=$(readlink -f "${2:?usage: publish-update.sh [--sign-only <folder>]}"); [ -d "$OUT" ] || die "$OUT: no such folder"
elif [ $# -gt 0 ]; then die "usage: publish-update.sh [--sign-only <folder>]"; fi
cd "$REPO"
[ -z "$(git status --porcelain --untracked-files=no)" ] || die "tracked files have uncommitted changes: commit them first"
! git cat-file -e HEAD:UPDATE 2>/dev/null || die "UPDATE is in the repository: it is made here"
VERSION=$(git show HEAD:VERSION)
KEY=${CIG_SIGNING_KEY:-$(git show HEAD:release-key | awk '!/^#/ && NF { print $1; exit }')}
gpg --list-secret-keys "$KEY" > /dev/null 2>&1 || die "no secret key $KEY in gpg's keyring"
FPR=$(gpg --with-colons --list-keys "$KEY" | awk -F: '$1 == "fpr" { print $10; exit }')
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
mkdir -m 700 "$W/gv"

# only a key that installed systems know already: they check with their own list, not with this one
grep -qx "$FPR" <<< "$(git show HEAD:release-key | awk '!/^#/ && NF { print $1 }')" || die "$FPR is not in release-key"
git show "HEAD:keys/$FPR.gpg" > "$W/gv/keyring.gpg" 2>/dev/null || die "keys/$FPR.gpg is not in this commit"
verify() { gpgv --homedir "$W/gv" --keyring "$W/gv/keyring.gpg" --status-fd 1 "$1" "$2" > "$W/status" 2>/dev/null && grep -q "^\[GNUPG:\] VALIDSIG .* $FPR\$" "$W/status"; }
NOW=$(date -u +%Y%m%d%H%M)

if [ -z "$OUT" ]; then
    command -v gh > /dev/null || die "gh is not installed"
    gh auth status > /dev/null 2>&1 || die "gh is not logged in: gh auth login"
    git fetch --quiet origin
    [ -n "$(git branch -r --contains HEAD)" ] || die "this commit is not on GitHub yet: git push first"

    # ---- what is there now
    old= last=
    if gh release view "$TAG" --repo "$HUB" > /dev/null 2>&1; then
        there=$(gh release view "$TAG" --repo "$HUB" --json assets --jq '.assets[].name') || die "cannot see what is published now"
        if grep -qx cig-update.tar <<< "$there"; then
            gh release download "$TAG" --repo "$HUB" --pattern cig-update.tar --dir "$W" > /dev/null || die "the update that is there now cannot be downloaded: without it nothing can be compared"
        fi
        if [ -f "$W/cig-update.tar" ]; then
            mkdir "$W/old"
            for f in cig-release.tar.gz cig-release.tar.gz.sig; do tar -xOf "$W/cig-update.tar" "$f" > "$W/old/$f"; done
            verify "$W/old/cig-release.tar.gz.sig" "$W/old/cig-release.tar.gz" || die "the update that is there now does not verify: look at it before publishing"
            gzip -dc "$W/old/cig-release.tar.gz" > "$W/old/tar"   # not a pipe: git reads only its start
            last=$(git get-tar-commit-id < "$W/old/tar")
            git cat-file -e "$last" 2>/dev/null || die "the last update's commit $last is not in this repository: git fetch"
            old=$(tar -xzOf "$W/old/cig-release.tar.gz" --wildcards '*/UPDATE')
            [ "$last" != "$(git rev-parse HEAD)" ] || die "this commit is the newest update already ($old)"
            [ "$NOW" -gt "$old" ] || die "the newest update is of $old, now is $NOW: is the clock right?"
        fi
    else
        gh release create "$TAG" --repo "$HUB" --latest=false --title "cig's updates" \
            --notes "What \`smoke update\` fetches on cig 0.7.0 and later (signed by cig's release key). Nothing to download by hand: the newest version is in the release marked \"Latest\"." > /dev/null \
            || die "could not create the release $TAG in $HUB"
    fi
    if [ -n "$last" ] && git cat-file -e "$last" 2>/dev/null; then
        echo "since the last update ($old):"
        git log --no-merges --format='  %s' "$last..HEAD"
        git diff --stat=100 "$last" HEAD | tail -1
    else
        echo "the first update of this repository"
    fi

    # ---- does every change reach the systems?
    if [ -n "$last" ] && git cat-file -e "$last" 2>/dev/null; then
        mkdir "$W/before"; git archive "$last" | tar -x -C "$W/before"
        scripts/check-rel.sh "$W/before" "$REPO" || die "raise rel in those recipes first"
    fi

    # ---- is every package of this commit in the pool?
    . lib/pool.sh
    for f in INDEX INDEX.sig; do curl -fsSL --proto '=https' -o "$W/$f" "$CIG_POOL_URL/$f" || die "the package pool cannot be reached"; done
    verify "$W/INDEX.sig" "$W/INDEX" || die "the package pool's INDEX does not verify"
    missing=
    for r in packages/*/recipe; do
        p=${r%/recipe}; p=${p##*/}
        case " cig-installer cig-live " in *" $p "*) continue ;; esac   # the media's
        ! grep -q '^ondevice=' "$r" || continue   # made on each computer
        f=$(CIG_VAR="$W/var" ./cigbuild pkgfile "$p"); f=${f##*/}
        # what the pool never had an older build of is only compiled (the recipe says so)
        awk -v f="$f" -v p="$p" '!/^#/ && $3 == p { known = 1 } $1 == f { here = 1 } END { exit !(known && !here) }' "$W/INDEX" && missing="$missing $p"
    done
    [ -z "$missing" ] || die "not in the package pool in this commit's version (scripts/publish-packages.sh first):$missing"
fi

# ---- the update
mkdir "$W/new"
echo "$NOW" > "$W/UPDATE"
git archive --format=tar --prefix="cig-$VERSION/" --add-file="$W/UPDATE" HEAD | gzip -n > "$W/new/cig-release.tar.gz"
gpg --local-user "$FPR" --detach-sign --output "$W/new/cig-release.tar.gz.sig" "$W/new/cig-release.tar.gz"
verify "$W/new/cig-release.tar.gz.sig" "$W/new/cig-release.tar.gz" || die "the new signature does not verify with keys/$FPR.gpg"
rm -f "$W/cig-update.tar"
tar -C "$W/new" --owner=0 --group=0 -cf "$W/cig-update.tar" cig-release.tar.gz cig-release.tar.gz.sig
if [ -n "$OUT" ]; then cp "$W/cig-update.tar" "$OUT/"; echo "$OUT/cig-update.tar: cig $VERSION, update $NOW"; exit 0; fi

read -r -p "Publish this as an update for every cig $VERSION and older (from 0.7.0 on)? [y/N] " a
[ "$a" = y ] || { echo "nothing published"; exit 0; }
gh release upload "$TAG" "$W/cig-update.tar" --repo "$HUB" --clobber > /dev/null || die "the upload failed (run again: devices say they cannot reach the updates until then)"
echo "published: cig $VERSION, update $NOW (commit $(git rev-parse --short HEAD))"
