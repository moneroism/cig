#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# test/box.sh: smoke box (src/smoke/box.c), in a throwaway root
set -euo pipefail
S=$(realpath "$1"); T=$(realpath "$(mktemp -d)"); trap 'rm -rf "$T"' EXIT
export SMOKE_ROOT=$T/r HOME=$T/home; n=0
mkdir -p "$T/r/usr/bin" "$T/r/etc/box" "$HOME/Documents/tax" "$HOME/.boxes/x" "$T/disk"
prog() {   # prog <name> <package> <the line of its start script>
    mkdir -p "$T/r/usr/pkg/$2/1"; printf '#!/bin/sh\n%s\n' "$3" > "$T/r/usr/pkg/$2/1/$1"
    ln -s "/usr/pkg/$2/1/$1" "$T/r/usr/bin/$1"
}
prog loupe alpine-app-loupe 'exec pledge -B loupe /usr/lib/x "$@"'
prog loupe2 alpine-app-loupe 'exec pledge -B loupe /usr/lib/x2 "$@"'
prog loupe-x alpine-app-lx 'exec pledge -B loupe-x /usr/lib/x "$@"'
prog dolphin alpine-app-dolphin 'exec pledge -b dolphin /usr/lib/x "$@"'
prog own cig-own 'exec pledge -B own /usr/lib/x "$@"'
printf '# every box\nunveil rwc ~/Shared\n' > "$T/r/etc/box/default"
is() { [ "$2" = "$3" ] || { printf 'box: %s\n--- wanted\n%s\n--- got\n%s\n' "$1" "$2" "$3" >&2; exit 1; }; n=$((n + 1)); }
no() { local w=$1; shift; if "$S" box "$@" > "$T/out" 2>&1; then echo "box: not refused: $w" >&2; exit 1; fi; n=$((n + 1)); }
f() { cat "$T/r/etc/box/$1"; }

is "the list" "dolphin: no box
loupe: boxed in ~/.boxes/loupe; sees also: ~/Shared
loupe-x: boxed in ~/.boxes/loupe-x; sees also: ~/Shared" "$("$S" box)"
"$S" box share loupe "$HOME/Documents/tax/" >/dev/null; is "share" "unveil rwc ~/Documents/tax" "$(f loupe)"
"$S" box share loupe "~/Documents/tax" >/dev/null; is "shared once" "unveil rwc ~/Documents/tax" "$(f loupe)"
is "the rights of the file" 644 "$(stat -c %a "$T/r/etc/box/loupe")"
"$S" box share loupe "$T/disk" >/dev/null; is "outside of home" "unveil rwc ~/Documents/tax
unveil rwc $T/disk" "$(f loupe)"
"$S" box off loupe >/dev/null; "$S" box off loupe >/dev/null
is "off, once" "unveil rwc ~/Documents/tax
unveil rwc $T/disk
off" "$(f loupe)"
rmdir "$T/disk"; "$S" box unshare loupe "$T/disk" >/dev/null; "$S" box on loupe >/dev/null
is "unshare what is gone, on" "unveil rwc ~/Documents/tax
on" "$(f loupe)"
"$S" box off all >/dev/null; is "off all" "# every box
unveil rwc ~/Shared
off" "$(f default)"
is "a program's own word counts" "dolphin: no box
loupe: boxed in ~/.boxes/loupe; sees also: ~/Documents/tax ~/Shared
loupe-x: no box" "$("$S" box)"
"$S" box on all >/dev/null; is "on all takes it back" "# every box
unveil rwc ~/Shared" "$(f default)"
"$S" box on dolphin >/dev/null; is "one that has none by default" "dolphin: boxed in ~/.boxes/dolphin; sees also: ~/Shared" "$("$S" box | head -n 1)"
printf 'unveil r ~/Documents/tax\n' > "$T/r/etc/box/loupe"; "$S" box share loupe "~/Documents/tax" >/dev/null
is "more rights than before" "unveil rwc ~/Documents/tax" "$(f loupe)"
ln -s "$HOME" "$T/link"; ln -s "$HOME/.boxes" "$HOME/b"; before=$(cat "$T"/r/etc/box/*)
no "the home folder" share loupe "$HOME";        no "what home is in" share loupe /
no "home by a link" share loupe "$T/link";       no "~/" share loupe "~/"
no "~/.." share loupe "~/..";                    no "~/a/../.." share loupe "~/a/../.."
no "~//" share loupe "~//x";                     no "a line break" share loupe "~/a
unveil rwc /"
no "the boxes" share loupe "$HOME/.boxes/x";     no "the boxes by a link" share loupe "$HOME/b"
no "the boxes by ~" share loupe "~/.boxes";      no "a missing file" share loupe "$HOME/none"
no "not shared" unshare loupe "~/other";         no "a name with a path" on ../../etc/passwd
no "no such program" on nothing;                 no "part of a name" on loup
no "cig's own program" on own;                   no "a wrong word" maybe loupe
no "too few" share loupe;                        no "too many" on loupe x
is "nothing was changed by these" "$before" "$(cat "$T"/r/etc/box/*)"
is "nothing left behind" "default dolphin loupe" "$(cd "$T/r/etc/box"; echo *)"
echo "box: all $n checks pass"
