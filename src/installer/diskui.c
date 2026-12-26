/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* diskui.c - the disk screen: choose a disk, auto layout or the partition editor */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

#include "state.h"
#include "ui.h"

char *size_h(unsigned long long b)
{
	if (b >= 1ULL << 40)
		return xasprintf("%.1fT", (double)b / (double)(1ULL << 40));
	if (b >= 1ULL << 30) {   /* 19.5G never looks like 20G */
		double g = (double)b / (double)(1ULL << 30);
		return xasprintf(g < 100 && g - (double)(int)g >= 0.05 && g - (double)(int)g < 0.95 ? "%.1fG" : "%.0fG", g);
	}
	return xasprintf("%.0fM", (double)b / (double)(1ULL << 20));
}

static unsigned long long sysnum(const char *path)
{
	char *t = read_text(path);
	unsigned long long v = t ? strtoull(t, NULL, 10) : 0;
	free(t);
	return v;
}

/* the disk this system runs from (never offered) */
static char *system_disk(void)
{
	struct stat st;
	DIR *d;
	struct dirent *e;
	char *found = NULL;
	if (stat("/", &st) != 0 || !(d = opendir("/sys/class/block")))
		return NULL;
	char *want = xasprintf("%u:%u", major(st.st_dev), minor(st.st_dev));
	while (!found && (e = readdir(d))) {
		char *p = xasprintf("/sys/class/block/%s/dev", e->d_name), *v = read_text(p);
		if (v && !strncmp(v, want, strlen(want)) && (v[strlen(want)] == '\n' || !v[strlen(want)])) {
			char *part = xasprintf("/sys/class/block/%s/partition", e->d_name);
			if (file_exists(part)) {   /* a partition: its parent disk */
				char *link = xasprintf("/sys/class/block/%s/..", e->d_name), real[512];
				if (realpath(link, real))
					found = xstrdup(strrchr(real, '/') + 1);
				free(link);
			} else {
				found = xstrdup(e->d_name);
			}
			free(part);
		}
		free(v);
		free(p);
	}
	closedir(d);
	free(want);
	return found;
}

static const char *fs_of(const char *dev)
{
	static char fs[16];
	char *argv[] = { "blkid", (char *)dev, NULL }, *out = capture(argv), *t;
	fs[0] = '\0';
	if (out && (t = strstr(out, " TYPE=\"")))
		snprintf(fs, sizeof(fs), "%.*s", (int)strcspn(t + 7, "\""), t + 7);
	free(out);
	return fs;
}

static unsigned long long sect_of(const char *disk)
{
	char *p = xasprintf("/sys/block/%s/queue/logical_block_size", disk);
	unsigned long long s = sysnum(p);
	free(p);
	return s ? s : 512;
}

static unsigned long long sectors_of(const char *disk)   /* in logical sectors */
{
	char *p = xasprintf("/sys/block/%s/size", disk);
	unsigned long long s = sysnum(p) * 512 / sect_of(disk);
	free(p);
	return s;
}

static void load(struct state *s)
{
	char *d = xasprintf("/dev/%s", s->disk), *argv[] = { "sfdisk", "-d", d, NULL }, *dump = capture(argv);
	layout_load(&s->lay, s->disk, sect_of(s->disk), sectors_of(s->disk), dump, fs_of);
	free(dump);
	free(d);
}

/* problems of the layout, or NULL; includes asking sfdisk without writing anything */
static char *problems(struct state *s)
{
	char *err = layout_check(&s->lay);
	if (*err)
		return err;
	free(err);
	char *script = table_script(&s->lay), *d = xasprintf("/dev/%s", s->disk);
	char *argv[] = { "sfdisk", "--no-act", "-q", d, NULL };
	int rc = run_input(argv, script);
	free(script);
	free(d);
	return rc ? xstrdup("sfdisk rejects this table (details in the log)") : NULL;
}

static const char *kind_name(enum kind k)
{
	return k == K_ESP ? "esp" : k == K_LINUX ? "linux" : k == K_SWAP ? "swap" : "other";
}

