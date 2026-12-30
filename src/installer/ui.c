/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* ui.c - ncurses screens for the installer */
#include <limits.h>
#include <curses.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

#define KEY_ESC 27

static FILE *trace_f;
static bool active;   /* ncurses started; without it (--answers) messages are plain text */

void ui_init(void)
{
	active = true;
	const char *t = getenv("CIG_TUI_TRACE");
	if (t && !(trace_f = fopen(t, "a")))
		perror(t);
	initscr();
	cbreak();
	noecho();
	keypad(stdscr, TRUE);
	set_escdelay(25);
	curs_set(0);
	if (has_colors()) {
		start_color();
		use_default_colors();
		/* greys only (the developer, 2026-11-26: cyan was painful to look at) */
		init_pair(1, COLOR_BLACK, COLOR_WHITE);   /* selection */
		init_pair(2, -1, -1);                     /* titles, frames */
	}
}

void ui_resume(void)
{
	if (active) {
		endwin();   /* the next refresh sets the terminal up again and draws everything */
		clearok(curscr, TRUE);
	}
}

void ui_end(void)
{
	if (!active)
		return;
	active = false;
	endwin();
	if (trace_f)
		fclose(trace_f);
}

/* the screen as text, after each key (CIG_TUI_TRACE) */
static void trace_screen(int key)
{
	char line[512];
	if (!trace_f)
		return;
	fprintf(trace_f, "---- key %d\n", key);
	for (int y = 0; y < LINES; y++) {
		if (mvinnstr(y, 0, line, COLS < 511 ? COLS : 511) == ERR)
			line[0] = '\0';
		size_t n = strlen(line);
		while (n && line[n - 1] == ' ')
			line[--n] = '\0';
		fprintf(trace_f, "%s\n", line);
	}
	fflush(trace_f);
}

static bool escaped;   /* the last key closed something with Esc (ui_escaped) */

static int key(void)
{
	int k;
	errno = 0;
	while ((k = getch()) == ERR && errno == EINTR)
		errno = 0;
	if (k == ERR) {   /* the terminal is gone (and SIGHUP ignored): nobody can answer any more */
		ui_end();
		fputs("cig installer: no terminal to read keys from\n", stderr);
		exit(1);
	}
	if (k == '\r')
		k = '\n';
	escaped = k == KEY_ESC;
	return k;
}

bool ui_escaped(void)
{
	return escaped;
}

void ui_unfinished(void)
{
	escaped = true;
}

/* frame and title; returns the first free row */
static int frame(const char *title)
{
	erase();
	attron(COLOR_PAIR(2) | A_BOLD);
	mvprintw(0, 1, "cig installer");
	attroff(A_BOLD);
	mvhline(1, 0, ACS_HLINE, COLS);
	attroff(COLOR_PAIR(2));
	attron(A_BOLD);
	mvprintw(2, 1, "%s", title);
	attroff(A_BOLD);
	return 4;
}

static void footer(const char *keys)
{
	attron(COLOR_PAIR(2));
	mvhline(LINES - 2, 0, ACS_HLINE, COLS);
	attroff(COLOR_PAIR(2));
	mvprintw(LINES - 1, 1, "%s", keys);
}

/* the length of the text's first line, wrapped at the last space before the screen's edge */
static int line_len(const char *p)
{
	int w = COLS - 3, len = (int)strcspn(p, "\n");
	if (len > w) {
		int cut = w;
		while (cut > 0 && p[cut] != ' ')
			cut--;
		len = cut > 0 ? cut : w;
	}
	return len;
}

static const char *next_line(const char *p)
{
	p += line_len(p);
	return *p == '\n' || *p == ' ' ? p + 1 : p;
}

static int text_rows(const char *text)
{
	int n = 0;
	for (const char *p = text; p && *p; p = next_line(p))
		n++;
	return n;
}

