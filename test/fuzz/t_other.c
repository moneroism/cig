/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* t_other.c - what the installer reads from other systems, the firmware, the kernel's log and the
 * network. The first byte says which reader; "\n%%\n" separates two inputs */
#include <stdlib.h>
#include <string.h>

#include "../../src/installer/started.h"
#include "../../src/installer/osprobe.h"
#include "../../src/installer/fwlog.h"
#include "../../src/installer/sys.h"
#include "../../src/installer/zone.h"
#include "../../src/efi/efi.h"
#include "fuzz.h"

const char *fuzz_dict[] = { "\n%%\n", "/cig\n", "/Windows\n", "/Ubuntu\n", "    path: boot():/EFI/BOOT/BOOTX64.EFI\n", "    path: guid(",
	"    entry: Windows Boot Manager\n", "):/EFI/ubuntu/shimx64.efi\n", "\x04\x01\x2a\x00", "\x04\x04", "\x7f\xff\x04\x00", "\x02\x02",
	"PRETTY_NAME=\"", "NAME=", "Loaded FW: ", "Linux version ", "iwlwifi 0000:00:14.3: ", "[    1.000000] ", "   ! ", ": setup failed\n",
	"loc=UA\n", "UA\t+5026+03031\tEurope/Kyiv\n", "UA\tUkraine\n", "intel-ucode/", "\n", NULL };
size_t fuzz_max_len = 8192;

static char *module_of(const char *driver)
{
	return strlen(driver) % 2 ? xstrdup("iwlwifi") : NULL;
}

void fuzz_one(const uint8_t *data, size_t len)
{
	if (!len)
		return;
	size_t n = len - 1;
	char *a = malloc(n + 1), *b, out[41];
	memcpy(a, data + 1, n);
	a[n] = '\0';
	/* bytes for the readers of binary data are only as long as they are: a read past them is found */
	b = memmem(a, n, "\n%%\n", 4);
	size_t bn = b ? n - (size_t)(b + 4 - a) : 0;
	unsigned char *bin = malloc(bn + 1);
	if (b) {
		*b = '\0';
		memcpy(bin, b + 4, bn);
	}
	bin[bn] = '\0';
	switch (data[0] % 6) {
	case 0: {
		unsigned char *exact = malloc(bn ? bn : 1), guid[16];
		memcpy(exact, bin, bn);
		free(started_entry(a, exact, bn, "0fc63daf-8483-4772-8e79-3d69d8477de4"));
		(void)efi_is_entry(exact, bn, "cig", guid);
		free(exact);
		break;
	}
	case 1:
		free(started_guess(a, b ? (char *)bin : NULL));
		break;
	case 2:
		if (probe_release(a, out, sizeof(out)))
			for (const char *c = out; *c; c++)
				if (*c < ' ' || *c > 126)   /* it goes to the screen as it is */
					abort();
		break;
	case 3: {
		struct drv *d = calloc(1, sizeof(*d));
		int nd = 1;
		strcpy(d->name, "iwlwifi");
		d->files = xstrdup("iwlwifi-a.ucode iwlwifi-b.ucode");
		fwlog_keep(&d, &nd, a, module_of);
		for (int i = 0; i < nd; i++)
			free(d[i].files);
		free(d);
		break;
	}
	case 4:
		free(setup_failed(a));
		break;
	case 5: {
		struct zone *z = NULL;
		char code[3];
		bool known = zone_country((char *)bin, code);
		(void)zone_find(a, a, known ? code : NULL, "ky", &z);
		free(z);
		break;
	}
	}
	free(bin);
	free(a);
}
