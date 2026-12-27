/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* vt-signals.c - vt-signals hold|drop <command>...: runs the command, with SDDM's two console signals held
 * back, or ignored. As vt-login <session>: drop, for cig's login script (SDDM takes no options there).
 *
 * SDDM's helper switches to the new console, asks the kernel to say so with a signal (SIGRTMAX - 1; SIGRTMAX
 * when it is left again), and becomes the login screen's or the session's first program. That one has no handler:
 * a signal that comes a moment later kills it, and SDDM does not start it again: the text console stays.
 * SDDM's service runs under "hold", which its children inherit, and what it starts is started with "drop":
 * directly, as some shells let held signals in when they start. SDDM itself takes neither signal. */
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define LOGIN "/usr/lib/cig/plasma/login"

int main(int argc, char **argv)
{
	const char *slash = argc > 0 ? strrchr(argv[0], '/') : NULL;
	bool login = argc > 0 && !strcmp(slash ? slash + 1 : argv[0], "vt-login");
	bool hold = !login && argc > 2 && !strcmp(argv[1], "hold");
	if (!login && !hold && (argc < 3 || strcmp(argv[1], "drop"))) {
		fputs("usage: vt-signals hold|drop <command>...\n", stderr);
		return 2;
	}
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGRTMAX);
	sigaddset(&set, SIGRTMAX - 1);
	if (!hold) {   /* ignored first: what already waits is thrown away */
		signal(SIGRTMAX, SIG_IGN);
		signal(SIGRTMAX - 1, SIG_IGN);
	}
	if (sigprocmask(hold ? SIG_BLOCK : SIG_UNBLOCK, &set, NULL)) {
		perror("vt-signals");
		return 1;
	}
	char **cmd = login ? argv : argv + 2;
	if (login)
		cmd[0] = (char *)LOGIN;
	execvp(cmd[0], cmd);
	perror(cmd[0]);
	return 127;
}