/* text with newlines, wrapped at the screen width, up to row end; returns the next row */
static int text_until(int y, const char *text, int end)
{
	for (const char *p = text; p && *p && y < end; p = next_line(p))
		mvprintw(y++, 2, "%.*s", line_len(p), p);
	return y;
}

static int text_block(int y, const char *text)
{
	return text_until(y, text, LINES - 3);
}

bool ui_fits(const char *text)
{
	return text_rows(text) <= LINES - 10;   /* title, field, note and keys */
}

/* a menu's text, leaving rows for the items: a long one is cut on a small screen, "?" shows it */
static int menu_text(int y, const char *text, int items, bool *cut)
{
	int room = LINES - 4 - y - (items < 6 ? items : 6);
	*cut = text && text_rows(text) > room;
	if (!text)
		return y;
	if (*cut) {
		y = text_until(y, text, y + (room > 1 ? room - 1 : 0));
		mvprintw(y++, 2, "... (? shows the whole text)");
	} else {
		y = text_block(y, text);
	}
	return y + 1;
}

/* the selected row, visible without colours too */
static void lit(bool on)
{
	int a = has_colors() ? (int)(COLOR_PAIR(1) | A_BOLD) : (int)A_REVERSE;
	if (on)
		attron(a);
	else
		attroff(a);
}

int ui_menu(const char *title, const char *text, const char *const *items,
            const char *const *values, int n, int *sel)
{
	int cur = sel && *sel >= 0 && *sel < n ? *sel : 0, top = 0;
	for (;;) {
		int k, rows, wname = 0;
		bool cut;
		int y = menu_text(frame(title), text, n, &cut);
		rows = LINES - 3 - y;
		if (rows < 1)
			rows = 1;
		for (int i = 0; i < n; i++)
			if ((int)strlen(items[i]) > wname)
				wname = (int)strlen(items[i]);
		if (wname > COLS - 5)
			wname = COLS - 5;
		if (cur < top)
			top = cur;
		if (cur >= top + rows)
			top = cur - rows + 1;
		for (int i = top; i < n && i < top + rows; i++) {
			if (i == cur)
				lit(true);
			mvprintw(y + i - top, 2, " %-*.*s ", wname, wname, items[i]);
			if (values && values[i])
				printw(" %.*s", COLS - wname - 8 > 0 ? COLS - wname - 8 : 0, values[i]);
			if (i == cur)
				lit(false);
		}
		footer("Up/Down move   Enter choose   Esc back");
		refresh();
		k = key();
		switch (k) {
		case KEY_UP: case 'k': cur = cur > 0 ? cur - 1 : n - 1; break;
		case KEY_DOWN: case 'j': cur = cur < n - 1 ? cur + 1 : 0; break;
		case KEY_HOME: cur = 0; break;
		case KEY_END: cur = n - 1; break;
		case KEY_PPAGE: cur = cur > rows ? cur - rows : 0; break;
		case KEY_NPAGE: cur = cur + rows < n ? cur + rows : n - 1; break;
		case '\n':
			if (sel)
				*sel = cur;
			trace_screen(k);
			return cur;
		case KEY_ESC: case 'q':
			escaped = true;
			trace_screen(k);
			return -1;
		case '?':
			if (cut)
				ui_text(title, text);
			break;
		}
		trace_screen(k);
	}
}

