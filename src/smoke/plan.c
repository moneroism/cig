/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 moneroism */
/* plan.c - what an add or update needs, worked out from the recipes before anything changes:
 * every package in the order it goes in, a circle or a missing recipe refused with the path
 * that leads to it */
#include <stdlib.h>
#include <string.h>

#include "smoke.h"

struct node {
	char *name, *version, *file;       /* version, file: NULL without a (working) recipe */
	struct strv deps, makedeps;
	enum { NEW, OPEN, DONE } state;
};

static struct node *nodes;
static size_t nnodes;

static void forget(void)
{
	for (size_t i = 0; i < nnodes; i++) {
		free(nodes[i].name); free(nodes[i].version); free(nodes[i].file);
		sv_free(&nodes[i].deps); sv_free(&nodes[i].makedeps);
	}
	free(nodes);
	nodes = NULL;
	nnodes = 0;
}

static struct node *find(const char *name)
{
	for (size_t i = 0; i < nnodes; i++)
		if (!strcmp(nodes[i].name, name))
			return &nodes[i];
	return NULL;
}

/* the recipes of names and of everything they need (makedeps: to compile too), in one
 * cigbuild call (not to compile: with what the pool's signed list says of the prebuilt ones):
 * "<name> <version-rel> <package file> <depends>... | <makedepends>..." or
 * "<name> ?" */
void plan_load(const struct strv *names, bool makedeps)
{
	forget();
	plan_more(names, makedeps);
}

/* the same, next to what is loaded already */
void plan_more(const struct strv *names, bool makedeps)
{
	char **av = xmalloc((names->n + 4) * sizeof(*av)), *out, *save = NULL;
	size_t k = 0;
	if (!names->n) {
		free(av);
		return;
	}
	av[k++] = (char *)CIGBUILD;
	av[k++] = "depends";
	av[k++] = makedeps ? "-m" : "-p";
	for (size_t i = 0; i < names->n; i++)
		av[k++] = names->v[i];
	av[k] = NULL;
	if (!(out = capture(av)))
		die("cigbuild depends failed");
	free(av);
	for (char *l = strtok_r(out, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
		struct strv w = { 0 };
		struct node *n;
		bool build = false;
		sv_words(&w, l);
		if (w.n < 2 || find(w.v[0])) {
			sv_free(&w);
			continue;
		}
		nodes = xrealloc(nodes, (nnodes + 1) * sizeof(*nodes));
		n = &nodes[nnodes++];
		memset(n, 0, sizeof(*n));
		n->name = xstrdup(w.v[0]);
		if (w.n >= 3) {
			n->version = xstrdup(w.v[1]);
			n->file = xasprintf("%s/pkgs/%s", CIG_VAR, w.v[2]);
		}
		for (size_t i = 3; i < w.n; i++) {
			if (!strcmp(w.v[i], "|"))
				build = true;
			else
				sv_push(build ? &n->makedeps : &n->deps, w.v[i]);
		}
		sv_free(&w);
	}
	free(out);
}

const char *plan_version(const char *name)
{
	struct node *n = find(name);
	return n ? n->version : NULL;
}

const char *plan_file(const char *name)
{
	struct node *n = find(name);
	return n ? n->file : NULL;
}

void plan_names(struct strv *out)
{
	for (size_t i = 0; i < nnodes; i++)
		sv_push(out, nodes[i].name);
}

/* what a package itself says it needs, instead of its recipe: the recipe's list may be this
 * machine's (Mesa and wlroots for its GPU), the package is built already */
void plan_needs(const char *name, const struct strv *deps)
{
	struct node *n = find(name);
	if (!n)
		return;
	sv_free(&n->deps);
	for (size_t i = 0; i < deps->n; i++)
		sv_push(&n->deps, deps->v[i]);
}

/* "a -> b -> name", from the first place start is on the way */
static char *path_to(const struct strv *path, const char *start, const char *name)
{
	char *s = NULL;
	for (size_t i = 0; i < path->n; i++) {
		if (!s && start && strcmp(path->v[i], start))
			continue;
		char *t = xasprintf("%s%s -> ", s ? s : "", path->v[i]);
		free(s);
		s = t;
	}
	char *t = xasprintf("%s%s", s ? s : "", name);
	free(s);
	return t;
}

static void visit(const char *name, bool installed_too, bool compile, struct strv *path, struct strv *order)
{
	struct node *n = find(name);
	if (n && n->state == DONE)
		return;
	if (n && n->state == OPEN)
		die("circular dependencies, nothing changed: %s", path_to(path, name, name));
	if (!n || !n->version) {
		if (inv_get(name))   /* installed, its recipe is gone: it stays as it is */
			return;
		die("no recipe for %s, nothing changed: %s", name, path_to(path, NULL, name));
	}
	n->state = OPEN;
	sv_push(path, name);
	for (size_t i = 0; i < n->deps.n; i++)
		if (installed_too || !inv_get(n->deps.v[i]))
			visit(n->deps.v[i], installed_too, compile, path, order);
	/* what compiles it: only when it is going to be compiled, on this system */
	if (compile && !installed_too && !*ROOT && (path->n == 1 || (!inv_get(name) && !is_file(n->file))))
		for (size_t i = 0; i < n->makedeps.n; i++)
			if (!inv_get(n->makedeps.v[i]))
				visit(n->makedeps.v[i], installed_too, compile, path, order);
	/* an update: what compiles it and is installed is updated first, if it can be (only an
	 * order: tools that need each other are no reason to refuse) */
	if (compile && installed_too)
		for (size_t i = 0; i < n->makedeps.n; i++) {
			struct node *m = find(n->makedeps.v[i]);
			if (m && m->state == NEW && inv_get(m->name))
				visit(m->name, installed_too, compile, path, order);
		}
	free(path->v[--path->n]);
	n->state = DONE;
	sv_push(order, name);
}

/* names and what they need, dependencies first; installed packages are not looked into unless
 * installed_too (an update: their recipes change as well). Dies, before anything changed, on a
 * circle or a missing recipe */
void plan_order(const struct strv *names, bool installed_too, bool compile, struct strv *order)
{
	struct strv path = { 0 };
	for (size_t i = 0; i < nnodes; i++)
		nodes[i].state = NEW;
	for (size_t i = 0; i < names->n; i++)
		visit(names->v[i], installed_too, compile, &path, order);
	sv_free(&path);
}

/* is name needed at run time by something in order (not only to compile)? */
bool plan_runtime(const char *top, const char *name)
{
	struct strv seen = { 0 };
	bool found = false;
	sv_push(&seen, top);
	for (size_t i = 0; i < seen.n && !found; i++) {
		struct node *n = find(seen.v[i]);
		for (size_t j = 0; n && j < n->deps.n && !found; j++) {
			found = !strcmp(n->deps.v[j], name);
			if (!sv_has(&seen, n->deps.v[j]))
				sv_push(&seen, n->deps.v[j]);
		}
	}
	sv_free(&seen);
	return found;
}
