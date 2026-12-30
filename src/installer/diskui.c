/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* diskui.c - the disk screen: choose a disk, auto layout or the partition editor */
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include "osprobe.h"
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

/* the disk's partitions and what is on them, into a layout that keeps all of them */
static void read_disk(struct layout *l, const char *disk)
{
	char *d = xasprintf("/dev/%s", disk), *argv[] = { "sfdisk", "-d", d, NULL }, *dump = capture(argv);
	layout_load(l, disk, sect_of(disk), sectors_of(disk), dump, fs_of);
	free(dump);
	free(d);
	if (l->norig && !getenv("CIG_INSTALL_DEMO") && !disk_busy(disk))
		probe_layout(l, WORKDIR "/probe");
}

/* no table was read, but there is something: a disk that does not answer is not an empty one */
static bool unreadable(const struct layout *l)
{
	char *d = xasprintf("/dev/%s", l->disk), *sys = xasprintf("/sys/block/%s", l->disk), b[4096];
	int fd = l->dump || getenv("CIG_INSTALL_DEMO") ? -2 : open(d, O_RDONLY | O_CLOEXEC);
	bool bad = fd == -1 || (fd >= 0 && pread(fd, b, sizeof(b), 0) != (ssize_t)sizeof(b));
	DIR *p = fd >= 0 && !bad ? opendir(sys) : NULL;
	struct dirent *e;
	while (p && !bad && (e = readdir(p)))
		bad = !strncmp(e->d_name, l->disk, strlen(l->disk));   /* the kernel sees partitions */
	if (p)
		closedir(p);
	if (fd >= 0)
		close(fd);
	free(d);
	free(sys);
	return bad;
}

static void load(struct state *s)
{
	ui_wait("Disk", "Looking at what is on the disk (nothing is changed)...");
	read_disk(&s->lay, s->disk);
}

