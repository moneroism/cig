/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/*
 * smoke - cig's package manager.
 *
 * Every package lives in its own folder:   /usr/pkg/<name>/<version>-<rel>-<id>/
 * /usr only contains links into those folders. /etc files are real copies
 * (editable); the package folder keeps the pristine version.
 * /usr/pkg/INVENTORY lists every installed package and WHY it is there.
 *
 * Same commands, inventory and package format as the shell version it replaces.
 */
#ifndef SMOKE_H
#define SMOKE_H

#include <stdbool.h>
#include <stddef.h>

#include "../mem/mem.h"

/* a growable list of strings (each one owned by the list) */
struct strv {
	char **v;
	size_t n, cap;
};
void sv_push(struct strv *s, const char *str);
void sv_free(struct strv *s);
char *sv_join(const struct strv *s, const char *sep);
bool sv_has(const struct strv *s, const char *str);
void sv_words(struct strv *s, const char *str);   /* split on blanks */
void sv_sort(struct strv *s);

/* settings (main.c) */
extern const char *ROOT;      /* "" = this system; a directory for testing */
extern const char *PKGROOT;   /* $ROOT/usr/pkg */
extern const char *INV;       /* $PKGROOT/INVENTORY */
extern const char *CIG_VAR, *CIG_REPO, *CIGBUILD;

bool ask_yn(const char *q, bool def);   /* main.c */

/* util.c */
_Noreturn void die(const char *fmt, ...);
void info(const char *fmt, ...);
void warn(const char *fmt, ...);
bool starts_with(const char *s, const char *prefix);
bool valid_name(const char *name);        /* a package name: a-z 0-9 + . _ -, not starting with . */
bool safe_relpath(const char *path);      /* relative, no .. component: stays inside its folder */

bool is_link(const char *p);       /* the path itself is a symlink */
bool is_real_dir(const char *p);   /* a directory, not a link to one */
bool is_file(const char *p);       /* regular file, links followed (test -f) */
char *recipe_path(const char *name);   /* cig's recipe, or a local one ($CIG_VAR/local/packages) */
bool exists(const char *p);        /* links followed (test -e) */
char *read_link(const char *p);    /* NULL if not a link */
char *dir_name(const char *p);
void mkdir_p(const char *p);
void rm_rf(const char *p);
void copy_file(const char *src, const char *dst);    /* cp -p */
void copy_entry(const char *src, const char *dst);   /* cp -a */
bool same_content(const char *a, const char *b);     /* cmp -s */
char *read_file(const char *p);                      /* NULL if missing */
void write_file(const char *p, const char *data);    /* via p.tmp + rename */
void read_lines(const char *p, struct strv *out);    /* missing file: nothing */
int run(char *const argv[], int stdout_fd);          /* exit status; stdout_fd -1 = inherit */
char *capture(char *const argv[]);                   /* stdout, NULL on failure */
bool in_path(const char *cmd);
bool glob_match(const char *pat, const char *s);
bool matches_any(const char *p, const char *globs);  /* p matches g or g/... */

/* sha256.c */
bool sha256_file(const char *path, char hex[65]);
bool sha256_raw(const char *path, unsigned char md[32]);
void sha256_hex(const void *data, size_t len, char hex[65]);

/* inventory.c: one line per package
 *   name  version-rel  reason  depends(comma or -)  package-sha256  folder */
struct inv_ent {
	char *name, *version, *reason, *depends, *sha, *folder;
};
/* ima.c: Layer 3, signing for the kernel's IMA appraisal */
bool ima_active(void);                 /* $ROOT/etc/cig/ima/active */
bool ima_wants(const char *path);      /* a regular file the kernel appraises: executable or ELF */
void ima_sign(const char *path);       /* dies when it cannot */
size_t ima_sign_tree(const char *dir); /* every such file below dir (not its .meta) */
int ima_cmd_sign(int n, char **args);  /* smoke sign --all | <file>... */

void inv_init(void);
void inv_reload(void);   /* another smoke may have changed it */
bool inv_sealed(void);
bool inv_changes(struct strv *gone, struct strv *added);
void inv_reseal(void);   /* smoke seal */
size_t inv_count(void);
const struct inv_ent *inv_at(size_t i);
const struct inv_ent *inv_get(const char *name);
void inv_put(const char *name, const char *version, const char *reason,
             const char *depends, const char *sha, const char *folder);
