/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* chkpwd.c - starts Alpine's unix_chkpwd, which tells PAM whether an account and its password are right, with
 * nothing of the caller's environment. GDM asks as root. With Plasma it is setgid shadow (chkpwd-group),
 * never setuid: its lock screen asks as the user. That group may read /etc/shadow and nothing else.
 * Alpine's own files are never setuid or setgid on cig. */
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
