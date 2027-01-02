/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* seal.c - the install medium's hash tree (scripts/build-media.sh; libcrypto):
 *   medium-seal note <label>  prints a small cpio: etc/medium-label, and etc/medium-check, all zeros. It
 *                           goes onto the ESP, and the medium's kernel unpacks it over its own initramfs
 *   medium-seal seal <iso>  hashes the ISO's filesystem, writes the tree into the partition made
 *                           for it and the root hash into that note
 * The tree is dm-verity's (version 1, SHA-256, no salt, data blocks of 2048 bytes because ISO 9660
 * takes no larger ones, hash blocks of 4096): medium-open hands it to the kernel. */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/evp.h>

#define DATA 2048u
#define HASH 4096u
#define PER  (HASH / 32)   /* digests in a hash block */
#define NOTE "cig-medium 1 "
/* "cig-medium 1 <root hash> <blocks> <tree>\n", of one length whatever it says */
#define NOTE_LEN (sizeof(NOTE) - 1 + 64 + 1 + 12 + 1 + 12 + 1)

/* partition types, as they are on the disk: EFI system, and the hash tree of an x86-64 root */
static const unsigned char ESP[16]  = { 0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11, 0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b };
static const unsigned char TREE[16] = { 0xed, 0x57, 0x73, 0x2c, 0xd2, 0xeb, 0xd9, 0x46, 0xae, 0xc1, 0x23, 0xd4, 0x37, 0xec, 0x2b, 0xf5 };

struct part {
	uint64_t at, size;   /* bytes; size 0: not there */
};

