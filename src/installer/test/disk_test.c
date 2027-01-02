/* SPDX-License-Identifier: GPL-3.0-or-later */
/* disk_test.c - run scenarios.txt through the C layout code (compare with disk_test.sh) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../disk.h"

#define TOTAL 209715200ULL   /* 100 GiB in 512-byte sectors */

static bool win;   /* the disk of windows.dump */
static const char *fs_of(const char *dev)
{
	if (win)
		return strchr("34", dev[strlen(dev) - 1]) ? "ntfs" : dev[strlen(dev) - 1] == '1' ? "vfat" : "";
	switch (dev[strlen(dev) - 1]) {
	case '1': return "vfat";
	case '2': return "ntfs";
	default:  return "ext4";
	}
}

static char *slurp(const char *p)
{
	FILE *f = fopen(p, "rb");
	static char buf[65536];
	size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
	if (f)
		fclose(f);
	buf[n] = '\0';
	return buf;
}

static char *xdup(const char *s)
{
	char *d = strdup(s);
	return d ? d : (exit(1), d);
}

static enum kind kind_of(const char *k)
{
	return !strcmp(k, "esp") ? K_ESP : !strcmp(k, "swap") ? K_SWAP : K_LINUX;
}

/* numbers typed for the auto layout, and what fits */
static int numbers(void)
{
	static const struct { const char *s; int g; } n[] = {
		{ "40", 40 }, { "0", 0 }, { "40G", 40 }, { " 40 g ", 40 }, { "007", 7 },
		{ "", -1 }, { " ", -1 }, { "-1", -1 }, { "+1", -1 }, { "4.5", -1 }, { "4,5", -1 }, { "4x", -1 },
		{ "40GB", -1 }, { "4 0", -1 }, { "0x20", -1 }, { "1e3", -1 }, { "lots", -1 }, { "G", -1 },
	};
	int bad = 0;
	unsigned g;
	for (size_t i = 0; i < sizeof(n) / sizeof(*n); i++) {
		bool ok = parse_g(n[i].s, &g);
		if (ok != (n[i].g >= 0) || (ok && g != (unsigned)n[i].g))
			bad = 1, printf("FAIL parse_g \"%s\"\n", n[i].s);
	}
	static const char *const huge[] = { "4294967296", "4294967300", "18446744073709551646", "99999999999999999999999999" };
	for (size_t i = 0; i < 4; i++)   /* never wraps around to a small number */
		if (!parse_g(huge[i], &g) || g < 100000000)
			bad = 1, printf("FAIL parse_g %s: %u\n", huge[i], g);
	/* the largest values fit, one more does not: on disks of any size */
	static struct layout l;
	for (uint64_t mib = ROOT_MIB + AUTO_MIB; mib < 5000000; mib += mib / 97 + 1)
		for (int home = 0; home < 2; home++) {
			unsigned root = home ? auto_max_root(mib) : 20;
			if (home && root < 20)
				continue;
			for (int more = 0; more < 2; more++) {
				unsigned r = home && more ? 20 : root, w = auto_max_swap(mib, home, r);
				layout_clear(&l, "sda", 512, mib * 2048);
				layout_auto(&l, home, r, w);
				char *e = layout_check(&l);
				if (*e)
					bad = 1, printf("FAIL %llu MiB, /home %d, / %u, swap %u: %s", (unsigned long long)mib, home, r, w, e);
				free(e);
				layout_clear(&l, "sda", 512, mib * 2048);
				layout_auto(&l, home, r, w + 1);
				e = layout_check(&l);
				if (!*e)
					bad = 1, printf("FAIL %llu MiB: swap %u fits too\n", (unsigned long long)mib, w + 1);
				free(e);
			}
		}
	/* a copy is its own: clearing one leaves the other */
	static struct layout a, b;
	layout_load(&a, "sda", 512, TOTAL, slurp("fixture.dump"), fs_of);
	layout_set_mount(&a, 0, "/boot");
	layout_set_mount(&a, 2, "/");
	layout_copy(&b, &a);
	layout_place(&a);
	layout_place(&b);
	char *x = table_script(&a);
	layout_clear(&a, "sda", 512, TOTAL);
	char *y = table_script(&b);
	if (strcmp(x, y))
		bad = 1, puts("FAIL layout_copy");
	free(x);
	free(y);
	/* 4096-byte sectors: a new ESP of 100M would have too few clusters for FAT32 */
	for (int big = 0; big < 2; big++) {
		layout_clear(&a, "nvme0n1", 4096, TOTAL / 8);
		layout_new(&a, K_ESP, (big ? 260ULL << 20 : 100ULL << 20) / 4096, "/boot");
		layout_new(&a, K_LINUX, 0, "/");
		x = layout_check(&a);
		if (big ? *x != 0 : !strstr(x, "at least 260M"))
			bad = 1, printf("FAIL the ESP on 4096-byte sectors: %s\n", x);
		free(x);
	}
	/* a disk with more partitions than the table here: refused, none of them is lost */
	static char many[65536];
	size_t k = (size_t)snprintf(many, sizeof(many), "label: gpt\nfirst-lba: 34\nlast-lba: 209715166\n\n");
	for (int i = 1; i <= MAX_PARTS + 1; i++)
		k += (size_t)snprintf(many + k, sizeof(many) - k, "/dev/sda%d : start=%d, size=2048, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4\n", i, i * 2048);
	layout_load(&a, "sda", 512, TOTAL, many, fs_of);
	x = layout_check(&a);
	if (!strstr(x, "more than 128 partitions"))
		bad = 1, puts("FAIL more partitions than fit");
	free(x);
	return bad;
}

