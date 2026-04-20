#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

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
envsetvar(struct Env *env, const char *name, char *val, int simple, enum Origin origin)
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
		return;
	}
	env->v = xrealloc(env->v, (env->n + 1) * sizeof(env->v[0]));
	env->v[env->n].name = xstrdup(name);
	env->v[env->n].val = val;
	env->v[env->n].simple = simple;
	env->v[env->n].origin = origin;
	env->n++;
}