__attribute__((noreturn, format(printf, 1, 2)))
static void die(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fputs("medium-seal: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
	exit(1);
}

static uint64_t le(const unsigned char *p, int n)
{
	uint64_t v = 0;
	while (n--)
		v = v << 8 | p[n];
	return v;
}

static void *room(size_t n)
{
	void *p = calloc(1, n);
	if (!p)
		die("no memory");
	return p;
}

static void get(int fd, void *to, size_t n, uint64_t at)
{
	for (size_t done = 0; done < n;) {
		ssize_t r = pread(fd, (char *)to + done, n - done, (off_t)(at + done));
		if (r <= 0)
			die("read at byte %llu: %s", (unsigned long long)(at + done), r ? strerror(errno) : "the file ends there");
		done += (size_t)r;
	}
}

static void put(int fd, const void *from, size_t n, uint64_t at)
{
	for (size_t done = 0; done < n;) {
		ssize_t r = pwrite(fd, (const char *)from + done, n - done, (off_t)(at + done));
		if (r <= 0)
			die("write at byte %llu: %s", (unsigned long long)(at + done), strerror(errno));
		done += (size_t)r;
	}
}

static void sha(const unsigned char *p, size_t n, unsigned char *md)
{
	static EVP_MD_CTX *c;
	static EVP_MD *m;
	if (!c && (!(c = EVP_MD_CTX_new()) || !(m = EVP_MD_fetch(NULL, "SHA256", NULL))))
		die("libcrypto has no SHA-256");
	if (EVP_DigestInit_ex2(c, m, NULL) != 1 || EVP_DigestUpdate(c, p, n) != 1 || EVP_DigestFinal_ex(c, md, NULL) != 1)
		die("SHA-256 failed");
}

/* the only partition of a type in the ISO's GPT */
static struct part find_part(int fd, const unsigned char type[16], const char *what)
{
	unsigned char h[512], e[128];
	struct part p = { 0, 0 };
	get(fd, h, sizeof(h), 512);
	if (memcmp(h, "EFI PART", 8) || le(h + 84, 4) != sizeof(e))
		die("no partition table (GPT)");
	for (uint64_t i = 0; i < le(h + 80, 4) && i < 256; i++) {
		get(fd, e, sizeof(e), le(h + 72, 8) * 512 + i * sizeof(e));
		if (memcmp(e, type, 16))
			continue;
		if (p.size)
			die("two partitions for %s", what);
		p.at = le(e + 32, 8) * 512;
		p.size = (le(e + 40, 8) + 1) * 512 - p.at;
	}
	if (!p.size)
		die("no partition for %s", what);
	return p;
}

/* a cpio entry (newc): header, name and text, each padded to 4 bytes */
static void entry(const char *name, unsigned int mode, const char *text)
{
	static const char zero[4];
	size_t nl = strlen(name) + 1, tl = strlen(text);
	printf("070701%08X%08X%08X%08X%08X%08X%08zX%08X%08X%08X%08X%08zX%08X", 1u, mode, 0u, 0u, 1u, 0u, tl, 0u, 0u, 0u, 0u, nl, 0u);
	fwrite(name, 1, nl, stdout);
	fwrite(zero, 1, (4 - (110 + nl) % 4) % 4, stdout);
	fwrite(text, 1, tl, stdout);
	fwrite(zero, 1, (4 - tl % 4) % 4, stdout);
}

static void note_text(char text[NOTE_LEN + 1], const char *root, uint64_t blocks, uint64_t tree)
{
	if (snprintf(text, NOTE_LEN + 1, NOTE "%s %012llu %012llu\n", root, (unsigned long long)blocks, (unsigned long long)tree) != (int)NOTE_LEN)
		die("the note does not have its length");
}

static void empty_note(char text[NOTE_LEN + 1])
{
	char zeros[65];
	memset(zeros, '0', 64);
	zeros[64] = 0;
	note_text(text, zeros, 0, 0);
}

/* one level of the tree: the digest of every block of `size` bytes, in whole hash blocks */
static unsigned char *level(const unsigned char *from, uint64_t n, uint64_t *blocks)
{
	*blocks = (n + PER - 1) / PER;
	unsigned char *to = room(*blocks * HASH);
	for (uint64_t i = 0; i < n; i++)
		sha(from + i * HASH, HASH, to + i * 32);
	return to;
}

static void seal(const char *iso)
{
	int fd = open(iso, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		die("%s: %s", iso, strerror(errno));
	unsigned char pvd[DATA];
	get(fd, pvd, sizeof(pvd), 16 * DATA);
	if (memcmp(pvd, "\1CD001", 6) || le(pvd + 128, 2) != DATA)
		die("%s: no ISO 9660 filesystem", iso);
	uint64_t n = le(pvd + 80, 4);   /* the filesystem's size in its blocks */
	struct part esp = find_part(fd, ESP, "the kernel (EFI system)"), tree = find_part(fd, TREE, "the hash tree");
	uint64_t skip = (HASH - tree.at % HASH) % HASH;   /* xorriso puts a partition on any block of 2048 */
	tree.at += skip;
	tree.size -= skip < tree.size ? skip : tree.size;
	if (!n || n * DATA > esp.at || n * DATA > tree.at)
		die("the filesystem's %llu blocks and the partitions do not fit together", (unsigned long long)n);

	/* the lowest level, of the ISO's own blocks, then levels of hash blocks up to a single one */
	unsigned char *lv[8], *buf = room(512 * DATA), md[32];
	uint64_t size[8], all;
	int top = 0;
	size[0] = (n + PER - 1) / PER;
	lv[0] = room(size[0] * HASH);
	for (uint64_t i = 0; i < n; i += 512) {
		uint64_t m = n - i < 512 ? n - i : 512;
		get(fd, buf, m * DATA, i * DATA);
		for (uint64_t k = 0; k < m; k++)
			sha(buf + k * DATA, DATA, lv[0] + (i + k) * 32);
	}
	for (all = size[0]; size[top] > 1; top++) {
		lv[top + 1] = level(lv[top], size[top], &size[top + 1]);
		all += size[top + 1];
	}
	if (all * HASH > tree.size)
		die("the hash tree has %llu bytes, its partition only %llu", (unsigned long long)(all * HASH), (unsigned long long)tree.size);
	sha(lv[top], HASH, md);

	/* the note: exactly one, still empty */
	char want[NOTE_LEN + 1], text[NOTE_LEN + 1], root[65];
	empty_note(want);
	unsigned char *b = room(esp.size), *at = NULL;
	get(fd, b, esp.size, esp.at);
	for (unsigned char *p = b; (p = memmem(p, esp.size - (size_t)(p - b), want, NOTE_LEN)); p++) {
		if (at)
			die("the ESP holds the empty note twice");
		at = p;
	}
	if (!at)
		die("the ESP holds no empty note (medium-seal note), or the ISO is sealed already");

	uint64_t where = tree.at;   /* on the disk the single block comes first, the largest level last */
	for (int i = top; i >= 0; i--) {
		put(fd, lv[i], size[i] * HASH, where);
		where += size[i] * HASH;
		free(lv[i]);
	}
	for (int i = 0; i < 32; i++)
		snprintf(root + 2 * i, 3, "%02x", md[i]);
	note_text(text, root, n, tree.at / HASH);
	put(fd, text, NOTE_LEN, esp.at + (uint64_t)(at - b));
	if (fsync(fd) != 0 || close(fd) != 0)
		die("%s: %s", iso, strerror(errno));
	free(b);
	free(buf);
	fputs(text, stdout);
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "note")) {
		char text[NOTE_LEN + 1];
		empty_note(text);
		entry("etc/medium-check", 0100644, text);
		entry("etc/medium-label", 0100644, argv[2]);
		entry("TRAILER!!!", 0, "");
	} else if (argc == 3 && !strcmp(argv[1], "seal")) {
		seal(argv[2]);
	} else {
		fputs("usage: medium-seal note <label> | medium-seal seal <iso>\n", stderr);
		return 2;
	}
	return fflush(stdout) == 0 ? 0 : 1;
}
