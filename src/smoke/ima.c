/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * ima.c - Layer 3: smoke signs what it installs for the kernel's IMA appraisal.
 *
 * The device's own key (made by the installer) signs the SHA-256 of every program, library and
 * other executable file a package brings, and of the real copies smoke makes (copy_files,
 * /etc). The signature goes into the file's security.ima attribute (IMA signature v2, RSA PKCS#1
 * v1.5, the key's id = the last 4 bytes of its certificate's subject key identifier). The kernel,
 * compiled with that key, then runs only files signed this way (/etc/cig/ima/policy).
 *
 *   $ROOT/etc/cig/ima/active      signing is on (the installer creates it after signing all)
 *   $ROOT/etc/cig/ima/device.key  the private key, PEM; with a passphrase unless mode is "none"
 *   $ROOT/etc/cig/ima/mode        always | boot | none: when the passphrase is asked
 *                                 (every smoke run that signs; once per boot: then kept in
 *                                 root's kernel keyring; never)
 *   $ROOT/etc/keys/x509_ima.der   its certificate, from the linux package (the key id)
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <termios.h>
#include <unistd.h>
#include <dirent.h>

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include "smoke.h"

#define KEYRING_DESC "cig:ima-device-key"
#define KEY_SPEC_USER_KEYRING -4
#define KEYCTL_SEARCH 10
#define KEYCTL_READ 11

static EVP_PKEY *key;
static unsigned char keyid[4];

bool ima_active(void)
{
	char *p = xasprintf("%s/etc/cig/ima/active", ROOT);
	bool on = exists(p);
	free(p);
	return on;
}

/* a file the kernel would appraise: executable, or an ELF file (libraries are mapped, not run) */
bool ima_wants(const char *path)
{
	struct stat st;
	if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return false;
	if (st.st_mode & 0111)
		return true;
	unsigned char m[4] = { 0 };
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	bool elf = read(fd, m, 4) == 4 && !memcmp(m, "\177ELF", 4);
	close(fd);
	return elf;
}

/* the passphrase: typed on the terminal (not shown), or one line on stdin when that is no
 * terminal (the installer) */
static int passphrase(char *buf, int size, int rwflag, void *u)
{
	(void)rwflag;
	(void)u;
	int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
	bool tty = isatty(0) && fd >= 0;
	FILE *in = stdin;
	struct termios old, quiet;
	if (tty) {
		in = fdopen(fd, "r+");
		if (!in)
			return -1;
		fputs("Layer 3: passphrase of this device's signing key: ", in);
		fflush(in);
		tcgetattr(fd, &old);
		quiet = old;
		quiet.c_lflag &= (tcflag_t)~ECHO;
		tcsetattr(fd, TCSAFLUSH, &quiet);
	}
	char *ok = fgets(buf, size, in);
	if (tty) {
		tcsetattr(fd, TCSAFLUSH, &old);
		fputs("\n", in);
		fclose(in);
	} else if (fd >= 0) {
		close(fd);
	}
	if (!ok)
		return -1;
	buf[strcspn(buf, "\n")] = '\0';
	return (int)strlen(buf);
}

static char *mode(void)
{
	char *p = xasprintf("%s/etc/cig/ima/mode", ROOT), *t = read_file(p);
	free(p);
	if (!t)
		return xstrdup("always");
	t[strcspn(t, " \t\n")] = '\0';
	return t;
}

/* once per boot: the unlocked key in root's kernel keyring (never for another root) */
static EVP_PKEY *from_keyring(void)
{
	long id = syscall(SYS_keyctl, KEYCTL_SEARCH, KEY_SPEC_USER_KEYRING, "user", KEYRING_DESC, 0);
	if (id < 0)
		return NULL;
	unsigned char buf[16384];
	long n = syscall(SYS_keyctl, KEYCTL_READ, id, buf, sizeof(buf));
	if (n <= 0 || n > (long)sizeof(buf))
		return NULL;
	const unsigned char *p = buf;
	EVP_PKEY *k = d2i_AutoPrivateKey(NULL, &p, n);
	OPENSSL_cleanse(buf, sizeof(buf));
	return k;
}

static void to_keyring(EVP_PKEY *k)
{
	unsigned char *der = NULL;
	int n = i2d_PrivateKey(k, &der);
	if (n <= 0)
		return;
	if (syscall(SYS_add_key, "user", KEYRING_DESC, der, (size_t)n, KEY_SPEC_USER_KEYRING) < 0)
		warn("Layer 3: the key could not be kept for this boot (%s): asked again next time", strerror(errno));
	OPENSSL_clear_free(der, (size_t)n);
}

static void load_key(void)
{
	if (key)
		return;
	char *m = mode(), *kp = xasprintf("%s/etc/cig/ima/device.key", ROOT);
	char *cp = xasprintf("%s/etc/keys/x509_ima.der", ROOT);
	bool boot = !strcmp(m, "boot") && !*ROOT;
	if (boot)
		key = from_keyring();
	if (!key) {
		FILE *f = fopen(kp, "r");
		if (!f)
			die("Layer 3: cannot read the signing key %s: %s", kp, strerror(errno));
		for (int tries = 0; !key && tries < 3; tries++) {
			rewind(f);
			key = PEM_read_PrivateKey(f, NULL, passphrase, NULL);
			if (!key && (!isatty(0) || !strcmp(m, "none")))
				break;
			if (!key)
				fputs("Wrong passphrase.\n", stderr);
		}
		fclose(f);
		if (!key)
			die("Layer 3: the signing key could not be unlocked: nothing is installed unsigned");
		if (boot)
			to_keyring(key);
	}
	/* the key id from its certificate, which must be for this very key */
	FILE *cf = fopen(cp, "rb");
	X509 *x = cf ? d2i_X509_fp(cf, NULL) : NULL;
	if (cf)
		fclose(cf);
	const ASN1_OCTET_STRING *skid = x ? X509_get0_subject_key_id(x) : NULL;
	if (!skid || skid->length < 4)
		die("Layer 3: no usable certificate %s (from the linux package)", cp);
	EVP_PKEY *pub = X509_get0_pubkey(x);
	if (!pub || EVP_PKEY_eq(pub, key) != 1)
		die("Layer 3: %s is not the certificate of this device's key", cp);
	memcpy(keyid, skid->data + skid->length - 4, 4);
	X509_free(x);
	free(m);
	free(kp);
	free(cp);
}

static bool hash_file(const char *p, unsigned char md[32])
{
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	EVP_MD_CTX *c = EVP_MD_CTX_new();
	unsigned char b[65536];
	ssize_t n;
	unsigned int l = 0;
	bool ok = c && EVP_DigestInit_ex(c, EVP_sha256(), NULL) == 1;
	while (ok && (n = read(fd, b, sizeof(b))) > 0)
		ok = EVP_DigestUpdate(c, b, (size_t)n) == 1;
	ok = ok && n == 0 && EVP_DigestFinal_ex(c, md, &l) == 1 && l == 32;
	EVP_MD_CTX_free(c);
	close(fd);
	return ok;
}

void ima_sign(const char *path)
{
	unsigned char md[32], sig[9 + 1024];
	size_t sl = sizeof(sig) - 9;
	load_key();
	EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(key, NULL);
	if (!hash_file(path, md) || !ctx || EVP_PKEY_sign_init(ctx) <= 0 ||
	    EVP_PKEY_CTX_set_rsa_padding(ctx, RSA_PKCS1_PADDING) <= 0 ||
	    EVP_PKEY_CTX_set_signature_md(ctx, EVP_sha256()) <= 0 || EVP_PKEY_sign(ctx, sig + 9, &sl, md, 32) <= 0)
		die("Layer 3: cannot sign %s", path);
	EVP_PKEY_CTX_free(ctx);
	sig[0] = 3;   /* EVM_IMA_XATTR_DIGSIG */
	sig[1] = 2;   /* signature version 2 */
	sig[2] = 4;   /* HASH_ALGO_SHA256 */
	memcpy(sig + 3, keyid, 4);
	sig[7] = (unsigned char)(sl >> 8);
	sig[8] = (unsigned char)(sl & 0xff);
	if (setxattr(path, "security.ima", sig, 9 + sl, 0) != 0)
		die("Layer 3: cannot sign %s: %s", path, strerror(errno));
}

/* every file below dir the kernel would appraise; dir's .meta is skipped; returns how many */
size_t ima_sign_tree(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	size_t n = 0;
	if (!d)
		return 0;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !strcmp(e->d_name, ".meta"))
			continue;
		char *p = xasprintf("%s/%s", dir, e->d_name);
		if (is_real_dir(p))
			n += ima_sign_tree(p);
		else if (ima_wants(p)) {
			ima_sign(p);
			n++;
		}
		free(p);
	}
	closedir(d);
	return n;
}

