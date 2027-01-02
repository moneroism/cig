/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* t_symbols.c - smoke's reader of ELF symbol tables (read_symbols in src/smoke/symbols.c): every
 * program that is installed goes through it, Alpine's and downloaded ones too */
#include "../../src/smoke/symbols.c"
#include "fuzz.h"

/* smoke's root (main.c): a folder that does not exist, so nothing on the host is read or written */
const char *ROOT = "/nonexistent-cig-fuzz", *PKGROOT = "/nonexistent-cig-fuzz/usr/pkg",
           *INV = "/nonexistent-cig-fuzz/usr/pkg/INVENTORY", *CIG_VAR = "/nonexistent-cig-fuzz/var",
           *CIG_REPO = "/nonexistent-cig-fuzz/repo", *CIGBUILD = "/nonexistent-cig-fuzz/cigbuild";

/* main.c's questions: nobody answers them here */
bool ask_yn(const char *q, bool def)
{
	(void)q;
	return def;
}

const char *fuzz_dict[] = { "\177ELF\x02\x01\x01", "libc.so", "\x0b\0\0\0", "\x05\0\0\0", "\xff\xff\xff\xff", NULL };
size_t fuzz_max_len = 65536;

void fuzz_one(const uint8_t *data, size_t len)
{
	const char *f = fuzz_file(data, len), *root = ROOT;
	ROOT = "";
	struct obj *o = obj_read(f);
	ROOT = root;
	for (size_t i = 0; i < o->nundef; i++)
		(void)defines(o, o->undef[i], hash(o->undef[i]));
	for (size_t i = 0; i < o->ncopies; i++)
		(void)defines(o, o->copies[i], hash(o->copies[i]));
	obj_free(o);
}
