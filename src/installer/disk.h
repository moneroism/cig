/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * disk.h - the partition layout: what the installer will keep, create and format.
 *
 * Existing partitions keep their place (and IDs); new ones go into free space
 * (first fit, "rest" takes the largest gap). Nothing is written while the layout
 * is edited: the whole table becomes one sfdisk script at the end.
 * Pure logic, no UI and no device access, so it can be tested on any machine.
 */
#ifndef DISK_H
#define DISK_H

#include <stdbool.h>
#include <stdint.h>

#define MAX_PARTS 128

/* what the installed system needs, in MiB: / (20 GiB), /home and the ESP; with the auto layout's
 * ESP the partition tables and the alignment take the rest of AUTO_MIB */
#define ROOT_MIB (20 * 1024)
#define HOME_MIB 1024
#define ESP_MIB  100
#define ESP_MIB_4K 260   /* 4096-byte sectors: FAT32 has at least 65525 clusters of one sector */
#define AUTO_MIB (512 + 2)

enum kind { K_ESP, K_LINUX, K_SWAP, K_OTHER };

struct part {
	bool isnew;
	int num;               /* existing: its number; after layout_place: for all */
	uint64_t start, size;  /* sectors; new: size 0 = rest; start set by layout_place */
	enum kind kind;
	char fs[16];           /* existing filesystem ("" = none) */
	char mkfs[16];         /* filesystem when formatted */
	char mount[32];        /* "/", "/home", "/boot", "swap", a data folder (mount_ok) or "" */
	bool format;
	char name[80];         /* existing GPT name */
	char type[40];         /* existing: its type (a GUID, or MBR's number) */
	char os[64];           /* existing: what was found on it, for people (osprobe.c) */
	char zone[48];         /* existing: the time zone set in the system on it, "" = none found */
	bool lone_loader;      /* existing ESP: another system's only boot loader is EFI/BOOT/BOOTX64.EFI */
	bool other_loader;     /* existing ESP: another system's boot loader is on it */
	char *line;            /* existing: the partition's line of `sfdisk -d` */
	uint64_t pstart, psize;   /* placed position (layout_place) */
};

struct layout {
	char disk[64];         /* e.g. "sda", "nvme0n1" */
	bool wipe;             /* new partition table (the whole disk is erased) */
	bool mbr;              /* the disk has an old MBR table: its partitions are only in orig */
	uint64_t total;        /* the disk's size in sectors */
	uint64_t sect, align, first, last;   /* sector size, 1 MiB in sectors, usable range */
	char *header;          /* kept table: label/label-id/unit/first-lba/last-lba/sector-size */
	struct part p[MAX_PARTS];
	int n;
	struct part orig[MAX_PARTS];   /* the disk before editing (for "deleted") */
	int norig;
	uint64_t free;         /* unused space after placing (sectors) */
	bool nofit;            /* no entries left in the table for all of cig's partitions */
	char *dump;            /* the table it was made for, `sfdisk -d` (NULL: none) */
	bool toomany;          /* the disk has more partitions than MAX_PARTS: never rewritten */
};

extern const char *const FS_LINUX[];   /* filesystems offered for / and /home */

void layout_clear(struct layout *l, const char *disk, uint64_t sect, uint64_t total_sectors);
/* parse `sfdisk -d` output; fs_of(dev) returns the filesystem type of a partition or "" */
void layout_load(struct layout *l, const char *disk, uint64_t sect, uint64_t total_sectors,
                 const char *dump, const char *(*fs_of)(const char *dev));
/* a deep copy into an empty (all zero) or used dst */
void layout_copy(struct layout *dst, const struct layout *src);
void layout_auto(struct layout *l, bool sep_home, unsigned root_g, unsigned swap_g);
/* every existing partition stays; the same new ones as layout_auto's, with an ESP of their own, go
 * into the free space */
void layout_alongside(struct layout *l, bool sep_home, unsigned root_g, unsigned swap_g);
/* the largest free space between the existing partitions of the layout, in sectors */
uint64_t layout_gap(const struct layout *l);
int layout_new(struct layout *l, enum kind k, uint64_t sectors, const char *mount);
void layout_del(struct layout *l, int i);
/* false if this kind of partition can't have that mount point (nothing changes) */
bool layout_set_mount(struct layout *l, int i, const char *mount);

/* place new partitions; returns NULL or a message */
const char *layout_place(struct layout *l);
/* problems that stop an install, one per line; "" if none (caller frees) */
char *layout_check(struct layout *l);
/* the complete new table as sfdisk input (after a successful layout_place; caller frees) */
char *table_script(const struct layout *l);
/* the disk as a bar of so many characters, now or as it will be ("[ESP|Windows 40G|free 20G]") */
char *layout_bar(const struct layout *l, bool after, int width);
/* every partition and what happens to it, one per line (after layout_place; caller frees) */
char *layout_plan(const struct layout *l);
/* a folder a partition with data may be mounted at, besides / and /home */
bool mount_ok(const char *path);
const char *kind_name(enum kind k);   /* esp, linux, swap or other */
/* what a partition's type says ("Windows data", "Microsoft reserved"), "" for the common ones */
const char *type_name(const char *type);
/* GPT name for partition i ("" = leave unchanged) */
const char *part_name(const struct layout *l, int i);
const char *eff_fs(const struct part *p);
void part_dev(const char *disk, int num, char *out, size_t n);
/* "512M", "40G", "1T" or "rest" (0); NULL or what is wrong with it */
const char *parse_size(const char *s, uint64_t sect, uint64_t *sectors);
/* a whole number of G ("40", "40G"); false for anything else (signs, fractions, words) */
bool parse_g(const char *s, unsigned *g);
/* the auto layout on a disk of so many MiB: the largest system partition with a separate /home
 * and the largest swap, in G (below 20 and 0: there is no room) */
unsigned auto_max_root(uint64_t mib);
unsigned auto_max_swap(uint64_t mib, bool sep_home, unsigned root_g);

#endif
