#include "internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>

/* shared utility functions */

const char *
shinmode_name(enum ShinMode mode)
{
	switch (mode) {
	case MODE_GNU:
		return "gnu";
	case MODE_POSIX_2024:
		return "posix2024";
	case MODE_POSIX_2008:
		return "posix2008";
	}
	return "gnu";
}

int
shinmode_parse(const char *s, enum ShinMode *out)
{
	if (strcmp(s, "gnu") == 0) {
#if SHIN_WITH_GNU
		*out = MODE_GNU;
		return 0;
#else
		/* gnu support was not compiled in */
		return -1;
#endif
	}
	if (strcmp(s, "posix2024") == 0 || strcmp(s, "posix") == 0) {
		*out = MODE_POSIX_2024;
		return 0;
	}
	if (strcmp(s, "posix2008") == 0) {
		*out = MODE_POSIX_2008;
		return 0;
	}
	return -1;
}

static const char *progname = "shin";
static const char *makename = "shin";

void
set_progname(const char *name)
{
	progname = name;
}

const char *
shinprogname(void)
{
	return progname;
}

/* the value of $(MAKE): the name the program was invoked by. */
void
set_makename(const char *name)
{
	makename = name;
}

const char *
shinmakename(void)
{
	return makename;
}

/* a name with a slash that is not absolute is joined to the working directory now,
 * so a later -C does not change what a sub-make runs. */
char *
absolutename(const char *name)
{
	char *cwd, *out;

	if (!strchr(name, '/') || name[0] == '/')
		return xstrdup(name);
	cwd = getcwddup();
	out = joinpath(cwd, name);
	free(cwd);
	return out;
}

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

/* bump-pointer arena: alloc grows a slab chain, arena_free drops all slabs */

struct ArenaBlock {
	struct ArenaBlock *next;
	size_t cap;
	size_t pos;
	/* data follows in memory */
};

#define ARENA_DEFAULT_BLOCK (64 * 1024)
#define ARENA_ALIGN sizeof(void *)

void
arena_init(struct Arena *a, size_t block_size)
{
	a->head = 0;
	a->block_size = block_size ? block_size : ARENA_DEFAULT_BLOCK;
}

void *
arena_alloc(struct Arena *a, size_t n)
{
	struct ArenaBlock *b;
	size_t aligned;
	char *p;

	aligned = (n + ARENA_ALIGN - 1) & ~(ARENA_ALIGN - 1);
	b = a->head;
	if (!b || b->pos + aligned > b->cap) {
		size_t bsz;

		bsz = aligned > a->block_size ? aligned : a->block_size;
		b = xmalloc(sizeof(*b) + bsz);
		b->cap = bsz;
		b->pos = 0;
		b->next = a->head;
		a->head = b;
	}
	p = (char *)(b + 1) + b->pos;
	b->pos += aligned;
	return p;
}

char *
arena_strndup(struct Arena *a, const char *s, size_t n)
{
	char *p;

	p = arena_alloc(a, n + 1);
	memcpy(p, s, n);
	p[n] = 0;
	return p;
}

char *
arena_strdup(struct Arena *a, const char *s)
{
	return arena_strndup(a, s, strlen(s));
}

void
arena_free(struct Arena *a)
{
	struct ArenaBlock *b, *next;

	for (b = a->head; b; b = next) {
		next = b->next;
		free(b);
	}
	a->head = 0;
}

/* intern table: == is enough to compare, strings live til exit */

#define INTERN_INIT_CAP 512

struct InternEntry {
	const char *s;
	size_t h;
};

static struct InternEntry *intern_table;
static size_t intern_n;
static size_t intern_cap;

struct GraphIndexEnt {
	const char *name;
	size_t idx;
};

struct EnvIndexEnt {
	const char *name;
	size_t idx;
};

static size_t
strhash(const char *s)
{
	/* fnv-1a */
	size_t h = 2166136261u;
	while (*s) {
		h ^= (unsigned char)*s++;
		h *= 16777619u;
	}
	return h;
}

static void
interngrow(void)
{
	size_t i, newcap;
	struct InternEntry *newtbl;

	newcap = intern_cap ? intern_cap * 2 : INTERN_INIT_CAP;
	newtbl = xmalloc(newcap * sizeof(newtbl[0]));
	memset(newtbl, 0, newcap * sizeof(newtbl[0]));
	for (i = 0; i < intern_cap; i++) {
		size_t j;

		if (!intern_table[i].s)
			continue;
		j = intern_table[i].h & (newcap - 1);
		while (newtbl[j].s)
			j = (j + 1) & (newcap - 1);
		newtbl[j] = intern_table[i];
	}
	free(intern_table);
	intern_table = newtbl;
	intern_cap = newcap;
}