void ui_checklist(const char *title, const char *text, const char *const *items, bool *on, int n)
{
	int cur = 0, top = 0;
	for (;;) {
		int rows, k;
		bool cut;
		int y = menu_text(frame(title), text, n, &cut);
		rows = LINES - 3 - y;
		if (rows < 1)
			rows = 1;
		if (cur < top)
			top = cur;
		if (cur >= top + rows)
			top = cur - rows + 1;
		for (int i = top; i < n && i < top + rows; i++) {
			if (i == cur)
				lit(true);
			mvprintw(y + i - top, 2, " [%c] %-*.*s ", on[i] ? 'x' : ' ', COLS - 12, COLS - 12, items[i]);
			if (i == cur)
				lit(false);
		}
		footer("Up/Down move   Space toggle   Enter done");
		refresh();
		k = key();
		switch (k) {
		case KEY_UP: case 'k': cur = cur > 0 ? cur - 1 : n - 1; break;
		case KEY_DOWN: case 'j': cur = cur < n - 1 ? cur + 1 : 0; break;
		case ' ': on[cur] = !on[cur]; break;
		case '?':
			if (cut)
				ui_text(title, text);
			break;
		case '\n': case KEY_ESC:
			trace_screen(k);
			return;
		}
		trace_screen(k);
	}
}

/* case-insensitive: does s contain the (lowercase) needle? */
static bool has_text(const char *s, const char *needle)
{
	size_t nl = strlen(needle);
	for (; *s; s++) {
		size_t i = 0;
		while (i < nl && s[i] && (s[i] | 0x20) == needle[i])
			i++;
		if (i == nl)
			return true;
	}
	return !nl;
}

/* a line about item i of a catalog: which ticked ones bring it along, or what it brings along */
static void catalog_note(int y, const char *const *names, const bool *on, const bool *needs, int n, int i, bool along)
{
	char line[512];
	int len = 0, count = 0;
	for (int j = 0; j < n; j++)
		if (along ? on[j] && needs[j * n + i] : needs[i * n + j]) {
			if (len < (int)sizeof(line) - 1)
				len += snprintf(line + len, sizeof(line) - (size_t)len, "%s%s", count ? ", " : "", names[j]);
			count++;
		}
	char all[640];
	if (along)
		snprintf(all, sizeof(all), "%s comes along: needed by %s", names[i], line);
	else if (count)
		snprintf(all, sizeof(all), "%s brings along: %s", names[i], line);
	else
		snprintf(all, sizeof(all), "%s: nothing else here has to be chosen for it", names[i]);
	mvprintw(y, 2, "%.*s", COLS - 4, all);
}

/* rows of a catalog that are no items: a category's heading is -1 - item, these are the wide line between its parts */
enum { WIDE_GAP = INT_MIN, WIDE_LINE, WIDE_TEXT, WIDE_END };

static void wide(int y, int row, const char *text)
{
	attron(COLOR_PAIR(2) | A_BOLD);
	if (row == WIDE_LINE)
		mvhline(y, 2, '=', COLS - 4);
	else if (row == WIDE_TEXT)
		mvprintw(y, COLS > (int)strlen(text) + 4 ? (COLS - (int)strlen(text)) / 2 : 2, "%.*s", COLS - 4, text);
	attroff(COLOR_PAIR(2) | A_BOLD);
}