static void choose_mount(struct state *s, int i)
{
	struct part *p = &s->lay.p[i];
	const char *opts[4];
	int n = 0, sel = 0;
	switch (p->kind) {
	case K_ESP: opts[n++] = "/boot"; break;
	case K_SWAP: opts[n++] = "swap"; break;
	case K_LINUX: opts[n++] = "/"; opts[n++] = "/home"; break;
	default:
		ui_msg("Mount point", "This partition type can't be used by cig. Delete it and add a new one.");
		return;
	}
	opts[n++] = "not used";
	/* its mount point now, or the first one no other partition has: Enter never takes one away */
	bool found = false;
	for (int o = 0; o < n - 1 && !found; o++)
		if (!strcmp(p->mount, opts[o]))
			sel = o, found = true;
	for (int o = 0; o < n && !found; o++) {
		bool taken = false;
		for (int j = 0; j < s->lay.n && o < n - 1; j++)
			taken |= j != i && !strcmp(s->lay.p[j].mount, opts[o]);
		if (!taken)
			sel = o, found = true;
	}
	int c = ui_menu("Mount point", "Where the new system uses this partition:", opts, NULL, n, &sel);
	if (c < 0)
		return;
	if (!layout_set_mount(&s->lay, i, c == n - 1 ? "" : opts[c]))
		ui_msg("Mount point", "That mount point doesn't fit this partition type.");
}

static void add_part(struct state *s)
{
	static const char *const kinds[] = { "linux", "ESP (EFI system partition)", "swap" };
	static const enum kind kv[] = { K_LINUX, K_ESP, K_SWAP };
	char size[32] = "";
	int sel = 0, k = ui_menu("Add a partition", "Type:", kinds, NULL, 3, &sel);
	uint64_t sectors;
	if (k < 0)
		return;
	for (const char *bad = ""; bad;) {
		if (!ui_input("Add a partition", "Size, e.g. 512M, 40G, 1T, or rest:", size, sizeof(size), false))
			return;
		if ((bad = parse_size(size, s->lay.sect, &sectors)))
			ui_msg("Add a partition", bad);
	}
	int i = layout_new(&s->lay, kv[k], sectors, "");
	if (i < 0)
		ui_msg("Add a partition", "There is no room for another partition in the table.");
	else
		choose_mount(s, i);
}

static void part_menu(struct state *s, int i)
{
	for (;;) {
		struct part *p = &s->lay.p[i];
		const char *items[] = { "Mount point", "Format", "Filesystem", "Delete" };
		const char *vals[] = { *p->mount ? p->mount : "not used",
		                       p->isnew ? "yes (new partition)" : p->format ? "yes" : "no (keep data)",
		                       eff_fs(p)[0] ? eff_fs(p) : "-", "" };
		int sel = 0, c = ui_menu("Partition", NULL, items, vals, 4, &sel);
		if (c < 0)
			return;
		if (c == 0) {
			choose_mount(s, i);
		} else if (c == 1) {
			if (p->isnew)
				ui_msg("Format", "New partitions are always formatted.");
			else if (!*p->mount)
				ui_msg("Format", "Give it a mount point first. Unused partitions are never touched.");
			else if (!strcmp(p->mount, "/"))
				ui_msg("Format", "The system partition is always formatted.");
			else
				p->format = !p->format;
		} else if (c == 2) {
			int nfs = 0;
			while (FS_LINUX[nfs])
				nfs++;
			if (p->kind != K_LINUX || !p->format)
				ui_msg("Filesystem", "Only for linux partitions that are formatted.");
			else if (nfs == 1)
				ui_msg("Filesystem", "Only ext4 is available for now.");
			else {
				int fsel = 0, f = ui_menu("Filesystem", NULL, (const char *const *)FS_LINUX, NULL, nfs, &fsel);
				if (f >= 0)
					snprintf(p->mkfs, sizeof(p->mkfs), "%s", FS_LINUX[f]);
			}
		} else {
			layout_del(&s->lay, i);
			return;
		}
	}
}

