/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* fwlog_test.c - which firmware is installed for a driver (fwlog.c), with kernel log lines of
 * real cards: GitHub issue #3 (Intel WiFi without its microcode) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../fwlog.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static char *module_of(const char *driver)
{
	return !strcmp(driver, "rtw_8821ce") ? xstrdup("rtw88_8821ce") : NULL;
}

static struct drv *drivers(int n, const char *const (*d)[2])
{
	struct drv *v = xmalloc((size_t)(n ? n : 1) * sizeof(*v));
	for (int i = 0; i < n; i++) {
		memset(&v[i], 0, sizeof(v[i]));
		snprintf(v[i].name, sizeof(v[i].name), "%s", d[i][0]);
		v[i].files = xstrdup(d[i][1]);
		v[i].on = true;
	}
	return v;
}

static void drop(struct drv *v, int n)
{
	for (int i = 0; i < n; i++)
		free(v[i].files);
	free(v);
}

static bool no_failure(const char *log)
{
	char *f = setup_failed(log);
	bool none = !*f;
	free(f);
	return none;
}

int main(void)
{
	/* AX210: the module names API 100, the card's newest is 89; the files as loaded */
	const char *const intel[][2] = {
		{ "iwlwifi", "iwlwifi-cc-a0-77.ucode iwlwifi-ty-a0-gf-a0-100.ucode iwlwifi-ty-a0-gf-a0.pnvm" },
		{ "i915", "i915/glk_dmc_ver1_04.bin i915/icl_dmc_ver1_09.bin" },
		{ "xhci_pci", "renesas_usb_fw.mem" },
	};
	const char *log =
		"[    0.000000] Linux version 6.18.69\n"
		"[    2.100000] i915 0000:00:02.0: Loaded FW: i915/glk_dmc_ver1_04.bin, sha256: 00\n"
		"[    3.200000] iwlwifi 0000:01:00.0: Direct firmware load for iwlwifi-ty-a0-gf-a0-100.ucode failed with error -2\n"
		"[    3.300000] iwlwifi 0000:01:00.0: Loaded FW: iwlwifi-ty-a0-gf-a0-89.ucode, sha256: 01\n"
		"[    3.400000] iwlwifi 0000:01:00.0: Loaded FW: iwlwifi-ty-a0-gf-a0.pnvm, sha256: 02\n"
		"[    3.500000] iwlwifi 0000:01:00.0: Loaded FW: iwlwifi-ty-a0-gf-a0-89.ucode, sha256: 01\n";
	int n = 3;
	struct drv *v = drivers(n, intel);
	fwlog_keep(&v, &n, log, module_of);
	CHECK(n == 3);
	CHECK(word_in(v[0].files, "iwlwifi-ty-a0-gf-a0-89.ucode"));
	CHECK(word_in(v[0].files, "iwlwifi-ty-a0-gf-a0.pnvm"));
	CHECK(!word_in(v[0].files, "iwlwifi-cc-a0-77.ucode"));
	CHECK(v[0].on && v[0].loaded == 2 && v[0].nreq == 4);
	CHECK(!strcmp(v[1].files, "i915/glk_dmc_ver1_04.bin") && v[1].loaded == 1);
	CHECK(!v[2].on && v[2].loaded == 0 && !strcmp(v[2].files, "renesas_usb_fw.mem"));

	/* the only file loaded is one the module does not name (it was switched off before) */
	drop(v, n);
	n = 1;
	v = drivers(n, intel);
	fwlog_keep(&v, &n, "Linux version 6\n[    3.3] iwlwifi 0000:01:00.0: Loaded FW: iwlwifi-so-a0-gf4-a0-89.ucode, sha256: 01", module_of);
	CHECK(n == 1 && v[0].on && !strcmp(v[0].files, "iwlwifi-so-a0-gf4-a0-89.ucode"));

	/* a driver under another name than its module; one that names no files; no time stamps */
	const char *const rtw[][2] = { { "rtw88_8821ce", "rtw88/other.bin" } };
	drop(v, n);
	n = 1;
	v = drivers(n, rtw);
	fwlog_keep(&v, &n, "Linux version 6\nrtw_8821ce 0000:01:00.0: Loaded FW: rtw88/rtw8821c_fw.bin, sha256: 03\n"
	                   "quiet-drv 1-1:1.0: Loaded FW: quiet.fw, sha256: 04\n"
	                   "microcode microcode: Loaded FW: intel-ucode/06-7a-08, sha256: 05\n"
	                   "(NULL device *): Loaded FW: nobody.fw, sha256: 06\n", module_of);
	CHECK(n == 2);
	CHECK(!strcmp(v[0].files, "rtw88/rtw8821c_fw.bin"));
	if (n == 2)
		CHECK(!strcmp(v[1].name, "quiet-drv") && !strcmp(v[1].files, "quiet.fw") && v[1].on);

	/* Bluetooth: the line names the class, not the driver, and no driver's list names the file */
	const char *const bt[][2] = { { "btintel", "intel/ibt-11-5.sfi" } };
	drop(v, n);
	n = 1;
	v = drivers(n, bt);
	fwlog_keep(&v, &n, "Linux version 6\n[   80.1] bluetooth hci0: Loaded FW: intel/ibt-0040-0041.sfi, sha256: 07\n"
	                   "[   82.1] bluetooth hci0: Loaded FW: intel/ibt-0040-0041.ddc, sha256: 08\n", module_of);
	CHECK(n == 2 && !v[0].on);
	if (n == 2)
		CHECK(v[1].on && v[1].loaded == 2 && !strcmp(v[1].files, "intel/ibt-0040-0041.sfi intel/ibt-0040-0041.ddc"));

	/* no firmware log: every driver keeps its whole list */
	drop(v, n);
	n = 3;
	v = drivers(n, intel);
	fwlog_keep(&v, &n, "[    0.0] Linux version\n", module_of);
	CHECK(n == 3 && v[0].on && v[0].loaded == -1 && !strcmp(v[0].files, intel[0][1]) && v[0].nreq == 3);
	fwlog_keep(&v, &n, NULL, module_of);
	CHECK(v[2].on && v[2].loaded == -1);

	/* the start of the log is gone: nothing is left out for not being in it */
	drop(v, n);
	n = 3;
	v = drivers(n, intel);
	fwlog_keep(&v, &n, "[    3.4] iwlwifi 0000:01:00.0: Loaded FW: iwlwifi-ty-a0-gf-a0.pnvm, sha256: 02\n", module_of);
	CHECK(n == 3 && word_in(v[0].files, "iwlwifi-ty-a0-gf-a0-100.ucode") && word_in(v[0].files, "iwlwifi-ty-a0-gf-a0.pnvm"));
	CHECK(v[0].loaded == 1 && v[0].nreq == 3);
	CHECK(v[1].on && v[1].loaded == -1 && !strcmp(v[1].files, intel[1][1]));

	/* whole names, not parts of longer ones */
	CHECK(!word_in("ath9k_htc/htc_9271.fw", "htc_9271.fw"));
	CHECK(word_in("a.fw htc_9271.fw", "htc_9271.fw"));

	/* packages whose setup failed, from smoke's lines in the install log */
	char *f = setup_failed("==> x\n   ! alpine-thunderbird: setup failed\nnote: setup failed\n"
	                       "   ! busybox: setup failed (run: smoke hooks busybox)\n   ! the rest: setup failed\n"
	                       "   ! dwl: setup failed\n   ! dwl: setup failed");
	CHECK(!strcmp(f, "alpine-thunderbird dwl"));
	CHECK(no_failure("==> x\nall well\n") && no_failure(NULL) && no_failure("   ! : setup failed\n"));
	free(f);
	drop(v, n);

	if (!fails)
		puts("as expected: firmware of each driver");
	return fails != 0;
}
