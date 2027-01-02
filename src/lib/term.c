/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* term.c - a full-screen picture in the terminal, shared by clock and pixel (term.h) */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "term.h"

int rows = 24, cols = 80;
volatile sig_atomic_t stop, resized;
static struct termios saved;

/* ---------------- the screen: one buffer, written once per picture ---------------- */

static char *out;
static size_t outlen, outcap;

void putn(const char *s, size_t n)
{
	if (outlen + n > outcap) {
		outcap = (outlen + n) * 2;
		if (!(out = realloc(out, outcap)))
			exit(1);
	}
	memcpy(out + outlen, s, n);
	outlen += n;
}

void put(const char *s)
{
	putn(s, strlen(s));
}

void flush_out(void)
{
	for (size_t off = 0; off < outlen; ) {
		ssize_t w = write(1, out + off, outlen - off);
		if (w < 0 && errno != EINTR)
			break;
		if (w > 0)
			off += (size_t)w;
	}
	outlen = 0;
}

void size_screen(void)
{
	struct winsize ws;
	if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_row && ws.ws_col) {
		rows = ws.ws_row;
		cols = ws.ws_col;
	}
}

/* ---------------- the terminal ---------------- */

static void restore(void)
{
	tcsetattr(0, TCSANOW, &saved);
	put("\033[0m\033[2J\033[H\033[?25h\033[?1049l");
	flush_out();
}

static void on_signal(int sig)
{
	if (sig == SIGWINCH)
		resized = 1;
	else
		stop = 1;
}

void setup(const char *name)
{
	struct termios raw;
	struct sigaction sa = { 0 };
	if (tcgetattr(0, &saved) != 0) {
		fprintf(stderr, "%s: not a terminal\n", name);
		exit(1);
	}
	raw = saved;
	raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
	raw.c_cc[VMIN] = 0;
	raw.c_cc[VTIME] = 0;
	tcsetattr(0, TCSANOW, &raw);
	atexit(restore);
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGQUIT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGWINCH, &sa, NULL);
	put("\033[?1049h\033[?25l\033[2J");
	flush_out();
	size_screen();
}
