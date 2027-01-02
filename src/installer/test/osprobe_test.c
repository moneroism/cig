/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* osprobe_test.c <empty folder> - names of systems, and whose boot files an ESP holds */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../osprobe.h"
#include "../sys.h"

char *xasprintf(const char *fmt, ...)
{
	va_list ap;
	char *s = NULL;
	va_start(ap, fmt);
	if (vasprintf(&s, fmt, ap) < 0)
		exit(1);
	va_end(ap);
	return s;
}
char *xstrdup(const char *s) { return xasprintf("%s", s); }
int run(char *const argv[]) { (void)argv; return 1; }

static int bad;

static void release(const char *text, const char *want)
{
	char out[64] = "";
	bool ok = probe_release(text, out, sizeof(out));
	if (ok != !!*want || (ok && strcmp(out, want)))
		bad = 1, printf("FAIL os-release: got \"%s\", not \"%s\"\n", out, want);
}

static void localtime_is(const char *top, const char *to, const char *want)
{
	char at[512], got[48];
	snprintf(at, sizeof(at), "%s/localtime", top);
	unlink(at);
	if (to && symlink(to, at))
		bad = 1, perror(at);
	probe_localtime(top, "localtime", got, sizeof(got));
	if (strcmp(got, want))
		bad = 1, printf("FAIL localtime -> %s: \"%s\"\n", to ? to : "(none)", got);
	unlink(at);
}

static void esp(const char *top, const char *name, const char *files, const char *os, bool other, bool lone)
{
	char *dir = xasprintf("%s/%s", top, name), *list = xstrdup(files), *save = NULL;
	struct part p = { .kind = K_ESP };
	mkdir(dir, 0700);
	for (char *f = strtok_r(list, " ", &save); f; f = strtok_r(NULL, " ", &save)) {
		char *path = xasprintf("%s/%s", dir, f);
		for (char *c = path + strlen(dir) + 1; (c = strchr(c, '/')); c++) {
			*c = '\0';
			mkdir(path, 0700);
			*c = '/';
		}
		FILE *o = fopen(path, "w");
		if (o)
			fclose(o);
		free(path);
	}
	probe_esp(dir, &p);
	if (strcmp(p.os, os) || p.other_loader != other || p.lone_loader != lone)
		bad = 1, printf("FAIL ESP %s: \"%s\" other %d lone %d\n", name, p.os, p.other_loader, p.lone_loader);
	free(dir);
	free(list);
}

int main(int argc, char **argv)
{
	if (argc < 2)
		return 1;
	localtime_is(argv[1], "/usr/share/zoneinfo/Europe/Kyiv", "Europe/Kyiv");
	localtime_is(argv[1], "../usr/share/zoneinfo/America/New_York", "America/New_York");
	localtime_is(argv[1], "/etc/passwd", "");
	localtime_is(argv[1], NULL, "");
	release("NAME=Void\nID=void\nPRETTY_NAME=\"Void Linux\"\n", "Void Linux");
	release("NAME='Alpine Linux'\nID=alpine\n", "Alpine Linux");
	release("ID=x\nPRETTY_NAME=\"\"\n", "");
	release("", "");
	release("PRETTY_NAME=\"a\033[2J\001b\"\n", "a[2Jb");   /* no control characters reach the screen */
	release("X_PRETTY_NAME=no\nNAME=yes", "yes");
	release("PRETTY_NAME=\"0123456789012345678901234567890123456789012345678901234567890123456789\"",
	        "012345678901234567890123456789012345678901234567890123456789012");
	esp(argv[1], "empty", "", "", false, false);
	esp(argv[1], "windows", "EFI/Microsoft/Boot/bootmgfw.efi EFI/BOOT/BOOTX64.EFI", "starts Windows", true, false);
	esp(argv[1], "void", "EFI/void_grub/grubx64.efi", "starts void_grub", true, false);
	esp(argv[1], "lone", "EFI/BOOT/BOOTX64.EFI", "starts another system", true, true);
	esp(argv[1], "cig", "EFI/BOOT/BOOTX64.EFI EFI/cig/vmlinuz-old.efi", "starts cig", false, false);
	esp(argv[1], "both", "EFI/BOOT/BOOTX64.EFI EFI/cig/x EFI/Microsoft/Boot/bootmgfw.efi", "starts Windows, cig", true, false);
	/* a program that is no boot loader (a firmware update tool): the fallback file is still all there is */
	esp(argv[1], "tool", "EFI/BOOT/BOOTX64.EFI EFI/HP/fwupdx64.efi", "starts HP", true, true);
	esp(argv[1], "nothing", "EFI/Dell/logs/a.txt", "", false, false);
	if (!bad)
		puts("systems on a disk: all checks pass");
	return bad;
}