/* smoke sign --all: every installed package, and the real copies smoke made of their files;
 * smoke sign <file>...: files of the owner's own (approved like this, they run) */
int ima_cmd_sign(int n, char **args)
{
	if (n == 1 && !strcmp(args[0], "--all")) {
		size_t count = 0;
		inv_init();
		for (size_t i = 0; i < inv_count(); i++) {
			const struct inv_ent *e = inv_at(i);
			char *D = xasprintf("%s/%s/%s", PKGROOT, e->name, e->folder), *fl = xasprintf("%s/.meta/FILES", D);
			struct strv files = { 0 };
			count += ima_sign_tree(D);
			read_lines(fl, &files);
			for (size_t j = 0; j < files.n; j++) {   /* a real file where the package's file is: a copy */
				char *p = xasprintf("%s/%s", ROOT, files.v[j]);
				if (ima_wants(p)) {
					ima_sign(p);
					count++;
				}
				free(p);
			}
			sv_free(&files);
			free(D);
			free(fl);
		}
		info("Layer 3: %zu files signed", count);
		return 0;
	}
	if (n < 1)
		die("usage: smoke sign --all | <file>...");
	for (int i = 0; i < n; i++) {
		if (!is_file(args[i]))
			die("%s: not a file", args[i]);
		ima_sign(args[i]);
		info("Layer 3: %s signed", args[i]);
	}
	return 0;
}