int main(void)
{
	static struct layout l;
	if (numbers())
		return 1;
	char line[512], *dump = xdup(slurp("fixture.dump")), *windows = xdup(slurp("windows.dump")), *mbr = xdup(slurp("mbr.dump"));
	FILE *sc = fopen("scenarios.txt", "r");
	while (sc && fgets(line, sizeof(line), sc)) {
		if (line[0] == '#' || line[0] == '\n')
			continue;
		line[strcspn(line, "\n")] = '\0';
		char *bar = strchr(line, '|'), *save = NULL;
		*bar = '\0';
		char *name = strtok(line, " ");
		printf("== %s\n", name);
		layout_clear(&l, "sda", 512, TOTAL);
		for (char *c = strtok_r(bar + 1, ";", &save); c; c = strtok_r(NULL, ";", &save)) {
			char a[16] = "", b[16] = "", d[32] = "", e[32] = "";
			sscanf(c, "%15s %15s %31s %31s", a, b, d, e);
			if (!strcmp(a, "auto"))
				layout_auto(&l, !strcmp(b, "yes"), (unsigned)atoi(d), (unsigned)atoi(e));
			else if (!strcmp(a, "load")) {
				win = !strcmp(b, "windows");
				layout_load(&l, "sda", 512, TOTAL, !strcmp(b, "windows") ? windows : !strcmp(b, "mbr") ? mbr : dump, fs_of);
			} else if (!strcmp(a, "alongside"))
				layout_alongside(&l, !strcmp(b, "yes"), (unsigned)atoi(d), (unsigned)atoi(e));
			else if (!strcmp(a, "lone"))   /* as osprobe.c would find it */
				l.p[atoi(b) - 1].lone_loader = true;
			else if (!strcmp(a, "gap"))
				printf("largest free space: %llu MiB\n", (unsigned long long)(layout_gap(&l) >> 11));
			else if (!strcmp(a, "show")) {   /* the bars and the list the screens show */
				layout_place(&l);
				for (int after = 0; after < 2; after++) {
					char *bar2 = layout_bar(&l, after, 76);
					printf("%s\n", bar2);
					if (strlen(bar2) != 76)
						printf("FAIL: the bar has %zu characters\n", strlen(bar2));
					free(bar2);
				}
				char *pl = layout_plan(&l);
				printf("%s", pl);
				free(pl);
			}
			else if (!strcmp(a, "wipe"))
				layout_clear(&l, "sda", 512, TOTAL);
			else if (!strcmp(a, "mount"))
				layout_set_mount(&l, atoi(b) - 1, strcmp(d, "-") ? d : "");
			else if (!strcmp(a, "format"))
				l.p[atoi(b) - 1].format = !strcmp(d, "yes");
			else if (!strcmp(a, "flags"))   /* what happens to each partition */
				for (int i = 0; i < l.n; i++)
					printf("partition %d: %s, %s\n", i + 1, *l.p[i].mount ? l.p[i].mount : "not used",
					       l.p[i].isnew ? "new" : l.p[i].format ? "FORMAT" : "keep");
			else if (!strcmp(a, "del"))
				layout_del(&l, atoi(b) - 1);
			else if (!strcmp(a, "new")) {
				uint64_t s;
				const char *bad = parse_size(d, 512, &s);
				if (bad) {
					printf("size %s: %s\n", d, bad);
					continue;
				}
				int i = layout_new(&l, kind_of(b), s, "");
				layout_set_mount(&l, i, strcmp(e, "-") ? e : "");
			}
		}
		char *err = layout_check(&l);
		puts("problems:");
		for (char *p = strtok(err, "\n"); p; p = strtok(NULL, "\n"))
			printf("P %s\n", p);
		if (!*err) {   /* installable: the table sfdisk would get */
			char *t = table_script(&l);
			printf("table:\n%s", t);
			free(t);
		}
		free(err);
	}
	if (sc)
		fclose(sc);
	free(dump);
	free(windows);
	free(mbr);
	return 0;
}
