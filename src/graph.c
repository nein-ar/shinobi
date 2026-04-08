#include "shinobi.h"
#include "internal.h"

#include <stdlib.h>
#include <string.h>

/* graph builder */

static struct Target *
findtarget(struct Graph *graph, const char *name)
{
	size_t i;

	for (i = 0; i < graph->n; i++) {
		if (strcmp(graph->v[i].name, name) == 0)
			return &graph->v[i];
	}
	return 0;
}

static void
addwords(struct StrList *dest, const struct StrList *src)
{
	size_t i;

	for (i = 0; i < src->n; i++) {
		dest->v = xrealloc(dest->v, (dest->n + 1) * sizeof(dest->v[0]));
		dest->v[dest->n++] = xstrdup(src->v[i]);
	}
}

static void
addrecipes(struct RecipeList *dest, const struct RecipeList *src)
{
	size_t i;

	for (i = 0; i < src->n; i++) {
		dest->v = xrealloc(dest->v, (dest->n + 1) * sizeof(dest->v[0]));
		dest->v[dest->n++] = xstrdup(src->v[i]);
	}
}

static void
addrule(struct Graph *graph, const char *name, const struct RuleNode *rule)
{
	size_t i;
	struct Target *t;

	t = findtarget(graph, name);
	if (!t) {
		graph->v = xrealloc(graph->v, (graph->n + 1) * sizeof(graph->v[0]));
		t = &graph->v[graph->n++];
		memset(t, 0, sizeof(*t));
		t->name = xstrdup(name);
	}
	addwords(&t->prereqs, &rule->prereqs);
	addwords(&t->order_only, &rule->order_only);
	addrecipes(&t->recipes, &rule->recipes);

	for (i = 0; i < rule->prereqs.n; i++) {
		if (strchr(rule->prereqs.v[i], '%'))
			continue;
		if (!findtarget(graph, rule->prereqs.v[i])) {
			graph->v = xrealloc(graph->v, (graph->n + 1) * sizeof(graph->v[0]));
			t = &graph->v[graph->n++];
			memset(t, 0, sizeof(*t));
			t->name = xstrdup(rule->prereqs.v[i]);
		}
	}
}

struct Pattern {
	char *target;
	struct StrList prereqs;
	struct StrList order_only;
	struct RecipeList recipes;
};

struct GraphState {
	struct Graph *graph;
	struct Pattern *pats;
	size_t npats;
};

static void
addpats(struct GraphState *gs, const struct RuleNode *rule)
{
	size_t i;

	for (i = 0; i < rule->targets.n; i++) {
		if (strchr(rule->targets.v[i], '%')) {
			gs->pats = xrealloc(gs->pats, (gs->npats + 1) * sizeof(gs->pats[0]));
			struct Pattern *p = &gs->pats[gs->npats++];
			memset(p, 0, sizeof(*p));
			p->target = xstrdup(rule->targets.v[i]);
			addwords(&p->prereqs, &rule->prereqs);
			addwords(&p->order_only, &rule->order_only);
			addrecipes(&p->recipes, &rule->recipes);
		} else {
			addrule(gs->graph, rule->targets.v[i], rule);
		}
	}
}

static char *
matchpat(const char *pat, const char *name)
{
	const char *p;
	size_t pre, suf, n, plen;

	p = strchr(pat, '%');
	if (!p)
		return 0;
	pre = (size_t)(p - pat);
	suf = strlen(p + 1);
	n = strlen(name);
	plen = strlen(pat);

	if (n < plen - 1)
		return 0;
	if (memcmp(pat, name, pre) != 0)
		return 0;
	if (memcmp(p + 1, name + n - suf, suf) != 0)
		return 0;
	return xstrndup(name + pre, n - pre - suf);
}

static char *
applystem(const char *s, const char *stem)
{
	const char *p;
	size_t pre, suf, stemlen, slen;
	char *out;

	p = strchr(s, '%');
	if (!p)
		return xstrdup(s);
	pre = (size_t)(p - s);
	slen = strlen(s);
	suf = slen - pre - 1;
	stemlen = strlen(stem);
	out = xmalloc(pre + stemlen + suf + 1);
	memcpy(out, s, pre);
	memcpy(out + pre, stem, stemlen);
	memcpy(out + pre + stemlen, p + 1, suf);
	out[pre + stemlen + suf] = 0;
	return out;
}

static char *
joinprereqs(const struct Target *t)
{
	size_t k;
	char *joined, *next;

	joined = xstrdup("");
	for (k = 0; k < t->prereqs.n; k++) {
		next = joined[0] ? cat3(joined, " ", t->prereqs.v[k]) : xstrdup(t->prereqs.v[k]);
		free(joined);
		joined = next;
	}
	return joined;
}

/*
 * expand gnu make automatic variables 
 *   $@  target
 *   $<  first prereq
 *   $^  all prereqs 
 *   $+  all prereqs
 *   $?  all prereqs, let ninja decide 
 *   $*  stem 
 *   $$  literal $
 */
