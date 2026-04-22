#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>

/* shared utility functions */

void *
xmalloc(size_t n)
{
	void *p;

	p = malloc(n ? n : 1);
	if (!p) {
		fprintf(stderr, "out of memory\n");
		exit(1);
	}
	return p;
}

void *
xrealloc(void *p, size_t n)
{
	void *q;

	q = realloc(p, n ? n : 1);
	if (!q) {
		fprintf(stderr, "out of memory\n");
		exit(1);
	}
	return q;
}

char *
xstrndup(const char *s, size_t n)
{
	char *p;

	p = xmalloc(n + 1);
	memcpy(p, s, n);
	p[n] = 0;
	return p;
}

char *
xstrdup(const char *s)
{
	return xstrndup(s, strlen(s));
}

char *
readfile(const char *path)
{
	FILE *fp;
	long n;
	char *buf;

	fp = fopen(path, "rb");
	if (!fp)
		return 0;
	if (fseek(fp, 0, SEEK_END) < 0) {
		fclose(fp);
		return 0;
	}
	n = ftell(fp);
	if (n < 0) {
		fclose(fp);
		return 0;
	}
	if (fseek(fp, 0, SEEK_SET) < 0) {
		fclose(fp);
		return 0;
	}
	buf = xmalloc((size_t)n + 1);
	if (fread(buf, 1, (size_t)n, fp) != (size_t)n) {
		fclose(fp);
		free(buf);
		return 0;
	}
	buf[n] = 0;
	fclose(fp);
	return buf;
}

int
loadmakefile(const char *path, char **path_out, char **src_out)
{
	static const char *const defaults[] = {
	    "GNUmakefile",
	    "makefile",
	    "Makefile",
	    0,
	};
	size_t i;
	char *src;
	char *fullpath;

	src = 0;
	fullpath = 0;
	if (path) {
		fullpath = xstrdup(path);
		src = readfile(fullpath);
	} else {
		for (i = 0; defaults[i]; i++) {
			src = readfile(defaults[i]);
			if (!src)
				continue;
			fullpath = xstrdup(defaults[i]);
			break;
		}
	}
	if (!src)
		return -1;
	*path_out = fullpath;
	*src_out = src;
	return 0;
}

char *
appendassigns(char *src, const struct StrList *assigns)
{
	size_t i, len, extra;
	char *out;

	if (!assigns->n)
		return src;
	len = strlen(src);
	extra = len > 0 && src[len - 1] != '\n' ? 1 : 0;
	for (i = 0; i < assigns->n; i++)
		extra += strlen(assigns->v[i]) + 1;
	out = xmalloc(len + extra + 1);
	memcpy(out, src, len);
	extra = len;
	if (extra > 0 && out[extra - 1] != '\n')
		out[extra++] = '\n';
	for (i = 0; i < assigns->n; i++) {
		size_t n;

		n = strlen(assigns->v[i]);
		memcpy(out + extra, assigns->v[i], n);
		extra += n;
		out[extra++] = '\n';
	}
	out[extra] = 0;
	free(src);
	return out;
}

char *
getcwddup(void)
{
	size_t size;
	char *buf;

	size = 128;
	for (;;) {
		buf = xmalloc(size);
		if (getcwd(buf, size))
			return buf;
		free(buf);
		size *= 2;
	}
}

char *
joinpath(const char *dir, const char *name)
{
	size_t ndir, nname;
	char *out;

	if (!name || !name[0])
		return xstrdup(dir);
	if (name[0] == '/')
		return xstrdup(name);
	ndir = strlen(dir);
	nname = strlen(name);
	out = xmalloc(ndir + 1 + nname + 1);
	memcpy(out, dir, ndir);
	out[ndir] = '/';
	memcpy(out + ndir + 1, name, nname);
	out[ndir + 1 + nname] = 0;
	return out;
}

char *
normpath(const char *path)
{
	size_t i, n, parts_n, outlen;
	int absolute;
	char **parts;
	char *out;

	absolute = path[0] == '/';
	n = strlen(path);
	parts = xmalloc((n + 1) * sizeof(parts[0]));
	parts_n = 0;
	for (i = 0; i < n;) {
		size_t start, len;

		while (path[i] == '/')
			i++;
		start = i;
		while (path[i] && path[i] != '/')
			i++;
		len = i - start;
		if (!len)
			continue;
		if (len == 1 && path[start] == '.')
			continue;
		if (len == 2 && path[start] == '.' && path[start + 1] == '.') {
			if (parts_n > 0 && strcmp(parts[parts_n - 1], "..") != 0) {
				free(parts[--parts_n]);
				continue;
			}
			if (!absolute)
				parts[parts_n++] = xstrndup(path + start, len);
			continue;
		}
		parts[parts_n++] = xstrndup(path + start, len);
	}
	if (absolute && parts_n == 0) {
		free(parts);
		return xstrdup("/");
	}
	if (!absolute && parts_n == 0) {
		free(parts);
		return xstrdup(".");
	}
	outlen = absolute ? 1 : 0;
	for (i = 0; i < parts_n; i++)
		outlen += strlen(parts[i]) + 1;
	out = xmalloc(outlen + 1);
	n = 0;
	if (absolute)
		out[n++] = '/';
	for (i = 0; i < parts_n; i++) {
		size_t len;

		if (n > 0 && out[n - 1] != '/')
			out[n++] = '/';
		len = strlen(parts[i]);
		memcpy(out + n, parts[i], len);
		n += len;
		free(parts[i]);
	}
	out[n] = 0;
	free(parts);
	return out;
}

char *
joinstrs(const struct StrList *list, const char *sep)
{
	size_t i;
	char *s, *next;

	s = xstrdup("");
	for (i = 0; i < list->n; i++) {
		next = s[0] ? cat3(s, sep, list->v[i]) : xstrdup(list->v[i]);
		free(s);
		s = next;
	}
	return s;
}