static bool editor(struct state *s)
{
	int sel = 0;
	for (;;) {
		const char *perr = layout_place(&s->lay);
		int n = s->lay.n, total = n + 4;
		char **items = xmalloc((size_t)total * sizeof(char *));
		/* problems first: the list of deleted partitions may be long */
		char *text = xasprintf("%s%s%s%s#   partition    size          type   fs     mount  action",
		                       s->lay.wipe ? "The whole disk will be erased (new partition table).\n\n" : "",
		                       perr ? "!! " : "", perr ? perr : "", perr ? "\n\n" : "");
		for (int i = 0; i < n; i++) {
			struct part *p = &s->lay.p[i];
			char dev[96], *sz = size_h((unsigned long long)(p->psize ? p->psize : p->size) * s->lay.sect);
			char sizecol[32];
			if (p->isnew)
				snprintf(dev, sizeof(dev), "new");
			else
				part_dev(s->disk, p->num, dev, sizeof(dev));
			if (p->isnew && !p->size)
				snprintf(sizecol, sizeof(sizecol), perr ? "rest" : "rest (%s)", sz);
			else
				snprintf(sizecol, sizeof(sizecol), "%s", sz);
			items[i] = xasprintf("%-2d %-12s %-13s %-6s %-6s %-6s %s%s%s%s", i + 1,
			                     p->isnew ? dev : dev + 5, sizecol, kind_name(p->kind),
			                     eff_fs(p)[0] ? eff_fs(p) : "-", *p->mount ? p->mount : "-",
			                     p->isnew ? "create" : p->format ? "FORMAT" : "keep",
			                     *p->name ? "  \"" : "", p->name, *p->name ? "\"" : "");
			free(sz);
		}
		items[n] = "Add a partition";
		items[n + 1] = "Erase all (start from an empty disk)";
		items[n + 2] = "Reload from disk";
		items[n + 3] = "Done";
		/* what disappears: partitions of the disk that are no longer in the layout */
		for (int o = 0; o < s->lay.norig; o++) {
			bool kept = false;
			for (int i = 0; i < n; i++)
				kept |= !s->lay.p[i].isnew && s->lay.p[i].num == s->lay.orig[o].num;
			if (!kept) {
				char dev[96];
				part_dev(s->disk, s->lay.orig[o].num, dev, sizeof(dev));
				text = xasprintf("%s\n-  %s %s \"%s\": DELETE", text, dev + 5,
				                 s->lay.orig[o].fs[0] ? s->lay.orig[o].fs : "unformatted", s->lay.orig[o].name);
			}
		}
		if (!perr) {
			char *fr = size_h((unsigned long long)s->lay.free * s->lay.sect);
			text = xasprintf("%s\n\nunused space: %s", text, fr);
			free(fr);
		}
		char *title = xasprintf("Disk /dev/%s: partitions", s->disk);
		int c = ui_menu(title, text, (const char *const *)items, NULL, total, &sel);
		free(title);
		for (int i = 0; i < n; i++)
			free(items[i]);
		free(items);
		free(text);
		if (c < 0)
			return false;
		if (c < n) {
			part_menu(s, c);
		} else if (c == n) {
			add_part(s);
		} else if (c == n + 1) {
			if (ui_yesno("Erase all", "Start from an empty disk? Nothing is written before the summary.", false))
				layout_clear(&s->lay, s->disk, s->lay.sect, sectors_of(s->disk));
		} else if (c == n + 2) {
			load(s);
		} else {
			char *err = problems(s);
			if (!err)
				return true;
			ui_msg("Problems", err);
			free(err);
		}
	}
}

/* the system partition's size to suggest: root_g, or half the disk (at least 20G) when root_g
 * leaves too little for /home (the default 40G on a 40G disk) */
static unsigned root_fit(unsigned root_g, uint64_t mib)
{
	unsigned half = (unsigned)(mib / 2048);
	return root_g >= 20 && root_g <= auto_max_root(mib) ? root_g : half > 20 ? half : 20;
}

static uint64_t mib_of(const char *disk)
{
	return sectors_of(disk) * sect_of(disk) >> 20;
}

/* the smallest disk cig fits on, as text; NULL when this one is large enough */
static char *too_small(const char *disk, unsigned esp_mib)
{
	if (mib_of(disk) >= ROOT_MIB + esp_mib)
		return NULL;
	char *sz = size_h((unsigned long long)mib_of(disk) << 20);
	char *t = xasprintf("/dev/%s is too small: it has %s, and cig needs 20G for the system and 512M for the ESP "
	                    "(the partition the firmware boots from).", disk, sz);
	free(sz);
	return t;
}

/* a number of G from min to max; false on Esc. Anything else is explained and asked again */
static bool ask_g(const char *title, const char *what, unsigned min, unsigned max, unsigned *g)
{
	char buf[32], *q = xasprintf("%s, in G, %u to %u:", what, min, max);
	bool ok;
	snprintf(buf, sizeof(buf), "%u", *g);
	while ((ok = ui_input(title, q, buf, sizeof(buf), false))) {
		unsigned v;
		if (parse_g(buf, &v) && v >= min && v <= max) {
			*g = v;
			break;
		}
		char *m = xasprintf("\"%s\" is not possible here: a whole number of G (GiB) from %u to %u.", buf, min, max);
		ui_msg(title, m);
		free(m);
	}
	free(q);
	return ok;
}

