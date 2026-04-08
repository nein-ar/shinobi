#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
		free(list->v[i]);
	free(list->v);
	list->v = 0;
	list->n = 0;
}
