/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* suid.c - setuid root: starts TARGET, one of Alpine's helpers that checks a password, as root and
 * with nothing of the caller's environment. Alpine's own files are never setuid on cig: this
 * way only a system with Plasma has them, and only these two (packages/plasma). */
#include <unistd.h>

int main(int argc, char **argv)
{
	char *env[] = { "PATH=/usr/bin", NULL };
	if (argc < 1 || argc > 8 || geteuid() != 0)
		return 1;
	/* no file of the caller's but 0, 1 and 2 */
	for (int fd = 3; fd < 1024; fd++)
		close(fd);
	execve(TARGET, argv, env);
	return 1;
}