/* false: left with Esc */
static bool auto_layout(struct state *s)
{
	uint64_t mib = mib_of(s->disk);
	unsigned max = auto_max_root(mib);
	if (max < 20) {
		ui_msg("Auto layout", "This disk has no room for a separate /home (the system needs 20G, /home 1G): "
		                      "everything goes on one partition.");
		s->sep_home = false;
	} else {
		s->sep_home = ui_yesno("Auto layout", "Separate /home partition?", s->sep_home);
		if (ui_escaped())
			return false;
	}
	if (s->sep_home) {
		s->root_g = root_fit(s->root_g, mib);
		if (!ask_g("Auto layout", "Size of the system partition (the rest goes to /home)", 20, max, &s->root_g))
			return false;
	}
	max = auto_max_swap(mib, s->sep_home, s->root_g);
	if (s->swap_g > max)
		s->swap_g = max;
	if (max && !ask_g("Auto layout", "Swap partition (0 = none; swap is not encrypted)", 0, max, &s->swap_g))
		return false;
	layout_clear(&s->lay, s->disk, sect_of(s->disk), sectors_of(s->disk));
	layout_auto(&s->lay, s->sep_home, s->root_g, s->swap_g);
	return true;
}

/* not a disk to install on: RAM disks, optical drives, device-mapper; eMMC hardware partitions
 * (mmcblk0boot0, mmcblk0rpmb) are firmware areas */
static bool no_disk(const char *nm)
{
	static const char *const skip[] = { ".", "loop", "ram", "zram", "sr", "fd", "dm-", "md" };
	for (size_t i = 0; i < sizeof(skip) / sizeof(*skip); i++)
		if (!strncmp(nm, skip[i], strlen(skip[i])))
			return true;
	return !strncmp(nm, "mmcblk", 6) && (strstr(nm, "boot") || strstr(nm, "rpmb"));
}

/* the auto layout without questions (cig-install --answers): s->disk, sep_home, root_g,
 * swap_g as given; NULL or why not (caller frees) */
char *disk_auto(struct state *s)
{
	char *sys = system_disk(), *small;
	bool own = sys && !strcmp(sys, s->disk);
	free(sys);
	if (own)
		return xasprintf("/dev/%s runs this system", s->disk);
	if (no_disk(s->disk))
		return xasprintf("/dev/%s is not a disk to install on", s->disk);
	uint64_t mib = mib_of(s->disk);
	if (!mib)
		return xasprintf("there is no disk /dev/%s", s->disk);
	if ((small = too_small(s->disk, AUTO_MIB)))
		return small;
	unsigned max = auto_max_root(mib);
	if (s->sep_home && max < 20)
		return xasprintf("/dev/%s has no room for a separate /home (the system needs 20G, /home 1G): home = no", s->disk);
	if (s->sep_home && !s->root_given)
		s->root_g = root_fit(s->root_g, mib);
	if (s->sep_home && (s->root_g < 20 || s->root_g > max))
		return xasprintf("root_size = %u is not possible on /dev/%s: 20 to %u", s->root_g, s->disk, max);
	max = auto_max_swap(mib, s->sep_home, s->root_g);
	if (s->swap_g > max)
		return xasprintf("swap = %u is not possible on /dev/%s next to the other partitions: 0 to %u", s->swap_g, s->disk, max);
	layout_clear(&s->lay, s->disk, sect_of(s->disk), sectors_of(s->disk));
	layout_auto(&s->lay, s->sep_home, s->root_g, s->swap_g);
	return problems(s);
}

/* what was chosen before a visit of the disk screen: Esc brings it back */
struct before {
	char disk[64];
	struct layout lay;
	bool ok, sep_home;
	unsigned root_g, swap_g;
};

static void restore(struct state *s, struct before *b)
{
	snprintf(s->disk, sizeof(s->disk), "%s", b->disk);
	s->layout_ok = b->ok;
	s->sep_home = b->sep_home;
	s->root_g = b->root_g;
	s->swap_g = b->swap_g;
	layout_clear(&s->lay, "", 512, 1 << 20);
	s->lay = b->lay;
	memset(&b->lay, 0, sizeof(b->lay));
}