bool ui_catalog(const char *title, const char *text, const char *const *groups, const char *const *names,
                const char *const *descs, bool *on, const bool *needs, int own, const char *below, int more, int *at, int n)
{
	char filter[48] = "";
	bool typing = false;
	int sel = *at < n ? *at : 0, top = 0, wname = 0;
	int *rows = malloc(((size_t)n * 2 + 6) * sizeof(int));   /* >= 0 an item, < 0 a heading */
	if (!rows)
		exit(1);
	for (int i = 0; i < n; i++)
		if ((int)strlen(names[i]) > wname)
			wname = (int)strlen(names[i]);
	if (wname > COLS / 3)   /* a few very long names do not take the descriptions' room */
		wname = COLS / 3;
	for (;;) {
		/* the visible rows: matching items, a heading wherever the category changes */
		int nr = 0, pos = -1, k;
		bool parted = false;
		const char *last = NULL;
		for (int i = 0; i < n; i++) {
			if (!has_text(names[i], filter) && !has_text(descs[i], filter) && !has_text(groups[i], filter))
				continue;
			if (i >= own && !parted) {
				static const int line[] = { WIDE_GAP, WIDE_LINE, WIDE_TEXT, WIDE_LINE, WIDE_GAP };
				for (int l = nr ? 0 : 1; l < 5; l++)
					rows[nr++] = line[l];
				parted = true;
			}
			if (!last || strcmp(last, groups[i]))
				rows[nr++] = -1 - i;
			last = groups[i];
			if (i == sel)
				pos = nr;
			rows[nr++] = i;
		}
		if (pos < 0)   /* the selection was filtered out: the first match */
			for (int r = 0; r < nr && pos < 0; r++)
				if (rows[r] >= 0) {
					pos = r;
					sel = rows[r];
				}

		int height;
		bool cut;
		int y = menu_text(frame(title), text, 6, &cut);
		if (typing || *filter) {
			mvprintw(y, 2, "Search: %s%s", filter, typing ? "_" : "");
			y += 2;
		}
		height = LINES - 5 - y;   /* a line about the item below the list */
		if (height < 1)
			height = 1;
		if (pos >= 0 && pos - 1 < top)   /* keep the item's heading in view when possible */
			top = pos > 0 && rows[pos - 1] < 0 ? pos - 1 : pos;
		if (pos >= top + height)
			top = pos - height + 1;
		if (nr == 0)
			mvprintw(y, 2, "(nothing matches \"%s\")", filter);
		for (int r = top; r < nr && r < top + height; r++) {
			if (rows[r] < WIDE_END) {
				wide(y + r - top, rows[r], below);
				continue;
			}
			if (rows[r] < 0) {
				attron(COLOR_PAIR(2) | A_BOLD);
				mvprintw(y + r - top, 2, "%s", groups[-1 - rows[r]]);
				attroff(COLOR_PAIR(2) | A_BOLD);
				continue;
			}
			int i = rows[r], w = COLS - wname - 14;
			bool along = false;
			for (int j = 0; j < own && i < own && !on[i] && !along; j++)
				along = on[j] && needs[j * own + i];
			if (r == pos)
				lit(true);
			mvprintw(y + r - top, 3, " %s %-*.*s  %-*.*s", i == more ? "-->" : on[i] ? "[x]" : along ? "[+]" : "[ ]", wname, wname, names[i],
			         w > 0 ? w : 0, w > 0 ? w : 0, descs[i]);
			if (r == pos) {
				lit(false);
				if (i < own)
					catalog_note(LINES - 4, names, on, needs, own, i, along);
			}
		}
		footer(typing ? "Type to search   Enter keep   Esc clear"
		       : own < n ? "Up/Down move   Space toggle   / search   Tab other part   Enter done"
		                 : "Up/Down move   Space toggle   / search   Enter done");
		refresh();
		k = key();
		if (typing) {
			size_t len = strlen(filter);
			if (k == '\n') {
				typing = false;
			} else if (k == KEY_ESC) {
				typing = false;
				filter[0] = '\0';
			} else if ((k == KEY_BACKSPACE || k == 127 || k == 8) && len) {
				filter[len - 1] = '\0';
			} else if (k >= 32 && k < 127 && len + 1 < sizeof(filter)) {
				filter[len] = (char)(k >= 'A' && k <= 'Z' ? k + 32 : k);
				filter[len + 1] = '\0';
			}
			trace_screen(k);
			continue;
		}
		int step = 0;
		switch (k) {
		case KEY_UP: case 'k': step = -1; break;
		case KEY_DOWN: case 'j': step = 1; break;
		case KEY_PPAGE: step = -height; break;
		case KEY_NPAGE: step = height; break;
		case ' ':
			if (pos >= 0 && sel == more)
				goto out;
			if (pos >= 0)
				on[sel] = !on[sel];
			break;
		case '\t':
			for (int r = 0; r < nr; r++)   /* the first item of the other part */
				if (rows[r] >= 0 && (rows[r] >= own) != (sel >= own)) {
					sel = rows[r];
					top = r > 6 ? r - 6 : 0;   /* with the wide line */
					break;
				}
			break;
		case '/':
			typing = true;
			break;
		case '?':
			if (cut)
				ui_text(title, text);
			break;
		case KEY_ESC:
			if (*filter) {
				filter[0] = '\0';
				break;
			}
			/* fall through */
		case '\n':
		out:
			trace_screen(k);
			free(rows);
			*at = sel;
			return k != KEY_ESC && pos >= 0 && sel == more;
		}
		/* move over items, skipping headings; stop at the ends */
		for (int r = pos, left = step < 0 ? -step : step; step && pos >= 0 && left > 0; ) {
			r += step < 0 ? -1 : 1;
			if (r < 0 || r >= nr)
				break;
			if (rows[r] >= 0) {
				sel = rows[r];
				left--;
			}
		}
		trace_screen(k);
	}
}