/* problems of the layout, or NULL; includes asking sfdisk without writing anything */
static char *problems(struct state *s)
{
	char *err = layout_check(&s->lay);
	for (int i = 0; i < s->lay.n && !*err && s->swap_file; i++) {
		const struct part *p = &s->lay.p[i];
		uint64_t mib = p->psize * s->lay.sect >> 20, need = ROOT_MIB + (uint64_t)s->swap_g * 1024;
		if (!strcmp(p->mount, "/") && mib < need) {
			free(err);
			err = xasprintf("the system partition (/) needs %uG: 20G, and %uG for the swap file", (unsigned)(need / 1024), s->swap_g);
		} else if (!strcmp(p->mount, "swap")) {
			free(err);
			err = xstrdup("a swap partition and a swap file: choose one");
		}
	}
	if (*err)
		return err;
	free(err);
	ui_wait("Disk", "Checking the layout (nothing is changed)...");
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
	const char *opts[5];
	int n = 0, sel = 0, folder = -1;
	switch (p->kind) {
	case K_ESP: opts[n++] = "/boot"; break;
	case K_SWAP: opts[n++] = "swap"; break;
	case K_LINUX: opts[n++] = "/"; opts[n++] = "/home"; folder = n; opts[n++] = "a folder for data..."; break;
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
			taken |= o == folder || (j != i && !strcmp(s->lay.p[j].mount, opts[o]));
		if (!taken)
			sel = o, found = true;
	}
	int c = ui_menu("Mount point", "Where the new system uses this partition:", opts, NULL, n, &sel);
	if (c < 0)
		return;
	if (c == folder) {
		char at[sizeof(p->mount)] = "/mnt/data";
		if (mount_ok(p->mount))
			snprintf(at, sizeof(at), "%s", p->mount);
		while (ui_input("Mount point", "Folder (/data, /srv, or one below /mnt, /media, /srv or /home):", at, sizeof(at), false)) {
			bool taken = false;
			for (int j = 0; j < s->lay.n; j++)
				taken |= j != i && !strcmp(s->lay.p[j].mount, at);
			if (!taken && mount_ok(at)) {
				layout_set_mount(&s->lay, i, at);
				return;
			}
			ui_msg("Mount point", taken ? "Another partition is mounted there already."
			                            : "Not possible: /data, /srv, or a folder below /mnt, /media, /srv or /home; letters, digits, . _ and -.");
		}
		return;
	}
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

static bool editor(struct state *s)
{
	int sel = 0;
	for (;;) {
		const char *perr = layout_place(&s->lay);
		int n = s->lay.n, total = n + 5;
		char **items = xmalloc((size_t)total * sizeof(char *));
		/* problems first: the list of deleted partitions may be long */
		char *text = xasprintf("%s%s%s%s#   partition    size          type   fs     mount  action",
		                       s->lay.wipe ? s->lay.mbr && s->lay.norig ? "Its old MBR table can't be kept (cig starts through UEFI and GPT):\nthe whole disk will be erased.\n\n"
		                                     : "The whole disk will be erased (new partition table).\n\n" : "",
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
			                     *p->os ? "  " : *p->name ? "  \"" : "", *p->os ? p->os : p->name, *p->os || !*p->name ? "" : "\"");
			free(sz);
		}
		items[n] = "Add a partition";
		items[n + 1] = "Erase all (start from an empty disk)";
		items[n + 2] = "Reload from disk";
		char *swapf = s->swap_file ? xasprintf("Swap file on /: %uG", s->swap_g) : xstrdup("Swap file on /: none");
		items[n + 3] = swapf;
		items[n + 4] = "Done";
		/* what disappears: partitions of the disk that are no longer in the layout */
		for (int o = 0; o < s->lay.norig; o++) {
			bool kept = false;
			for (int i = 0; i < n; i++)
				kept |= !s->lay.p[i].isnew && s->lay.p[i].num == s->lay.orig[o].num;
			if (!kept) {
				char dev[96];
				part_dev(s->disk, s->lay.orig[o].num, dev, sizeof(dev));
				const struct part *g = &s->lay.orig[o];
				text = xasprintf("%s\n-  %s %s %s%s%s: DELETE", text, dev + 5, *g->fs ? g->fs : "unformatted",
				                 *g->os ? "" : "\"", *g->os ? g->os : g->name, *g->os ? "" : "\"");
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
		free(swapf);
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
		} else if (c == n + 3) {
			unsigned g = s->swap_file ? s->swap_g : 0;
			if (ask_g("Swap file", "Size of the swap file (0 = none; not encrypted)", 0, 1024, &g)) {
				s->swap_file = g > 0;
				s->swap_g = g;
			}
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

/* false: left with Esc. A file can be made larger or deleted later, a partition is for those who
 * want it apart from the system */
static bool ask_swap(struct state *s, unsigned max, unsigned max_file)
{
	static const char *const kinds[] = { "None", "A file on the system partition", "A partition" };
	int sel = !s->swap_g ? 0 : s->swap_file ? 1 : 2;
	if (!max && !max_file) {
		s->swap_g = 0;
		s->swap_file = false;
		return true;
	}
	int k;
	for (;;) {
		k = ui_menu("Swap", "Room on the disk for what does not fit into RAM (it is not encrypted):", kinds, NULL, 3, &sel);
		if (k < 0)
			return false;
		if (!k || (k == 1 ? max_file : max))
			break;
		if (k == 2)
			ui_msg("Swap", "The disk has no room for a swap partition. Go back (Esc) and make the system partition smaller, "
			               "or choose a swap file.");
		else
			ui_msg("Swap", "The system partition has no room for a swap file besides the 20G the system needs. Go back (Esc) and "
		               "make it larger, or choose a swap partition.");
	}
	if (k == 1)
		max = max_file;
	unsigned g = s->swap_g && s->swap_g <= max ? s->swap_g : max < 4 ? max : 4;
	if (k && !ask_g("Swap", k == 1 ? "Size of the swap file" : "Size of the swap partition", 1, max, &g))
		return false;
	s->swap_g = k ? g : 0;
	s->swap_file = k == 1;
	return true;
}

/* cig's own partitions on the whole disk, or in the free space next to the others. false: left
 * with Esc */
static bool auto_layout(struct state *s, bool alongside)
{
	const char *title = alongside ? "Install alongside" : "Erase the disk";
	uint64_t mib = alongside ? layout_gap(&s->lay) * s->lay.sect >> 20 : mib_of(s->disk);
	unsigned max = auto_max_root(mib);
	if (max < 20) {
		ui_msg(title, "There is no room for a separate /home (the system needs 20G, /home 1G): "
		              "everything goes on one partition.");
		s->sep_home = false;
	} else {
		s->sep_home = ui_yesno(title, "Separate /home partition?", s->sep_home);
		if (ui_escaped())
			return false;
	}
	if (s->sep_home) {
		s->root_g = root_fit(s->root_g, mib);
		if (!ask_g(title, "Size of the system partition (the rest goes to /home)", 20, max, &s->root_g))
			return false;
	}
	max = auto_max_swap(mib, s->sep_home, s->root_g);
	if (!ask_swap(s, max, s->sep_home ? s->root_g - 20 : max))
		return false;
	if (alongside)
		layout_alongside(&s->lay, s->sep_home, s->root_g, s->swap_file ? 0 : s->swap_g);
	else
		layout_auto(&s->lay, s->sep_home, s->root_g, s->swap_file ? 0 : s->swap_g);
	return true;
}

/* why cig can't go next to what is on the disk, or NULL */
static char *no_alongside(const struct layout *l)
{
	if (l->mbr)
		return xasprintf("This disk has an old MBR partition table. cig starts through UEFI and needs GPT.\n\n"
		                 "Windows can change the table without losing data: mbr2gpt /convert /allowFullOS, in an "
		                 "administrator's console (then switch the firmware to UEFI). A backup first is wise.");
	if (!l->norig)
		return xstrdup("There is nothing on this disk to install next to: erase it, or lay it out by hand.");
	uint64_t mib = layout_gap(l) * l->sect >> 20;
	if (mib >= ROOT_MIB + AUTO_MIB)
		return NULL;
	char *have = size_h((unsigned long long)mib << 20);
	char *t = xasprintf("cig needs 20.5G of free space in one piece, not a partition with free space in it. The "
	                    "largest here is %s.\n\nMake a partition smaller with the system it belongs to, then start "
	                    "this medium again:\n"
	                    "- Windows: Disk Management (diskmgmt.msc), right click on C:, Shrink Volume, and leave the "
	                    "space unallocated. An encrypted drive (BitLocker) can be shrunk there too.\n"
	                    "- Linux: its partition tool, from its own live medium.\n\n"
	                    "Or use a partition you do not need any more (Use existing partitions, By hand).", have);
	free(have);
	return t;
}

/* one of the partitions of a kind as text; extra: a last choice that is no partition. Returns the
 * partition's index, -1 on Esc, -2 for the extra */
static int pick_part(struct state *s, const char *title, const char *text, enum kind k, uint64_t min_mib,
                     int not_this, const char *extra, int best)
{
	char *items[MAX_PARTS + 1];
	int at[MAX_PARTS + 1], n = 0, sel = 0;
	for (int i = 0; i < s->lay.n; i++) {
		const struct part *p = &s->lay.p[i];
		if (p->kind != k || i == not_this || p->psize * s->lay.sect >> 20 < min_mib)
			continue;
		char dev[96], *sz = size_h((unsigned long long)p->psize * s->lay.sect);
		part_dev(s->disk, p->num, dev, sizeof(dev));
		if (i == best)
			sel = n;
		at[n] = i;
		items[n++] = xasprintf("%-10s %6s  %-5s  %s", dev + 5, sz, *p->fs ? p->fs : "-", *p->os ? p->os : p->name);
		free(sz);
	}
	if (extra) {
		if (best < 0)
			sel = n;
		at[n] = -2;
		items[n++] = xstrdup(extra);
	}
	int c = n ? ui_menu(title, text, (const char *const *)items, NULL, n, &sel) : -3;
	for (int i = 0; i < n; i++)
		free(items[i]);
	return c < 0 ? c : at[c];
}

/* the partition with this GPT name, -1: none */
static int named(const struct state *s, const char *name)
{
	for (int i = 0; i < s->lay.n; i++)
		if (!strcmp(s->lay.p[i].name, name))
			return i;
	return -1;
}

/* partitions that are there get a job each; none is created or deleted. A cig that was here
 * before is suggested: this is how it is installed again with /home kept */
static bool existing(struct state *s)
{
	static const char *const title = "Use existing partitions";
	if (s->lay.wipe) {
		ui_msg(title, s->lay.mbr ? "This disk has an old MBR partition table: cig starts through UEFI and needs GPT."
		                         : "There are no partitions on this disk.");
		return false;
	}
	for (int i = 0; i < s->lay.n; i++)
		layout_set_mount(&s->lay, i, "");
	layout_place(&s->lay);
	int was = named(s, "cig-root"), root = pick_part(s, title, "The system partition (/), at least 20G. ALL DATA ON IT WILL BE LOST:",
	                                                 K_LINUX, ROOT_MIB, -1, NULL, was);
	if (root == -3)
		ui_msg(title, "There is no Linux partition of at least 20G here. By hand, a partition of another type can be "
		              "deleted and a new one made in its place.");
	if (root < 0)
		return false;
	layout_set_mount(&s->lay, root, "/");
	int best = -1;   /* cig's own ESP, else one with nothing on it, else the first */
	for (int pass = 0; pass < 3 && best < 0; pass++)
		for (int i = 0; i < s->lay.n && best < 0; i++) {
			const struct part *p = &s->lay.p[i];
			if (p->kind == K_ESP && (pass == 2 || (pass == 0 ? strstr(p->os, "cig") != NULL && !p->other_loader : !*p->os)))
				best = i;
		}
	int esp = pick_part(s, title, "The ESP (EFI system partition), where cig's kernel goes. Other systems on it keep their files:",
	                    K_ESP, ESP_MIB, -1, NULL, best);
	if (esp == -3)
		ui_msg(title, "There is no ESP of at least 100M here: make one by hand, or install alongside.");
	if (esp < 0)
		return false;
	layout_set_mount(&s->lay, esp, "/boot");
	if (strcmp(s->lay.p[esp].fs, "vfat"))
		s->lay.p[esp].format = true;
	int home = pick_part(s, title, "/home, the users' files:", K_LINUX, HOME_MIB, root, "On the system partition", named(s, "cig-home"));
	if (home == -1)
		return false;
	if (home >= 0) {
		struct part *p = &s->lay.p[home];
		layout_set_mount(&s->lay, home, "/home");
		if (strcmp(p->fs, "ext4")) {
			p->format = ui_yesno(title, "There is no ext4 filesystem on it, the only kind cig uses. Format it? ALL DATA ON IT WILL BE LOST.", false);
			if (ui_escaped() || !p->format)
				return false;
		} else {
			p->format = !ui_yesno(title, "Keep the files on it? (No: it is formatted, ALL DATA ON IT WILL BE LOST.)", true);
			if (ui_escaped())
				return false;
		}
	}
	int swap = pick_part(s, title, "Swap:", K_SWAP, 1, -1, "No swap partition", named(s, "cig-swap"));
	if (swap == -1)
		return false;
	s->swap_file = false;
	s->swap_g = 0;
	if (swap >= 0) {
		layout_set_mount(&s->lay, swap, "swap");
		s->lay.p[swap].format = true;   /* another system finds it by its name or UUID: see the review */
		if (!strcmp(s->lay.p[swap].fs, "swap") && swap != named(s, "cig-swap"))
			s->lay.p[swap].format = false;
	} else {
		uint64_t gib = s->lay.p[root].psize * s->lay.sect >> 30;
		return ask_g(title, "Swap file on the system partition (0 = none)", 0, gib > 20 ? (unsigned)gib - 20 : 0, &s->swap_g) &&
		       ((s->swap_file = s->swap_g > 0), true);
	}
	return true;
}

/* the disk now and afterwards, and what happens to every partition; caller frees */
char *disk_review(const struct state *s)
{
	char *now = layout_bar(&s->lay, false, 74), *then = layout_bar(&s->lay, true, 74), *plan = layout_plan(&s->lay);
	char *t = xasprintf("Now:\n%s\nAfterwards (+ new, ! formatted):\n%s\n\n%s%s", now, then, plan,
	                    s->swap_file ? xasprintf("%-10s %6uG  swap    created: a file on /\n", "swapfile", s->swap_g) : "");
	free(now);
	free(then);
	free(plan);
	t[strlen(t) - 1] = '\0';
	return t;
}

/* true: use it; false: Esc, or by hand (*edit) */
static bool review(struct state *s, bool *edit)
{
	static const char *const items[] = { "Use this layout", "Change it by hand" };
	char *t = disk_review(s), *title = xasprintf("Disk /dev/%s: what will change", s->disk);
	int sel = 0, c;
	if (!ui_fits(t)) {
		ui_text(title, t);
		c = ui_escaped() ? -1 : ui_menu(title, "The partitions are created, formatted, deleted or kept as shown before.\nNothing is written before you confirm the installation.", items, NULL, 2, &sel);
	} else {
		c = ui_menu(title, t, items, NULL, 2, &sel);
	}
	free(title);
	free(t);
	*edit = c == 1;
	return c == 0;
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
	read_disk(&s->lay, s->disk);
	if (s->alongside) {
		if ((small = no_alongside(&s->lay)))
			return small;
		mib = layout_gap(&s->lay) * s->lay.sect >> 20;
	}
	s->others = s->alongside && probe_others(&s->lay);
	unsigned max = auto_max_root(mib);
	if (s->sep_home && max < 20)
		return xasprintf("%s/dev/%s has no room for a separate /home (the system needs 20G, /home 1G): home = no",
		                 s->alongside ? "the free space of " : "", s->disk);
	if (s->sep_home && !s->root_given)
		s->root_g = root_fit(s->root_g, mib);
	if (s->sep_home && (s->root_g < 20 || s->root_g > max))
		return xasprintf("root_size = %u is not possible on /dev/%s: 20 to %u", s->root_g, s->disk, max);
	if (s->swap_file && s->sep_home && s->swap_g + 20 > s->root_g)
		return xasprintf("swap = %u: the file lies on the system partition, which then needs %uG: root_size", s->swap_g, s->swap_g + 20);
	max = auto_max_swap(mib, s->sep_home, s->root_g);
	if (s->swap_g > max)
		return xasprintf("swap = %u is not possible on /dev/%s next to the other partitions: 0 to %u", s->swap_g, s->disk, max);
	if (s->alongside)
		layout_alongside(&s->lay, s->sep_home, s->root_g, s->swap_file ? 0 : s->swap_g);
	else
		layout_auto(&s->lay, s->sep_home, s->root_g, s->swap_file ? 0 : s->swap_g);
	return problems(s);
}

/* what was chosen before a visit of the disk screen: Esc brings it back */
struct before {
	char disk[64];
	struct layout lay;
	bool ok, sep_home, swap_file, alongside, others, boot_last;
	unsigned root_g, swap_g;
};

static void remember(struct before *b, const struct state *s)
{
	snprintf(b->disk, sizeof(b->disk), "%s", s->disk);
	b->ok = s->layout_ok;
	b->sep_home = s->sep_home;
	b->swap_file = s->swap_file;
	b->alongside = s->alongside;
	b->others = s->others;
	b->boot_last = s->boot_last;
	b->root_g = s->root_g;
	b->swap_g = s->swap_g;
	if (s->layout_ok)
		layout_copy(&b->lay, &s->lay);
}

static void restore(struct state *s, struct before *b)
{
	snprintf(s->disk, sizeof(s->disk), "%s", b->disk);
	s->layout_ok = b->ok;
	s->sep_home = b->sep_home;
	s->swap_file = b->swap_file;
	s->alongside = b->alongside;
	s->others = b->others;
	s->boot_last = b->boot_last;
	s->root_g = b->root_g;
	s->swap_g = b->swap_g;
	layout_clear(&s->lay, "", 512, 1 << 20);
	s->lay = b->lay;
	memset(&b->lay, 0, sizeof(b->lay));
}

/* the systems on a disk, for the list ("" = none found; caller frees); others: one is not cig */
static char *systems_on(const char *disk, bool *others)
{
	static struct layout l;
	char *t;
	if (getenv("CIG_INSTALL_DEMO") || disk_busy(disk))
		return xstrdup("");
	read_disk(&l, disk);
	*others = probe_others(&l);
	t = probe_summary(&l);
	layout_clear(&l, "", 512, 1 << 20);
	return t;
}

/* one of the disks into s->disk; false on Esc or when there is none. elsewhere: another system is
 * on one of the disks that were not chosen */
static bool choose_disk(struct state *s, bool *elsewhere)
{
	char *sys = system_disk(), *text = xstrdup("Choose the disk to install on.");
	char **items = NULL, **names = NULL, **found = NULL;
	bool *others = NULL;
	int n = 0, sel = 0, c;
	DIR *d = opendir("/sys/block");
	ui_wait("Disk", "Looking for disks and the systems on them (nothing is changed)...");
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
			found = realloc(found, (size_t)(n + 1) * sizeof(char *));
			others = realloc(others, (size_t)(n + 1) * sizeof(bool));
			if (!items || !names || !found || !others)
				exit(1);
			others[n] = false;
			found[n] = systems_on(nm, &others[n]);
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
		c = ui_menu("Disk", text, (const char *const *)items, (const char *const *)found, n, &sel);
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
	*elsewhere = false;
	for (int i = 0; i < n; i++) {
		*elsewhere |= i != c && others[i];
		free(items[i]);
		free(names[i]);
		free(found[i]);
	}
	free(items);
	free(names);
	free(found);
	free(others);
	free(text);
	return c >= 0;
}

/* another system stays, on this disk or on another one: which one starts by itself, and is there a menu
 * (limine) to choose the other? Without it the firmware's own has both. false: Esc */
static bool ask_boot(struct state *s, bool elsewhere)
{
	static const char *const items[] = { "cig", "The system that starts now" };
	bool here = false;
	int sel = s->boot_last;
	bool had = s->others;
	for (int i = 0; i < s->lay.n && !s->lay.wipe; i++) {
		const struct part *p = &s->lay.p[i];
		here |= !p->isnew && !p->format && (p->other_loader || (*p->os && p->kind != K_ESP && strncmp(p->os, "cig", 3)));
	}
	s->others = here || elsewhere;
	if (!s->others) {
		if (had)   /* the menu was for a system that does not stay now */
			comp_set(s, "limine", false);
		s->boot_last = false;
		return true;
	}
	int c = ui_menu("Which system starts", "Another system stays on this computer. Started by itself when the computer "
	                "is switched on:", items, NULL, 2, &sel);
	if (c < 0)
		return false;
	bool menu = ui_yesno("Boot menu", "Show a menu with both systems for 5 seconds at every start (Limine)? Without it, the other "
	                     "system is chosen in the firmware's own menu: a key right after switching on, often F12, F11, F9, "
	                     "F8 or Esc.", !had || comp_on(s, "limine"));
	if (ui_escaped())
		return false;
	s->boot_last = c == 1;
	comp_set(s, "limine", menu);
	return true;
}

/* left with Esc at any question: the layout that was finished before stays */
void disk_screen(struct state *s)
{
	enum { ERASE, ALONGSIDE, EXISTING, BY_HAND };
	static const char *const modes[] = { "Erase the disk: cig gets all of it",
	                                     "Install alongside: into the free space, everything else stays",
	                                     "Use existing partitions: choose what each is for",
	                                     "By hand: create, delete, keep and format partitions" };
	static struct before was;
	static int mode = -1;   /* the way the finished layout was made */
	bool done = false, edit = false, elsewhere = false;
	remember(&was, s);
	if (choose_disk(s, &elsewhere)) {
		bool same = was.ok && !strcmp(was.disk, s->disk);
		load(s);
		char *not_beside = no_alongside(&s->lay), *sys = probe_summary(&s->lay), *bar = layout_bar(&s->lay, false, 74);
		char *text = xasprintf("%s%s%s", *sys ? "On it: " : "", sys, *sys ? "\n" : "");
		if (s->lay.norig)
			text = xasprintf("%s%s", text, bar);
		else
			text = xstrdup(unreadable(&s->lay) ? "What is on the disk could NOT be read (a damaged disk or table?): it may not be empty."
			               : "The disk is empty.");
		int m = same && mode >= 0 ? mode : not_beside || !probe_others(&s->lay) ? ERASE : ALONGSIDE;
		m = ui_menu("Partitioning", text, modes, NULL, 4, &m);
		free(text);
		free(bar);
		free(sys);
		s->alongside = m == ALONGSIDE;
		char *small = m == ERASE ? too_small(s->disk, AUTO_MIB) : m == ALONGSIDE ? not_beside : NULL;
		if (small) {
			ui_msg(m == ERASE ? "Erase the disk" : "Install alongside", small);
		} else if (m == ERASE || m == ALONGSIDE) {
			done = auto_layout(s, m == ALONGSIDE);
		} else if (m == EXISTING) {
			done = existing(s);
		} else if (m == BY_HAND) {
			if (same) {   /* the layout made before, to change it */
				layout_copy(&s->lay, &was.lay);
			} else {
				s->swap_file = false;
				s->swap_g = 0;
			}
			edit = true;
		}
		free(not_beside);
		char *err = done ? problems(s) : NULL;
		if (err) {   /* sfdisk's word: nothing the questions could have ruled out */
			ui_msg("Problems", err);
			free(err);
			done = false;
		}
		while ((done && !edit) || (edit && (done = editor(s)))) {   /* shown until it is taken or left */
			edit = false;
			if ((done = review(s, &edit)) || !edit)
				break;
		}
		done = done && ask_boot(s, elsewhere);
		mode = done ? m : mode;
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