/* one of the disks into s->disk; false on Esc or when there is none */
static bool choose_disk(struct state *s)
{
	char *sys = system_disk(), *text = xstrdup("Choose the disk to install on.");
	char **items = NULL, **names = NULL;
	int n = 0, sel = 0, c;
	DIR *d = opendir("/sys/block");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		const char *nm = e->d_name;
		unsigned long long bytes = sectors_of(nm) * sect_of(nm);
		if (no_disk(nm) || !bytes)
			continue;
		char *mp = xasprintf("/sys/block/%s/device/model", nm), *model = read_text(mp), *sz = size_h(bytes);
		if (!model) {   /* eMMC and SD cards name themselves in device/name */
			free(mp);
			mp = xasprintf("/sys/block/%s/device/name", nm);
			model = read_text(mp);
		}
		char *rp = xasprintf("/sys/block/%s/removable", nm);
		bool removable = sysnum(rp) == 1;
		if (model)
			model[strcspn(model, "\n")] = '\0';
		if (sys && !strcmp(sys, nm)) {
			text = xasprintf("%s\n%s (%s %s) runs this system and is not offered.", text, nm, sz,
			                 model ? model : "");
		} else {
			items = realloc(items, (size_t)(n + 1) * sizeof(char *));
			names = realloc(names, (size_t)(n + 1) * sizeof(char *));
			if (!items || !names)
				exit(1);
			items[n] = xasprintf("%-10s %-7s %s%s%s", nm, sz, model ? model : "", removable ? " (removable)" : "",
			                     disk_busy(nm) ? " (in use)" : "");
			names[n] = xstrdup(nm);
			if (!strcmp(nm, s->disk))
				sel = n;
			n++;
		}
		free(mp); free(model); free(sz); free(rp);
	}
	if (d)
		closedir(d);
	free(sys);
	for (;;) {
		if (!n) {
			ui_msg("Disk", "No usable disk found.");
			c = -1;
			break;
		}
		c = ui_menu("Disk", text, (const char *const *)items, NULL, n, &sel);
		if (c < 0)
			break;
		const char *busy = disk_busy(names[c]);
		char *why = busy ? xasprintf("/dev/%s can't be used now: %s.", names[c], busy) : too_small(names[c], ESP_MIB);
		if (!why)
			break;
		ui_msg("Disk", why);
		free(why);
	}
	if (c >= 0) {
		if (strcmp(s->disk, names[c]))
			s->layout_ok = false;
		snprintf(s->disk, sizeof(s->disk), "%s", names[c]);
	}
	for (int i = 0; i < n; i++) {
		free(items[i]);
		free(names[i]);
	}
	free(items);
	free(names);
	free(text);
	return c >= 0;
}

/* left with Esc at any question: the layout that was finished before stays */
void disk_screen(struct state *s)
{
	static const char *const modes[] = { "Auto: erase the whole disk, default layout",
	                                     "Custom: edit the partition table (keep, delete, add)" };
	static struct before was;
	static bool custom;   /* the finished layout came from the editor */
	int msel = s->layout_ok && custom;
	snprintf(was.disk, sizeof(was.disk), "%s", s->disk);
	was.ok = s->layout_ok;
	was.sep_home = s->sep_home;
	was.root_g = s->root_g;
	was.swap_g = s->swap_g;
	if (s->layout_ok)
		layout_copy(&was.lay, &s->lay);
	bool done = false;
	if (choose_disk(s)) {
		int m = ui_menu("Partitioning", "ESP, system, optional swap and /home - or your own layout.",
		                modes, NULL, 2, &msel);
		char *small = m == 0 ? too_small(s->disk, AUTO_MIB) : NULL;
		if (small) {
			ui_msg("Auto layout", small);
			free(small);
		} else if (m == 0) {
			done = auto_layout(s);
			char *err = done ? problems(s) : NULL;
			if (err) {   /* sfdisk's word: nothing the questions could have ruled out */
				ui_msg("Problems", err);
				free(err);
				done = false;
			}
		} else if (m == 1) {
			if (!s->layout_ok || !custom)   /* else the layout made here before, to change it */
				load(s);
			done = editor(s);
		}
		custom = done ? m == 1 : custom;
	}
	if (!done) {
		restore(s, &was);
		ui_unfinished();   /* also after a message: the next section must not open */
		return;
	}
	s->layout_ok = true;
	if (was.ok)
		layout_clear(&was.lay, "", 512, 1 << 20);
}