void
addstr(struct StrList *list, const char *s)
{
	list->v = xrealloc(list->v, (list->n + 1) * sizeof(list->v[0]));
	list->v[list->n++] = xstrdup(s);
}

int
hasword(const struct StrList *list, const char *word)
{
	size_t i;

	for (i = 0; i < list->n; i++) {
		if (strcmp(list->v[i], word) == 0)
			return 1;
	}
	return 0;
}

int
targetownedby(const struct Target *t, const char *owner)
{
	if (!t)
		return 0;
	if (!owner || !owner[0])
		return !t->owner || !t->owner[0];
	return t->owner && strcmp(t->owner, owner) == 0;
}

const struct Target *
defaulttarget(const struct Graph *graph, const char *owner)
{
	const struct Target *all;
	size_t i;

	all = findctarget(graph, "all");
	if (targetownedby(all, owner))
		return all;
	for (i = 0; i < graph->n; i++) {
		if (!targetownedby(&graph->v[i], owner))
			continue;
		if (strcmp(graph->v[i].name, "clean") == 0 || strcmp(graph->v[i].name, "fmt") == 0)
			continue;
		if (graph->v[i].recipes.n > 0 || graph->v[i].prereqs.n > 0 || graph->v[i].order_only.n > 0)
			return &graph->v[i];
	}
	return 0;
}

char *
cat3(const char *a, const char *b, const char *c)
{
	size_t na, nb, nc;
	char *s;

	na = strlen(a);
	nb = strlen(b);
	nc = strlen(c);
	s = xmalloc(na + nb + nc + 1);
	memcpy(s, a, na);
	memcpy(s + na, b, nb);
	memcpy(s + na + nb, c, nc);
	s[na + nb + nc] = 0;
	return s;
}

void
addnode(struct NodeList *list, struct Node node)
{
	list->v = xrealloc(list->v, (list->n + 1) * sizeof(list->v[0]));
	list->v[list->n++] = node;
}

void
addwords(struct StrList *dest, const struct StrList *src)
{
	size_t i;

	for (i = 0; i < src->n; i++) {
		dest->v = xrealloc(dest->v, (dest->n + 1) * sizeof(dest->v[0]));
		dest->v[dest->n++] = xstrdup(src->v[i]);
	}
}

void
addrecipe(struct RecipeList *dest, const char *raw)
{
	struct Recipe *r;
	const char *s;
	size_t n;

	s = raw;
	while (*s == ' ' || *s == '\t')
		s++;
	dest->v = xrealloc(dest->v, (dest->n + 1) * sizeof(dest->v[0]));
	r = &dest->v[dest->n++];
	memset(r, 0, sizeof(*r));
	while (*s == '@' || *s == '+' || *s == '-') {
		if (*s == '@')
			r->silent = 1;
		else if (*s == '+')
			r->recursive = 1;
		else if (*s == '-')
			r->ignore = 1;
		s++;
		while (*s == ' ' || *s == '\t')
			s++;
	}
	n = strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		n--;
	r->body = xstrndup(s, n);
	r->submake = parsesubmake(&r->sm, r->body);
}

void
addrecipes(struct RecipeList *dest, const struct RecipeList *src)
{
	size_t i;

	for (i = 0; i < src->n; i++) {
		dest->v = xrealloc(dest->v, (dest->n + 1) * sizeof(dest->v[0]));
		dest->v[dest->n].body = xstrdup(src->v[i].body);
		dest->v[dest->n].silent = src->v[i].silent;
		dest->v[dest->n].ignore = src->v[i].ignore;
		dest->v[dest->n].recursive = src->v[i].recursive;
		dest->v[dest->n].submake = src->v[i].submake;
		copysubmake(&dest->v[dest->n].sm, &src->v[i].sm);
		dest->n++;
	}
}

static const struct Target *
findtarget0(const struct Graph *graph, const char *name)
{
	size_t i;

	for (i = 0; i < graph->n; i++) {
		if (strcmp(graph->v[i].name, name) == 0)
			return &graph->v[i];
	}
	return 0;
}

struct Target *
findtarget(struct Graph *graph, const char *name)
{
	return (struct Target *)findtarget0(graph, name);
}

const struct Target *
findctarget(const struct Graph *graph, const char *name)
{
	return findtarget0(graph, name);
}

void
freestrs(struct StrList *list)
{
	size_t i;

	if (!list)
		return;
	for (i = 0; i < list->n; i++)
		free(list->v[i]);
	free(list->v);
	list->v = 0;
	list->n = 0;
}

void
freerecipes(struct RecipeList *list)
{
	size_t i;

	if (!list)
		return;
	for (i = 0; i < list->n; i++)
		free(list->v[i].body);
	for (i = 0; i < list->n; i++)
		freesubmake(&list->v[i].sm);
	free(list->v);
	list->v = 0;
	list->n = 0;
}

void
envsetvar(struct Env *env, const char *name, char *val, int simple, enum Origin origin, int exported)
{
	struct Var *v;

	v = findvar(env, name);
	if (v) {
		if ((int)origin < (int)v->origin) {
			free(val);
			return;
		}
		free(v->val);
		v->val = val;
		v->simple = simple;
		v->origin = origin;
		if (exported)
			v->exported = 1;
		return;
	}
	env->v = xrealloc(env->v, (env->n + 1) * sizeof(env->v[0]));
	env->v[env->n].name = xstrdup(name);
	env->v[env->n].val = val;
	env->v[env->n].simple = simple;
	env->v[env->n].origin = origin;
	env->v[env->n].exported = exported;
	env->n++;
}
