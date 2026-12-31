# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 moneroism
# fish does not read /etc/profile, where PATH (with pledge's folder first), the umask and XDG_RUNTIME_DIR are set and
# the desktop starts. As a login shell it gets them from sh: at a terminal sh reads the profile and starts fish again
# (or the desktop); otherwise (fish -l -c ..., as GNOME starts its session) only the variables are taken over.
if status is-login
    if set -q __cig_profile
        set -e __cig_profile
    else if status is-interactive
        exec sh -l -c 'exec env __cig_profile=1 fish -l'
    else
        for __l in (sh -c '. /etc/profile >/dev/null 2>&1; exec env -0' </dev/null | string split0)
            set -l __v (string split -m 1 = -- $__l)
            contains -- $__v[1] PWD SHLVL _; or set -gx $__v[1] $__v[2]
        end
        set -e __l
        umask (sh -c '. /etc/profile >/dev/null 2>&1; umask' </dev/null)
    end
end
