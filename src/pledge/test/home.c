/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * home.c - the box test's home folder in place of the real one */
#include <pwd.h>
#include <stdlib.h>
#include <sys/types.h>

struct passwd *test_home(uid_t u);
struct passwd *test_home(uid_t u)
{
    static struct passwd p;
    p.pw_uid = u;
    p.pw_dir = getenv("TEST_HOME");
    return &p;
}