bool ui_input(const char *title, const char *prompt, char *buf, size_t n, bool hidden)
{
	char *edit = calloc(n, 1);
	size_t len;
	if (!edit)
		return false;
	snprintf(edit, n, "%s", hidden ? "" : buf);
	len = strlen(edit);
	curs_set(1);
	bool lost = false;      /* something typed was left out since the last Enter */
	char note[200] = "";
	for (;;) {
		int y = text_until(frame(title), prompt, LINES - 7) + 1, k;
		size_t room = COLS > 12 ? (size_t)COLS - 7 : 5, from = len > room ? len - room : 0;   /* a long line: its end */
		mvprintw(y, 2, from ? "<" : ">");
		move(y, 4);
		for (size_t i = from; i < len; i++)
			addch(hidden ? '*' : (unsigned char)edit[i]);
		text_block(y + 2, note);
		footer("Enter accept   Ctrl-U clear   Esc cancel");
		move(y, 4 + (int)(len - from));
		refresh();
		k = key();
		trace_screen(hidden && k >= 32 && k <= 255 ? '*' : k);   /* never a password (or a byte of a UTF-8 one) in the trace */
		if (k == '\n' && lost) {   /* not yet: the line is not what was typed */
			lost = false;
			size_t l = strlen(note);
			if (hidden) {
				explicit_bzero(edit, n);
				len = 0;
			}
			snprintf(note + l, sizeof(note) - l, hidden ? " Type another one." : " Check the line, then Enter.");
			continue;
		}
		if (k == '\n') {
			snprintf(buf, n, "%s", edit);
			break;
		}
		if (k == KEY_ESC) {
			explicit_bzero(edit, n);
			free(edit);
			curs_set(0);
			return false;
		}
		if ((k == KEY_BACKSPACE || k == 127 || k == 8) && len) {
			edit[--len] = '\0';
		} else if (k == 21) {   /* Ctrl-U */
			explicit_bzero(edit, n);
			len = 0;
			lost = false;
			note[0] = '\0';
		} else if (k >= 32 && k < 127 && len + 1 < n) {
			edit[len++] = (char)k, edit[len] = '\0';
		} else if (k >= 32 && k < 256 && k != 127) {
			lost = true;
			if (k < 127)
				snprintf(note, sizeof(note), "The rest was not taken: at most %zu characters fit here.", n - 1);
			else
				snprintf(note, sizeof(note), "A character was not taken: only the letters a-z, digits and symbols of a "
				         "US keyboard work here.");
		}
	}
	explicit_bzero(edit, n);   /* passwords: don't leave copies around */
	free(edit);
	curs_set(0);
	return true;
}

bool ui_yesno(const char *title, const char *text, bool def)
{
	static const char *const items[] = { "Yes", "No" };
	int sel = def ? 0 : 1;
	return ui_menu(title, text, items, NULL, 2, &sel) == 0;
}

