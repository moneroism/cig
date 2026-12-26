/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* chkpwd.c - setgid shadow, not root: starts Alpine's unix_chkpwd, which tells the lock screen whether the
 * user's own password is right, with nothing of the caller's environment. The group may read
 * /etc/shadow and nothing else. Alpine's own files are never setuid or setgid on cig: this way only
 * a system with Plasma has it (packages/plasma). */
#include <unistd.h>

int main(int argc, char **argv)
{
	char *env[] = { "PATH=/usr/bin", NULL };
	if (argc < 1 || argc > 8)
		return 1;
	/* no file of the caller's but 0, 1 and 2 */
	for (int fd = 3; fd < 1024; fd++)
		close(fd);
	execve("/usr/lib/alpine/bin/unix_chkpwd", argv, env);
	return 1;
}