const char *
intern(const char *s)
{
	size_t h, i;

	if (!intern_cap || intern_n * 3 >= intern_cap * 2)
		interngrow();
	h = strhash(s);
	i = h & (intern_cap - 1);
	for (;;) {
		if (!intern_table[i].s) {
			intern_table[i].s = xstrdup(s);
			intern_table[i].h = h;
			intern_n++;
			return intern_table[i].s;
		}
		if (intern_table[i].h == h && strcmp(intern_table[i].s, s) == 0)
			return intern_table[i].s;
		i = (i + 1) & (intern_cap - 1);
	}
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

/* the default makefile names, in the order make looks for them */
static const char *const defaults[] = {
    "GNUmakefile",
    "makefile",
    "Makefile",
    0,
};

/* the line that includes the default names as optional includes, for when none of them exists */
const char *
defaultinclude(void)
{
	static char *line;
	size_t i, n;

	if (line)
		return line;
	n = sizeof("-include") + 1;
	for (i = 0; defaults[i]; i++)
		n += strlen(defaults[i]) + 1;
	line = xmalloc(n + 1);
	strcpy(line, "-include");
	for (i = 0; defaults[i]; i++) {
		strcat(line, " ");
		strcat(line, defaults[i]);
	}
	strcat(line, "\n");
	return line;
}

int
loadmakefile(const char *path, char **path_out, char **src_out)
{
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
	if (!src && !path) {
		/* no default makefile: the names are included, so each is remade by a rule that names it, as
		 * make remakes them, and a name that stays missing is not an error */
		fullpath = xstrdup(defaults[0]);
		src = xstrdup(defaultinclude());
	}
	if (!src) {
		free(fullpath);
		return -1;
	}
	*path_out = fullpath;
	*src_out = src;
	return 0;
}

/* whether the MAKEFLAGS value holds one of the letters. its words are option letters, a bare first
 * word being the letters too; a long option or a variable assignment is not, and an option that
 * takes an argument ends the letters of its word. */
int
makeflagsset(struct Env *env, const char *letters)
{
	struct Var *v;
	const char *s, *w;
	size_t n, k;
	int first, found;

	v = findvar(env, "MAKEFLAGS");
	if (!v || !v->val)
		return 0;
	found = 0;
	first = 1;
	for (s = v->val; ; s += n) {
		s += strspn(s, " \t");
		if (!*s)
			break;
		n = strcspn(s, " \t");
		w = s;
		/* a long option, and a variable assignment as the command line gives it, carry no letters */
		if (!(w[0] == '-' && w[1] == '-') && !memchr(w, '=', n) && (w[0] == '-' || first)) {
			for (k = w[0] == '-' ? 1 : 0; k < n; k++) {
				if (strchr(letters, w[k]))
					found = 1;
				if (strchr("CfIjlWoOE", w[k]))
					break;
			}
		}
		first = 0;
	}
	return found;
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
		if (errno != ERANGE) {
			fprintf(stderr, "%s: cannot read the working directory: %s\n", shinprogname(), strerror(errno));
			exit(2);
		}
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
	size_t i, seplen, total, pos;
	char *s;

	if (!list->n)
		return xstrdup("");
	seplen = strlen(sep);
	total = 0;
	for (i = 0; i < list->n; i++)
		total += strlen(list->v[i]);
	total += seplen * (list->n - 1);
	s = xmalloc(total + 1);
	pos = 0;
	for (i = 0; i < list->n; i++) {
		size_t n;

		if (i > 0) {
			memcpy(s + pos, sep, seplen);
			pos += seplen;
		}
		n = strlen(list->v[i]);
		memcpy(s + pos, list->v[i], n);
		pos += n;
	}
	s[pos] = 0;
	return s;
}

void
addstr(struct StrList *list, const char *s)
{
	if (list->n >= list->cap) {
		list->cap = list->cap ? list->cap * 2 : 4;
		list->v = xrealloc(list->v, list->cap * sizeof(list->v[0]));
	}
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
	/* the top is also named by the dot, as when -C ../.. comes back to it from two below, and owns the same targets */
	if (!owner || !owner[0] || strcmp(owner, ".") == 0)
		return !t->owner || !t->owner[0];
	return t->owner && strcmp(t->owner, owner) == 0;
}

int
usesub(const struct Graph *graph, size_t idx)
{
	size_t i;
	int conflict, wanted;

	conflict = wanted = 0;
	for (i = 0; i < graph->nsubs; i++) {
		if (i == idx || strcmp(graph->subs[i].prefix, graph->subs[idx].prefix) != 0)
			continue;
		conflict = 1;
		wanted |= graph->subs[i].wanted;
	}
	if (!conflict)
		return 1;
	if (graph->subs[idx].wanted) {
		for (i = 0; i < idx; i++)
			if (strcmp(graph->subs[i].prefix, graph->subs[idx].prefix) == 0 &&
			    graph->subs[i].wanted)
				return 0;
		return 1;
	}
	if (wanted)
		return 0;
	for (i = 0; i < idx; i++)
		if (strcmp(graph->subs[i].prefix, graph->subs[idx].prefix) == 0)
			return 0;
	return 1;
}

const struct Target *
defaulttarget(const struct Graph *graph, const char *owner)
{
	const char *base;
	size_t i;

	for (i = 0; i < graph->n; i++) {
		if (!targetownedby(&graph->v[i], owner))
			continue;
		base = strrchr(graph->v[i].name, '/');
		base = base ? base + 1 : graph->v[i].name;
		if (base[0] == '.')
			continue;
		/* &: is a grouped target */
		if (strcmp(base, "_PHONY") == 0 || strcmp(base, "&") == 0)
			continue;
		if (graph->v[i].name == intern("clean") || graph->v[i].name == intern("fmt"))
			continue;
		if (graph->v[i].defined || graph->v[i].recipes.n > 0 || graph->v[i].prereqs.n > 0 ||
		    graph->v[i].impprereqs.n > 0 || graph->v[i].order_only.n > 0)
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
	if (list->n >= list->cap) {
		list->cap = list->cap ? list->cap * 2 : 4;
		list->v = xrealloc(list->v, list->cap * sizeof(list->v[0]));
	}
	list->v[list->n++] = node;
}

void
addwords(struct StrList *dest, const struct StrList *src)
{
	size_t i;

	if (dest->n + src->n > dest->cap) {
		dest->cap = dest->n + src->n;
		dest->v = xrealloc(dest->v, dest->cap * sizeof(dest->v[0]));
	}
	for (i = 0; i < src->n; i++)
		dest->v[dest->n++] = xstrdup(src->v[i]);
}

void
adduniqwords(struct StrList *dest, const struct StrList *src)
{
	size_t i;

	for (i = 0; i < src->n; i++) {
		if (hasword(dest, src->v[i]))
			continue;
		addstr(dest, src->v[i]);
	}
}

void
takerecipeprefix(struct Recipe *r, const char *raw, const char **sp)
{
	const char *s = *sp, *start = *sp;
	char *pre;
	size_t n;

	pre = xmalloc(strlen(s) + 1);
	n = 0;
	while (*s == '@' || *s == '+' || *s == '-') {
		if (*s == '@')
			r->silent = 1;
		else if (*s == '+')
			r->recursive = 1;
		else
			r->ignore = 1;
		pre[n++] = *s;
		s++;
		while (*s == ' ' || *s == '\t')
			s++;
	}
	pre[n] = 0;
	/* a prefix written against the recipe prefix is only a flag, one after blanks is script text of a
	 * later .ONESHELL line, so it is kept for that line */
	if (start == raw || n == 0) {
		free(pre);
		pre = xstrdup("");
	}
	r->prefix = pre;
	*sp = s;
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
	if (dest->n >= dest->cap) {
		dest->cap = dest->cap ? dest->cap * 2 : 4;
		dest->v = xrealloc(dest->v, dest->cap * sizeof(dest->v[0]));
	}
	r = &dest->v[dest->n++];
	memset(r, 0, sizeof(*r));
	takerecipeprefix(r, raw, &s);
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

	if (dest->n + src->n > dest->cap) {
		dest->cap = dest->n + src->n;
		dest->v = xrealloc(dest->v, dest->cap * sizeof(dest->v[0]));
	}
	for (i = 0; i < src->n; i++) {
		dest->v[dest->n].body = xstrdup(src->v[i].body);
		dest->v[dest->n].prefix = src->v[i].prefix ? xstrdup(src->v[i].prefix) : 0;
		dest->v[dest->n].where = src->v[i].where ? xstrdup(src->v[i].where) : 0;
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
	const char *iname;
	size_t i;

	iname = intern(name);
	if (!graph->cap_targetindex)
		return 0;
	i = strhash(iname) & (graph->cap_targetindex - 1);
	for (;;) {
		if (!graph->targetindex[i].name)
			return 0;
		if (graph->targetindex[i].name == iname)
			return &graph->v[graph->targetindex[i].idx];
		i = (i + 1) & (graph->cap_targetindex - 1);
	}
}

static void
graphindexgrow(struct Graph *graph)
{
	size_t i, newcap;
	struct GraphIndexEnt *newtab;

	newcap = graph->cap_targetindex ? graph->cap_targetindex * 2 : 16;
	newtab = xmalloc(newcap * sizeof(newtab[0]));
	memset(newtab, 0, newcap * sizeof(newtab[0]));
	for (i = 0; i < graph->cap_targetindex; i++) {
		size_t j;

		if (!graph->targetindex[i].name)
			continue;
		j = strhash(graph->targetindex[i].name) & (newcap - 1);
		while (newtab[j].name)
			j = (j + 1) & (newcap - 1);
		newtab[j] = graph->targetindex[i];
	}
	free(graph->targetindex);
	graph->targetindex = newtab;
	graph->cap_targetindex = newcap;
}

static void
graphindexput(struct Graph *graph, const char *name, size_t idx)
{
	size_t i;

	if (!graph->cap_targetindex || graph->ntargetindex * 3 >= graph->cap_targetindex * 2)
		graphindexgrow(graph);
	i = strhash(name) & (graph->cap_targetindex - 1);
	while (graph->targetindex[i].name)
		i = (i + 1) & (graph->cap_targetindex - 1);
	graph->targetindex[i].name = name;
	graph->targetindex[i].idx = idx;
	graph->ntargetindex++;
}

void
reindexgraph(struct Graph *graph)
{
	size_t i;

	free(graph->targetindex);
	graph->targetindex = 0;
	graph->ntargetindex = 0;
	graph->cap_targetindex = 0;
	for (i = 0; i < graph->n; i++)
		graphindexput(graph, graph->v[i].name, i);
}

static void
envindexgrow(struct Env *env)
{
	size_t i, newcap;
	struct EnvIndexEnt *newtab;

	newcap = env->cap_varindex ? env->cap_varindex * 2 : 16;
	newtab = xmalloc(newcap * sizeof(newtab[0]));
	memset(newtab, 0, newcap * sizeof(newtab[0]));
	for (i = 0; i < env->cap_varindex; i++) {
		size_t j;

		if (!env->varindex[i].name)
			continue;
		j = strhash(env->varindex[i].name) & (newcap - 1);
		while (newtab[j].name)
			j = (j + 1) & (newcap - 1);
		newtab[j] = env->varindex[i];
	}
	free(env->varindex);
	env->varindex = newtab;
	env->cap_varindex = newcap;
}

static void
envindexput(struct Env *env, const char *name, size_t idx)
{
	size_t i;

	if (!env->cap_varindex || env->nvarindex * 3 >= env->cap_varindex * 2)
		envindexgrow(env);
	i = strhash(name) & (env->cap_varindex - 1);
	while (env->varindex[i].name)
		i = (i + 1) & (env->cap_varindex - 1);
	env->varindex[i].name = name;
	env->varindex[i].idx = idx;
	env->nvarindex++;
}

static void
envindexrebuild(struct Env *env)
{
	size_t i;

	free(env->varindex);
	env->varindex = 0;
	env->nvarindex = 0;
	env->cap_varindex = 0;
	for (i = 0; i < env->n; i++)
		envindexput(env, env->v[i].name, i);
}

struct Var *
findvar(struct Env *env, const char *name)
{
	const char *iname;
	size_t i;

	iname = intern(name);
	if (!env->cap_varindex)
		return 0;
	i = strhash(iname) & (env->cap_varindex - 1);
	for (;;) {
		if (!env->varindex[i].name)
			return 0;
		if (env->varindex[i].name == iname)
			return &env->v[env->varindex[i].idx];
		i = (i + 1) & (env->cap_varindex - 1);
	}
}

void
freeenv(struct Env *env)
{
	size_t i;

	for (i = 0; i < env->n; i++) {
		free(env->v[i].val);
		free(env->v[i].privval);
	}
	free(env->v);
	free(env->varindex);
	env->v = 0;
	env->n = 0;
	env->cap = 0;
	env->varindex = 0;
	env->nvarindex = 0;
	env->cap_varindex = 0;
}

static void
copyvarto(struct Env *dst, const struct Var *v)
{
	struct Var *d;

	envsetvar(dst, v->name, xstrdup(v->val), v->simple, v->origin, v->exported);
	d = findvar(dst, v->name);
	d->unexported = v->unexported;
	d->private = v->private;
	d->privsimple = v->privsimple;
	d->privval = v->privval ? xstrdup(v->privval) : 0;
}

void
copyenv(struct Env *dst, const struct Env *src)
{
	size_t i;

	memset(dst, 0, sizeof(*dst));
	for (i = 0; i < src->n; i++)
		copyvarto(dst, &src->v[i]);
}

static int
samevar(const struct Var *a, const struct Var *b)
{
	if (a->name != b->name || strcmp(a->val, b->val) != 0 || a->simple != b->simple ||
	    a->origin != b->origin || a->exported != b->exported || a->unexported != b->unexported ||
	    a->private != b->private || a->privsimple != b->privsimple)
		return 0;
	if (!a->privval || !b->privval)
		return a->privval == b->privval;
	return strcmp(a->privval, b->privval) == 0;
}

/* a target keeps only the variables that differ from the global env, the rest it shares with
 * the graph: a copy of the whole env per prerequisite is what ran out of memory on large trees */
void
envdelta(struct Env *delta, struct Env *global, const struct Env *full)
{
	size_t i;

	memset(delta, 0, sizeof(*delta));
	for (i = 0; i < full->n; i++) {
		const struct Var *v = &full->v[i];
		const struct Var *g = findvar(global, v->name);

		if (g && samevar(g, v))
			continue;
		copyvarto(delta, v);
	}
}

/* the env a target sees: the global env with the delta of the target over it */
void
envmerge(struct Env *dst, const struct Env *global, const struct Env *delta)
{
	size_t i;

	copyenv(dst, global);
	for (i = 0; i < delta->n; i++) {
		const struct Var *v = &delta->v[i];
		struct Var *d = findvar(dst, v->name);

		if (!d) {
			copyvarto(dst, v);
			continue;
		}
		free(d->val);
		free(d->privval);
		d->val = xstrdup(v->val);
		d->simple = v->simple;
		d->origin = v->origin;
		d->exported = v->exported;
		d->unexported = v->unexported;
		d->private = v->private;
		d->privsimple = v->privsimple;
		d->privval = v->privval ? xstrdup(v->privval) : 0;
	}
}

/* what a prerequisite inherits: a private variable reaches it as the value the variable had
 * before the private assignment, and is dropped when there was none */
void
copyinherited(struct Env *dst, const struct Env *src)
{
	size_t i;

	memset(dst, 0, sizeof(*dst));
	for (i = 0; i < src->n; i++) {
		const struct Var *v = &src->v[i];
		struct Var *d;

		if (v->private) {
			if (!v->privval)
				continue;
			envsetvar(dst, v->name, xstrdup(v->privval), v->privsimple, v->origin, v->exported);
		} else {
			envsetvar(dst, v->name, xstrdup(v->val), v->simple, v->origin, v->exported);
		}
		d = findvar(dst, v->name);
		d->unexported = v->unexported;
	}
}

struct Target *
gettarget(struct Graph *graph, const char *name, int *added)
{
	struct Target *t;
	const char *iname;

	t = findtarget(graph, name);
	if (t) {
		if (added)
			*added = 0;
		return t;
	}
	iname = intern(name);
	graph->v = xrealloc(graph->v, (graph->n + 1) * sizeof(graph->v[0]));
	t = &graph->v[graph->n];
	memset(t, 0, sizeof(*t));
	t->name = iname;
	graphindexput(graph, iname, graph->n);
	graph->n++;
	if (added)
		*added = 1;
	return t;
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

const char *
firstprereq(const struct Target *t)
{
	if (t->impprereqs.n > 0)
		return t->impprereqs.v[0];
	if (t->prereqs.n > 0)
		return t->prereqs.v[0];
	return 0;
}

char *
joinallprereqs(const struct Target *t, const char *sep)
{
	struct StrList list;
	char *s;

	memset(&list, 0, sizeof(list));
	addwords(&list, &t->impprereqs);
	addwords(&list, &t->prereqs);
	s = joinstrs(&list, sep);
	freestrs(&list);
	return s;
}

/*
 * the shell has to tell which prerequisites are newer when the recipe
 * runs, so $? becomes a loop in the recipe. a missing target has every
 * prerequisite newer. part is 0 for the words, D or F for their
 * directory or file part, as $(?D) and $(?F) want.
 */
#define NEWERPREREQS_FMT \
	"$(s=; for p in %s; do if [ ! -e \"%s\" ] || [ ! -e \"$p\" ] || [ -n \"$(find \"$p\" -prune -newer \"%s\")\" ]; then s=\"${s:+$s }%s\"; fi; done; printf %%s \"$s\")"

char *
newerprereqs(const char *target, const struct StrList *prereqs, char part)
{
	struct StrList uniq;
	char *words, *word, *out;
	int n;

	if (!target || !prereqs->n)
		return xstrdup("");
	memset(&uniq, 0, sizeof(uniq));
	adduniqwords(&uniq, prereqs);
	words = joinstrs(&uniq, " ");
	freestrs(&uniq);
	switch (part) {
	case 'D':
		word = "\"$(dirname \"$p\")\"";
		break;
	case 'F':
		word = "\"$(basename \"$p\")\"";
		break;
	default:
		word = "\"$p\"";
	}
	n = snprintf(NULL, 0, NEWERPREREQS_FMT, words, target, target, word);
	out = xmalloc((size_t)n + 1);
	snprintf(out, (size_t)n + 1, NEWERPREREQS_FMT, words, target, target, word);
	free(words);
	return out;
}

size_t
totalprereqs(const struct Target *t)
{
	return t->prereqs.n + t->impprereqs.n;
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
	list->cap = 0;
}

void
freerecipes(struct RecipeList *list)
{
	size_t i;

	if (!list)
		return;
	for (i = 0; i < list->n; i++) {
		free(list->v[i].body);
		free(list->v[i].prefix);
		free(list->v[i].where);
	}
	for (i = 0; i < list->n; i++)
		freesubmake(&list->v[i].sm);
	free(list->v);
	list->v = 0;
	list->n = 0;
	list->cap = 0;
}

void
envsetvar(struct Env *env, const char *name, char *val, int simple, enum Origin origin, int exported)
{
	struct Var *v;
	const char *iname;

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
	if (env->n >= env->cap) {
		env->cap = env->cap ? env->cap * 2 : 4;
		env->v = xrealloc(env->v, env->cap * sizeof(env->v[0]));
	}
	iname = intern(name);
	env->v[env->n].name = iname;
	env->v[env->n].val = val;
	env->v[env->n].simple = simple;
	env->v[env->n].origin = origin;
	env->v[env->n].exported = exported;
	env->v[env->n].unexported = 0;
	env->v[env->n].busy = 0;
	env->v[env->n].private = 0;
	env->v[env->n].privval = 0;
	env->v[env->n].privsimple = 0;
	envindexput(env, iname, env->n);
	env->n++;
}

/* foreach puts a loop variable into Env and then removes it
 * we need deletion so we keep the hash table index in sync with the v array */
void
envdelvar(struct Env *env, const char *name)
{
	const char *iname;
	size_t i;

	iname = intern(name);
	for (i = 0; i < env->n; i++) {
		if (env->v[i].name != iname)
			continue;
		free(env->v[i].val);
		free(env->v[i].privval);
		memmove(&env->v[i], &env->v[i + 1], (env->n - i - 1) * sizeof(env->v[0]));
		env->n--;
		envindexrebuild(env);
		return;
	}
}

/* .VARIABLES is computed, not stored: the names are read at each expansion, so a variable made by
 * $(eval) or undefine shows at once */
char *
envvarnames(const struct Env *env)
{
	size_t i, n, len;
	char *out;

	len = 0;
	for (i = 0; i < env->n; i++)
		len += strlen(env->v[i].name) + 1;
	out = xmalloc(len + 1);
	n = 0;
	for (i = 0; i < env->n; i++) {
		size_t k;

		if (i)
			out[n++] = ' ';
		k = strlen(env->v[i].name);
		memcpy(out + n, env->v[i].name, k);
		n += k;
	}
	out[n] = 0;
	return out;
}

void
warnlikemake(const char *path, int line, const char *msg)
{
	fprintf(stderr, "%s:%d: warning: %s\n", path, line, msg);
}

void
dielikemake(const char *path, int line, const char *msg, const char *detail)
{
	if (path)
		fprintf(stderr, "%s:%d: *** %s%s%s.  Stop.\n",
		        path, line,
		        msg,
		        detail ? ": " : "",
		        detail ? detail : "");
	else
		fprintf(stderr, "%s: *** %s%s%s.  Stop.\n",
		        progname,
		        msg,
		        detail ? " " : "",
		        detail ? detail : "");
}
