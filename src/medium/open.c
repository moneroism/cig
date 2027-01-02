/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* open.c - medium-open <device> <root hash> <blocks> <tree>: the install medium through the
 * kernel's dm-verity: every block read from it is compared with a hash tree, and the tree with
 * the root hash. Prints the new device (/dev/dm-0). Part of the medium's initramfs; libc only.
 *   <blocks>  how many blocks of 2048 bytes the ISO's filesystem has
 *   <tree>    where the hash tree begins on the device, in blocks of 4096 bytes
 * medium-seal wrote both, with the root hash, next to the medium's kernel.
 * medium-open -d: lets go of it (before another try). */
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/sysmacros.h>
#include <sys/types.h>   /* dev_t: musl has it nowhere else */

static union {
	struct dm_ioctl head;
	char room[4096];
} io;

static int ask(int fd, unsigned long what, unsigned int flags)
{
	io.head.version[0] = DM_VERSION_MAJOR;
	io.head.data_size = sizeof(io);
	io.head.data_start = sizeof(io.head);
	io.head.flags = flags;
	snprintf(io.head.name, sizeof(io.head.name), "medium");
	return ioctl(fd, what, &io);
}

static int fail(const char *what)
{
	fprintf(stderr, "medium-open: %s: %s\n", what, strerror(errno));
	return 1;
}

int main(int argc, char **argv)
{
	char *end = NULL;
	if (argc == 2 && !strcmp(argv[1], "-d")) {
		int c = open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
		return c >= 0 && ask(c, DM_DEV_REMOVE, 0) == 0 ? 0 : 1;
	}
	unsigned long long blocks = argc == 5 ? strtoull(argv[3], &end, 10) : 0;
	if (argc != 5 || *end || !blocks || strlen(argv[1]) > 200 || strlen(argv[2]) != 64 ||
	    argv[2][strspn(argv[2], "0123456789abcdef")] || !*argv[4] || argv[4][strspn(argv[4], "0123456789")]) {
		fputs("usage: medium-open <device> <root hash> <blocks> <tree> | medium-open -d\n", stderr);
		return 2;
	}
	int fd = open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return fail("/dev/mapper/control");
	if (ask(fd, DM_DEV_CREATE, 0) != 0)
		return fail("create");

	memset(&io, 0, sizeof(io));
	struct dm_target_spec *t = (struct dm_target_spec *)(io.room + sizeof(io.head));
	io.head.target_count = 1;
	t->length = blocks * 4;   /* sectors of 512 bytes */
	snprintf(t->target_type, sizeof(t->target_type), "verity");
	snprintf((char *)(t + 1), sizeof(io) - sizeof(io.head) - sizeof(*t), "1 %s %s 2048 4096 %llu %s sha256 %s -",
	         argv[1], argv[1], blocks, argv[4], argv[2]);
	if (ask(fd, DM_TABLE_LOAD, DM_READONLY_FLAG) != 0)
		return fail("dm-verity");

	memset(&io, 0, sizeof(io));
	if (ask(fd, DM_DEV_SUSPEND, 0) != 0)   /* without DM_SUSPEND_FLAG: start */
		return fail("start");
	printf("/dev/dm-%u\n", minor((dev_t)io.head.dev));
	return 0;
}