void inv_del(const char *name);
char *pkg_path(const struct inv_ent *e, const char *rel);        /* ROOT/usr/pkg/<name>/<folder> and rel behind it */
void pkg_files(const struct inv_ent *e, struct strv *out);       /* its files, as in the package: usr/..., etc/... */
char *pkg_layout(const struct inv_ent *e, const char *key);      /* its link_dirs or copy_files; "" without */
void needed_by(const char *name, struct strv *out);

/* install.c */
void usr_writable(void);
void install_pkg(const char *name, const char *reason);
void restore_pkg(const char *name, const char *version, const char *reason, const char *depends,
                 const char *sha, const char *folder);   /* smoke rollback */
bool has_file_list(const struct inv_ent *e);
char *placing(const char *name);
void placing_undo(void);
void drop_stale(const char *name);
void drop_folder(const char *name, const char *folder);
const struct strv *installs_under_way(void);
char *pkgfile_of(const char *name, bool build);
char *link_owner(const char *path);

char *link_dir_top(const char *p, const char *globs);
char *meta_field(const char *text, const char *key);

/* pending.c: an add or update that does not finish leaves a note */
bool pending_show(void);
void pending_begin(const char *what);
void pending_end(void);
void pending_forget(void);
bool pending_rollback(void);
bool pending_update(void);
bool pending_any(void);
void pending_nothing_to_do(const char *what);

/* rollback.c: undo the last update (optional: rollback=yes in /etc/smoke/smoke.conf) */
bool rollback_on(void);
void rollback_begin(const char *what, const struct strv *going, bool again);
void rollback_finished(void);
bool rollback_keeps(const char *name, const char *folder);
void rollback_forget(const char *name);
void rollback_renamed(const char *a, const char *b);
bool rollback(bool yes);

/* bootentry.c: the previous kernel in the firmware's boot menu */
int previous_kernel_entry(void);
/* bootmenu.c: the menu of the package limine, with the other systems of this computer */
int boot_menu(bool say);

/* box.c: smoke box, which programs run in a box and what they see */
bool box_args(int n, char **args);
int box_cmd(int n, char **args);

/* claims.c: which package owns which path */
const char *package_text(const char *f);   /* a package file's .PKGINFO and .FILES */
void package_files(const char *text, struct strv *out);   /* the files named in it */
void claims_check(const struct strv *order);   /* before the first install; dies on a conflict */
size_t claims_check_one(const char *name, const struct strv *files, const char *linkdirs);
/* an update: these are still to come; proven: claims_check() has compared them already */
void claims_coming(const struct strv *order, size_t first, bool proven);

/* takeover.c: a library that is both Alpine's and cig's */
bool takes_over(const char *a, const struct strv *files, const char *b, const char *text);
char *taken_by(const char *a, const struct strv *files);
char *taken_by_installed(const char *a);
char *depends_renamed(const char *list, const char *a, const char *b);
void take_over(const char *name);
void take_over_all(void);

/* plan.c: worked out from the recipes before anything changes */
void plan_load(const struct strv *names, bool makedeps);
void plan_more(const struct strv *names, bool makedeps);
void plan_needs(const char *name, const struct strv *deps);
void plan_order(const struct strv *names, bool installed_too, bool compile, struct strv *order);
void plan_names(struct strv *out);
const char *plan_version(const char *name);   /* version-rel; NULL: no recipe */
const char *plan_file(const char *name);
bool plan_runtime(const char *top, const char *name);

/* remove.c */
void rmdir_up(const char *rel);       /* an emptied folder and its emptied parents */
void orphans(struct strv *out);       /* dependencies nothing installed needs */
void remove_pkg(const char *name, bool force);
bool others_have(const char *p, const char *name);   /* a file outside /usr that went over to another package */
void autoremove(struct strv *only);   /* NULL: every orphaned dependency */
size_t remove_build_deps(void);       /* after add and update: what only compiling needed */
void remove_with_depends(char **names, int n, bool essential_too);   /* smoke remove: and their own orphaned dependencies */

/* audit.c */
int audit(bool quick);
int audit_libraries(const char *only);   /* the library part of audit (of one package): problems found */
char *root_resolve(const char *abs);
void elf_needed(const char *path, struct strv *out, struct strv *runpath);
bool musl_itself(const char *name);

/* symbols.c */
void missing_symbols(const char *path, struct strv *out);
void symbols_forget_links(void);

/* apart.c: Alpine's desktop programs, with their own libraries in /usr/lib/alpine */
const char *lib_folder(const char *path);
int apart(const char *dir, const char *loader);

/* services.c: Layer 2 */
int services_cmd(bool boot);
void services_refresh(void);   /* after a change: start what became listed, stop what is gone */

#endif