static char *
expandauto(const char *s, const struct Target *t, const char *stem)
{
	size_t i, n, cap, len;
	char *out;

	n = strlen(s);
	cap = n + 1;
	len = 0;
	out = xmalloc(cap);
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && i + 1 < n) {
			const char *val;
			int mustfree;

			val = 0;
			mustfree = 0;

			if (s[i + 1] == '$') {
				if (len + 3 > cap) {
					cap = len + 3 + (n - i);
					out = xrealloc(out, cap);
				}
				out[len++] = '$';
				out[len++] = '$';
				i++;
				continue;
			}
			if (s[i + 1] == '@') {
				val = t->name;
			} else if (s[i + 1] == '<') {
				if (t->prereqs.n > 0)
					val = t->prereqs.v[0];
				else
					val = "";
			} else if (s[i + 1] == '^' || s[i + 1] == '+' || s[i + 1] == '?') {
				val = joinprereqs(t);
				mustfree = 1;
			} else if (s[i + 1] == '*') {
				val = stem ? stem : "";
			}

			if (val) {
				size_t vlen = strlen(val);
				if (len + vlen + 1 > cap) {
					cap = len + vlen + (n - i) + 1;
					out = xrealloc(out, cap);
				}
				memcpy(out + len, val, vlen);
				len += vlen;
				if (mustfree)
					free((char *)val);
				i++;
				continue;
			}
		}
		if (len + 2 > cap) {
			cap *= 2;
			out = xrealloc(out, cap);
		}
		out[len++] = s[i];
	}
	out[len] = 0;
	return out;
}

static void
instantiate(struct Target *t, struct Pattern *p, const char *stem)
{
	size_t i;

	for (i = 0; i < p->prereqs.n; i++) {
		char *s = applystem(p->prereqs.v[i], stem);
		t->prereqs.v = xrealloc(t->prereqs.v, (t->prereqs.n + 1) * sizeof(t->prereqs.v[0]));
		t->prereqs.v[t->prereqs.n++] = s;
	}
	for (i = 0; i < p->order_only.n; i++) {
		char *s = applystem(p->order_only.v[i], stem);
		t->order_only.v = xrealloc(t->order_only.v, (t->order_only.n + 1) * sizeof(t->order_only.v[0]));
		t->order_only.v[t->order_only.n++] = s;
	}
	for (i = 0; i < p->recipes.n; i++) {
		char *s = applystem(p->recipes.v[i], stem);
		char *exp = expandauto(s, t, stem);
		free(s);
		t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
		t->recipes.v[t->recipes.n++] = exp;
	}
}

int
buildgraph(const struct Ast *ast, struct Graph *graph)
{
	size_t i, j, start;
	struct GraphState gs;

	memset(graph, 0, sizeof(*graph));
	memset(&gs, 0, sizeof(gs));
	gs.graph = graph;

	for (i = 0; i < ast->n; i++) {
		if (ast->v[i].kind == NODE_RULE)
			addpats(&gs, &ast->v[i].data.rule);
	}

	start = 0;
	while (start < graph->n) {
		size_t current_n = graph->n;
		for (i = start; i < current_n; i++) {
			struct Target *t = &graph->v[i];
			if (t->recipes.n == 0) {
				for (j = 0; j < gs.npats; j++) {
					char *stem = matchpat(gs.pats[j].target, t->name);
					if (stem) {
						instantiate(t, &gs.pats[j], stem);
						free(stem);
						break;
					}
				}
			}
			for (j = 0; j < t->prereqs.n; j++) {
				if (!findtarget(graph, t->prereqs.v[j])) {
					graph->v = xrealloc(graph->v, (graph->n + 1) * sizeof(graph->v[0]));
					struct Target *nt = &graph->v[graph->n++];
					memset(nt, 0, sizeof(*nt));
					nt->name = xstrdup(t->prereqs.v[j]);
				}
			}
		}
		start = current_n;
	}

	for (i = 0; i < graph->n; i++) {
		struct Target *t = &graph->v[i];
		size_t k;

		for (k = 0; k < t->recipes.n; k++) {
			char *exp = expandauto(t->recipes.v[k], t, 0);
			free(t->recipes.v[k]);
			t->recipes.v[k] = exp;
		}
	}

	for (i = 0; i < gs.npats; i++) {
		free(gs.pats[i].target);
		freestrs(&gs.pats[i].prereqs);
		freestrs(&gs.pats[i].order_only);
		freerecipes(&gs.pats[i].recipes);
	}
	free(gs.pats);

	return 0;
}

void
freegraph(struct Graph *graph)
{
	size_t i;

	if (!graph)
		return;
	for (i = 0; i < graph->n; i++) {
		free(graph->v[i].name);
		freestrs(&graph->v[i].prereqs);
		freestrs(&graph->v[i].order_only);
		freerecipes(&graph->v[i].recipes);
	}
	free(graph->v);
	graph->v = 0;
	graph->n = 0;
}
