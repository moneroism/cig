/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * ui.h - the installer's screens, on ncurses: arrow keys move, Enter chooses,
 * Esc goes back, Space toggles in checklists.
 *
 * CIG_TUI_TRACE=<file>: after every key, the visible screen text is appended to
 * <file> (for testing without looking at the screen).
 */
#ifndef UI_H
#define UI_H

#include <stdbool.h>
#include <stddef.h>

void ui_init(void);
void ui_end(void);

/* a list to choose from; items may have a value shown on the right (NULL = none).
 * Returns the chosen index, or -1 for Esc. *sel is the start/last position. */
int ui_menu(const char *title, const char *text, const char *const *items,
            const char *const *values, int n, int *sel);

/* items with [x]/[ ]: Space toggles, Enter is done. */
void ui_checklist(const char *title, const char *text, const char *const *items, bool *on, int n);

/* a catalog: items under category headings, [x]/[ ] toggled with Space, "/" searches
 * (name, description and category; Enter keeps the filter, Esc clears it); Enter is done.
 * needs[i * n + j]: item i brings j along, shown as [+] while i is on and j itself is not;
 * on[] holds only what the user ticked. needs is own x own: the items from own on are another
 * part of the page, under a wide line with the text below; Tab goes from one part to the other.
 * more: an item that is not ticked but chosen (Space or Enter), -1: none. True: it was.
 * *at is the start/last position. */
bool ui_catalog(const char *title, const char *text, const char *const *groups, const char *const *names,
                const char *const *descs, bool *on, const bool *needs, int own, const char *below, int more, int *at, int n);

/* a line of text; hidden for passwords. false on Esc (buf unchanged). Characters that do not
 * fit or can't be typed here are said to be left out, and Enter then does not take the line
 * yet: nothing is ever shortened unseen. */
bool ui_input(const char *title, const char *prompt, char *buf, size_t n, bool hidden);

bool ui_yesno(const char *title, const char *text, bool def);
/* whether the last screen was left with Esc (the main menu's walk through the sections stops) */
bool ui_escaped(void);
void ui_unfinished(void);   /* as if it were */
void ui_msg(const char *title, const char *text);

/* a long text that scrolls (arrows, PgUp/PgDn, Home/End); Enter or Esc closes it */
void ui_text(const char *title, const char *text);

/* does the text fit above an input line? */
bool ui_fits(const char *text);
/* the screen after another process drew on it */
void ui_resume(void);

/* a message shown while something short runs (no key needed; the next screen replaces it) */
void ui_wait(const char *title, const char *text);
/* Esc was pressed meanwhile (for run_stop); other keys are dropped */
bool ui_esc_pressed(void);

/* a running job: a title and the last lines of its log, redrawn by the caller */
void ui_progress(const char *title, const char *step, const char *logfile);

#endif
