/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* sinit - PID 1. It starts the system, keeps the services' supervisor running, collects processes that
 * ended, and ends the system. What a step does is in the scripts (cig-base):
 *   rc.init                       once, at the start
 *   rc.services                   after it: becomes the supervisor (runsvdir), started again if it ever ends
 *   rc.shutdown poweroff|reboot   when asked to end; then the rest here, whatever became of the script
 * Asked by signal: USR1, USR2 power off, INT (Ctrl+Alt+Del too), TERM restart: cig's and BusyBox's commands.
 * The scripts find SINIT=2 in their environment: an older sinit left more of this to them. */
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef BIN                     /* the tests have their own */
#define BIN "/usr/bin/"
#endif
#ifndef SHUTDOWN_LIMIT
#define SHUTDOWN_LIMIT 300      /* seconds for rc.shutdown: writing to a slow stick takes long */
#endif
#ifndef WRITE_LIMIT
#define WRITE_LIMIT 60          /* and for the last writes to the disks */
#endif
#ifndef PAUSE
#define PAUSE 5                 /* between two starts of the supervisor */
#endif

static sigset_t all;

static void say(const char *what, const char *text)
{
	const char *part[] = { "sinit: ", what, text, "\n" };
	struct iovec v[4];
	for (int i = 0; i < 4; i++)
		v[i] = (struct iovec){ (void *)(uintptr_t)part[i], strlen(part[i]) };
	if (writev(STDERR_FILENO, v, 4) < 0) { /* no console: nobody to tell */ }
}

static time_t now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);   /* rc.init sets the other clock */
	return t.tv_sec;
}

/* -1: not started (no memory, too many processes); the caller tries again */
static pid_t start(const char *program, const char *arg)
{
	pid_t p = fork();
	if (p < 0)
		say(program, ": no process for it");
	if (p != 0)
		return p;
	sigprocmask(SIG_UNBLOCK, &all, NULL);
	setsid();
	execl(program, program, arg, (char *)NULL);
	say(program, " cannot be started");
	_exit(127);
}

/* wait for a signal (0: a second went by; only while something is due) and collect what ended: a pid
 * among those of `mine` becomes 0 */
static int next(bool due, pid_t *mine[], size_t n)
{
	static const struct timespec second = { 1, 0 };
	int sig = sigtimedwait(&all, NULL, due ? &second : NULL);
	pid_t p;
	while ((p = waitpid(-1, NULL, WNOHANG)) > 0)
		for (size_t i = 0; i < n; i++)
			if (*mine[i] == p)
				*mine[i] = 0;
	return sig < 0 ? 0 : sig;
}

/* the end, when rc.shutdown is done or took too long: nothing else runs, / is read-only, off. After an update
 * of sinit / stays writable: the running one holds its old file, and the journal repairs that at the next
 * start. Nothing from the disk is used here: after smoke rollback an older sinit lies there */
static _Noreturn void end(bool restart)
{
	kill(-1, SIGKILL);
	pid_t p = fork();
	if (p <= 0) {   /* apart, if possible: a disk that no longer answers would hold this process for good */
		sync();
		mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY | MS_NOATIME, NULL);
		sync();
		if (p == 0)
			_exit(0);
	}
	for (time_t last = now() + WRITE_LIMIT; p > 0 && now() < last;)
		next(true, (pid_t *[]){ &p }, 1);
	if (p > 0)
		say("a disk does not answer", ": going on without it");
	reboot(restart ? RB_AUTOBOOT : RB_POWER_OFF);
	say("the computer can be switched off now", "");
	reboot(RB_HALT_SYSTEM);
	for (;;)
		pause();
}

static _Noreturn void shut_down(bool restart)
{
	pid_t script = -1;
	time_t asked = now();
	while (script && now() - asked < (script < 0 ? 10 : SHUTDOWN_LIMIT)) {
		if (script < 0)
			script = start(BIN "rc.shutdown", restart ? "reboot" : "poweroff");
		next(true, (pid_t *[]){ &script }, 1);   /* asked again: it is on its way */
	}
	if (script)
		say("rc.shutdown did not end", ": going on without it");
	end(restart);
}

int main(void)
{
	if (getpid() != 1)
		return 1;
	sigfillset(&all);
	sigprocmask(SIG_BLOCK, &all, NULL);
	if (chdir("/") != 0)
		say("/", " cannot be entered");
	reboot(RB_DISABLE_CAD);   /* Ctrl+Alt+Del asks here instead of restarting at once */
	setenv("SINIT", "2", 1);
	pid_t init = -1, services = 0;
	/* not there: a cig-base from before sinit 2.0 (an update that was cut off), whose rc.init starts them */
	const bool ours = access(BIN "rc.services", X_OK) == 0;
	for (time_t started = 0;;) {
		const bool wanted = ours && !init && services <= 0;
		if (init < 0)
			init = start(BIN "rc.init", NULL);
		if (wanted && (!started || now() - started >= PAUSE)) {
			if (started && !services)
				say("the services' supervisor ended", ": starting it again");
			started = now();
			services = start(BIN "rc.services", NULL);
		}
		switch (next(init < 0 || (wanted && services <= 0), (pid_t *[]){ &init, &services }, 2)) {
		case SIGUSR1:
		case SIGUSR2:
			shut_down(false);
		case SIGINT:
		case SIGTERM:
			shut_down(true);
		}
	}
}
