/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* term.h - a full-screen picture in the terminal, shared by clock and pixel: one output buffer,
 * the window's size, and the terminal as it was on every exit, Ctrl+C included */
#ifndef TERM_H
#define TERM_H

#include <signal.h>
#include <stddef.h>

extern int rows, cols;
extern volatile sig_atomic_t stop, resized;   /* a signal asked for the end; the window has another size */

void putn(const char *s, size_t n);   /* into the buffer */
void put(const char *s);
void flush_out(void);                 /* the buffer to the terminal, in one go */
void size_screen(void);               /* rows and cols as they are now */
void setup(const char *name);         /* keys one by one without echo, an empty screen, no cursor */

#endif
