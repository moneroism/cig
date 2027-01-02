/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* efi.c - UEFI boot entries (efi.h) */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "efi.h"

static void put16(unsigned char **p, unsigned v) { *(*p)++ = v & 0xff; *(*p)++ = (v >> 8) & 0xff; }
static void put32(unsigned char **p, unsigned long v) { for (int i = 0; i < 4; i++) *(*p)++ = (v >> (8 * i)) & 0xff; }
static void put64(unsigned char **p, unsigned long long v) { for (int i = 0; i < 8; i++) *(*p)++ = (v >> (8 * i)) & 0xff; }
static void put_ucs2(unsigned char **p, const char *s) { do put16(p, (unsigned char)*s); while (*s++); }

/* the GUID as text (lower case), from the 16 bytes as stored */
void efi_guid_text(const unsigned char b[16], char out[37])
{
	snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
	         b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

/* "EE32C236-4DA2-..." -> the 16 bytes as stored (first three fields little-endian) */
bool efi_guid_bytes(const char *g, unsigned char out[16])
{
	static const int order[16] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
	unsigned char raw[16];
	int n = 0;
	for (const char *c = g; *c && n < 16; c++) {
		if (*c == '-')
			continue;
		unsigned v;
		if (!c[1] || sscanf(c, "%2x", &v) != 1)
			return false;
		raw[n++] = (unsigned char)v;
		c++;
	}
	if (n != 16)
		return false;
	for (int i = 0; i < 16; i++)
		out[i] = raw[order[i]];
	return true;
}

/* Load option: attributes, file path list length, description (UCS-2), then the device path
 * HD(partition, GPT GUID)/File(<file>)/End */
size_t efi_load_option(const char *desc, const char *file, const struct efi_part *esp, unsigned char *out)
{
	unsigned char *p = out, *lenpos, *fpl;
	put32(&p, 7);                       /* efivarfs: NV | BS | RT */
	put32(&p, 1);                       /* LOAD_OPTION_ACTIVE */
	lenpos = p;
	put16(&p, 0);                       /* FilePathListLength, filled in below */
	put_ucs2(&p, desc);
	fpl = p;
	*p++ = 4; *p++ = 1; put16(&p, 42);  /* hard drive media device path */
	put32(&p, esp->num);
	put64(&p, esp->start);
	put64(&p, esp->size);
	memcpy(p, esp->guid, 16);
	p += 16;
	*p++ = 2;                           /* GPT */
	*p++ = 2;                           /* signature is a GUID */
	*p++ = 4; *p++ = 4; put16(&p, (unsigned)(4 + 2 * (strlen(file) + 1)));
	put_ucs2(&p, file);
	*p++ = 0x7f; *p++ = 0xff; put16(&p, 4);   /* end of the device path */
	unsigned fl = (unsigned)(p - fpl);
	lenpos[0] = fl & 0xff;
	lenpos[1] = (fl >> 8) & 0xff;
	return (size_t)(p - out);
}

/* efivarfs attributes (4), load option attributes (4), path length (2), description, then the
 * first device path node: hard drive (type 4, subtype 1), GUID at +24 */
bool efi_is_entry(const unsigned char *buf, size_t n, const char *desc, unsigned char guid[16])
{
	size_t dl = 2 * (strlen(desc) + 1);
	if (n < 10 + dl + 42)
		return false;
	for (size_t i = 0; i < dl; i += 2)
		if (buf[10 + i] != (unsigned char)desc[i / 2] || buf[11 + i] != 0)
			return false;
	if (buf[10 + dl] != 4 || buf[11 + dl] != 1)
		return false;
	memcpy(guid, buf + 10 + dl + 24, 16);
	return true;
}

size_t efi_read(const char *name, unsigned char *buf, size_t size)
{
	char path[128];
	snprintf(path, sizeof(path), EFIVARS "/%s-" EFI_GLOBAL, name);
	FILE *f = fopen(path, "rb");
	size_t n = f ? fread(buf, 1, size, f) : 0;
	if (f)
		fclose(f);
	return n;
}

bool efi_write(const char *name, const unsigned char *data, size_t len)
{
	char path[128];
	snprintf(path, sizeof(path), EFIVARS "/%s-" EFI_GLOBAL, name);
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	bool ok = fd >= 0 && write(fd, data, len) == (ssize_t)len;   /* efivarfs: a variable is one write */
	if (fd >= 0 && close(fd) != 0)
		ok = false;
	return ok;
}

int efi_free_number(void)
{
	char path[128];
	for (unsigned i = 0; i < 0x1000; i++) {
		snprintf(path, sizeof(path), EFIVARS "/Boot%04X-" EFI_GLOBAL, i);
		if (access(path, F_OK) != 0)
			return (int)i;
	}
	return -1;
}