void ui_msg(const char *title, const char *text)
{
	int k;
	if (!active) {
		printf("\n== %s\n%s\n", title, text);
		fflush(stdout);
		return;
	}
	frame(title);
	text_block(4, text);
	footer("Enter continue");
	refresh();
	do {
		k = key();
		trace_screen(k);
	} while (k != '\n' && k != KEY_ESC);
}

void ui_text(const char *title, const char *text)
{
	if (!active) {
		printf("\n== %s\n%s\n", title, text);
		fflush(stdout);
		return;
	}
	/* wrapped lines, as text_block wraps them */
	const char **line = NULL;
	int *len = NULL, n = 0, cap = 0;
	for (const char *p = text; p && *p; p = next_line(p)) {
		if (n == cap) {
			cap = cap ? cap * 2 : 64;
			const char **nl = realloc(line, (size_t)cap * sizeof(*line));
			int *nn = realloc(len, (size_t)cap * sizeof(*len));
			if (!nl || !nn)
				exit(1);
			line = nl;
			len = nn;
		}
		line[n] = p;
		len[n++] = line_len(p);
	}
	int top = 0, k;
	for (;;) {
		int rows = LINES - 7, last = n - rows > 0 ? n - rows : 0;
		if (top > last)
			top = last;
		if (top < 0)
			top = 0;
		frame(title);
		for (int i = 0; i < rows && top + i < n; i++)
			mvprintw(4 + i, 2, "%.*s", len[top + i], line[top + i]);
		footer(n > rows ? "Up/Down PgUp/PgDn scroll   Enter continue" : "Enter continue");
		if (n > rows)
			mvprintw(LINES - 1, COLS - 16, "%3d-%d of %d", top + 1, top + rows < n ? top + rows : n, n);
		refresh();
		k = key();
		trace_screen(k);
		if (k == '\n' || k == KEY_ESC)
			break;
		if (k == KEY_UP)
			top--;
		else if (k == KEY_DOWN)
			top++;
		else if (k == KEY_PPAGE)
			top -= rows;
		else if (k == KEY_NPAGE || k == ' ')
			top += rows;
		else if (k == KEY_HOME)
			top = 0;
		else if (k == KEY_END)
			top = last;
	}
	free(line);
	free(len);
}

void ui_wait(const char *title, const char *text)
{
	if (!active) {
		printf("%s: %s\n", title, text);
		fflush(stdout);
		return;
	}
	frame(title);
	text_block(4, text);
	refresh();
}

bool ui_esc_pressed(void)
{
	if (!active)
		return false;
	bool esc = false;
	nodelay(stdscr, TRUE);
	for (int k; !esc && (k = getch()) != ERR; ) {
		trace_screen(k);
		esc = k == KEY_ESC;
	}
	nodelay(stdscr, FALSE);
	escaped |= esc;
	return esc;
}

void ui_progress(const char *title, const char *step, const char *logfile)
{
	char lines[64][256];
	int n = 0, y, rows;
	FILE *f;
	if (!active) {   /* each step once; the log has the details */
		static char last[256];
		if (strcmp(last, step)) {
			snprintf(last, sizeof(last), "%s", step);
			printf("==> %s\n", step);
			fflush(stdout);
		}
		return;
	}
	y = frame(title);
	f = logfile ? fopen(logfile, "r") : NULL;
	attron(A_BOLD);
	mvprintw(y++, 2, "==> %s", step);
	attroff(A_BOLD);
	y++;
	rows = LINES - 3 - y;
	if (rows > 64)
		rows = 64;
	while (f && rows > 0 && fgets(lines[n % rows], sizeof(lines[0]), f))
		n++;
	if (f)
		fclose(f);
	for (int i = n > rows ? n - rows : 0; i < n; i++) {
		char *l = lines[i % rows];
		l[strcspn(l, "\n")] = '\0';
		mvprintw(y++, 2, "%.*s", COLS - 4, l);
	}
	footer("installing - this can take hours when compiling");
	refresh();
}
