/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* sha256.c - SHA-256 of files and texts, with libcrypto */
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include <openssl/evp.h>

#include "smoke.h"

static void to_hex(const unsigned char md[32], char hex[65])
{
	for (int i = 0; i < 32; i++)
		snprintf(hex + 2 * i, 3, "%02x", md[i]);
}

void sha256_hex(const void *data, size_t len, char hex[65])
{
	unsigned char md[32];
	if (EVP_Digest(data, len, md, NULL, EVP_sha256(), NULL) != 1)
		die("SHA-256 failed");
	to_hex(md, hex);
}

bool sha256_raw(const char *path, unsigned char md[32])
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	EVP_MD_CTX *c = EVP_MD_CTX_new();
	unsigned char b[65536];
	ssize_t n = 0;
	unsigned int l = 0;
	bool ok = c && EVP_DigestInit_ex(c, EVP_sha256(), NULL) == 1;
	while (ok && (n = read(fd, b, sizeof(b))) > 0)
		ok = EVP_DigestUpdate(c, b, (size_t)n) == 1;
	ok = ok && n == 0 && EVP_DigestFinal_ex(c, md, &l) == 1 && l == 32;
	EVP_MD_CTX_free(c);
	close(fd);
	return ok;
}

bool sha256_file(const char *path, char hex[65])
{
	unsigned char md[32];
	if (!sha256_raw(path, md))
		return false;
	to_hex(md, hex);
	return true;
}
