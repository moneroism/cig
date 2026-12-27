/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* t_profile.c - pledge's profiles and box settings (src/pledge/profile.c, box.c), and the names of files
 * a boxed program is started with. The first byte says which; the folder is the input's own */
#include <unistd.h>
#define PROFILE_OWNER getuid()
#define PROFILE_SHARE "/nonexistent-cig-fuzz"
#include "../../src/pledge/pledge.h"
#undef PLEDGE_PROFILES
#define PLEDGE_PROFILES "/proc/self/fd"
#define BOX_SETTINGS "/proc/self/fd"
#include "../../src/pledge/profile.c"
#include "../../src/pledge/box.c"
#include "fuzz.h"

const char *fuzz_dict[] = { "promises ", "stdio rpath inet dns", "unveil ", "unveil rwc ~/", "unveil r /usr\n", "program /usr/bin/x\n", "noauto\n",
	"umask 022\n", "skip ", "off\n", "on\n", "#", "\n", "file://", "%20", "%2e", "/../", NULL };
size_t fuzz_max_len = 16384;

/* nothing is really shut in here */
int unveil(const char *path, const char *perms) { return path && perms ? 0 : -1; }
const char *pledge_errmsg(void) { return ""; }

void fuzz_one(const uint8_t *data, size_t len)
{
	if (!len)
		return;
	char promises[256], program[PATH_MAX], e[512], out[PATH_MAX];
	int noauto, on = 0;
	const char *name = strrchr(fuzz_file(data + 1, len - 1), '/') + 1;
	if (data[0] % 3 == 0) {
		(void)profile_load(name, promises, sizeof(promises), program, &noauto, e, sizeof(e));
	} else if (data[0] % 3 == 1) {
		err = e;
		esize = sizeof(e);
		(void)settings(name, "/nonexistent-cig-fuzz", -1, &on);
	} else {
		char *arg = malloc(len);
		memcpy(arg, data + 1, len - 1);
		arg[len - 1] = '\0';
		plain(arg, out);
		free(arg);
	}
}
