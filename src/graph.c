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

struct Pattern {
	char *target;
	struct StrList prereqs;
	struct StrList order_only;
	struct RecipeList recipes;
};

struct Suffix {
	char *from;
	char *to;
	struct RecipeList recipes;
};

struct TAssign {
	struct StrList targets;
	char *lhs;
	char *rhs;
	enum AssignOp op;
};

struct GraphState {
	struct Graph *graph;
	struct Env env;
	const struct RuleNode **rules;
	size_t nrules;
	struct Pattern *pats;
	size_t npats;
	struct Suffix *sufs;
	size_t nsufs;
	struct TAssign *tas;
	size_t ntas;
};

static void
collectrule(struct GraphState *gs, const struct RuleNode *rule)
{
	gs->rules = xrealloc(gs->rules, (gs->nrules + 1) * sizeof(gs->rules[0]));
	gs->rules[gs->nrules++] = rule;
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

static int
matchsuf(const char *suf, const char *name, char **stem)
{
	size_t nsuf, nname;

	nsuf = strlen(suf);
	nname = strlen(name);
	if (nname < nsuf || strcmp(name + nname - nsuf, suf) != 0)
		return 0;
	*stem = xstrndup(name, nname - nsuf);
	return 1;
}

static int
targetmatches(const char *pat, const char *name)
{
	char *stem;

	if (!strchr(pat, '%'))
		return strcmp(pat, name) == 0;
	stem = matchpat(pat, name);
	if (!stem)
		return 0;
	free(stem);
	return 1;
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

static int
issuffix(const char *s, char **from, char **to)
{
	const char *mid;

	if (!s || s[0] != '.')
		return 0;
	mid = strchr(s + 1, '.');
	if (!mid || mid == s + 1 || !mid[1] || strchr(mid + 1, '.'))
		return 0;
	*from = xstrndup(s, (size_t)(mid - s));
	*to = xstrdup(mid);
	return 1;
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

static char *
expandstem(const char *s, const char *stem)
{
	size_t i, n, cap, len;
	char *out;

	n = strlen(s);
	cap = n + 1;
	len = 0;
	out = xmalloc(cap);
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && i + 1 < n && s[i + 1] == '*') {
			size_t slen;

			slen = stem ? strlen(stem) : 0;
			if (len + slen + 1 > cap) {
				cap = len + slen + (n - i) + 1;
				out = xrealloc(out, cap);
			}
			if (slen) {
				memcpy(out + len, stem, slen);
				len += slen;
			}
			i++;
			continue;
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
addexprecipes(struct RecipeList *dest, const struct RecipeList *src, struct Env *env)
{
	size_t i;

	for (i = 0; i < src->n; i++) {
		char *exp;

		exp = expandstr(env, src->v[i]);
		if (!exp[0]) {
			free(exp);
			continue;
		}
		dest->v = xrealloc(dest->v, (dest->n + 1) * sizeof(dest->v[0]));
		dest->v[dest->n++] = exp;
	}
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
/* we apply target assignments from the graphstate (gs.tas) to those specific
 * targets, for some target like
 *
 * binary : LDFLAGS += -static
 */
static void
applytassigns(struct GraphState *gs, struct Env *env, const char *name)
{
	size_t i, j;

	for (i = 0; i < gs->ntas; i++) {
		struct AssignNode in;

		for (j = 0; j < gs->tas[i].targets.n; j++) {
			if (!targetmatches(gs->tas[i].targets.v[j], name))
				continue;
			memset(&in, 0, sizeof(in));
			in.lhs = gs->tas[i].lhs;
			in.rhs = gs->tas[i].rhs;
			in.op = gs->tas[i].op;
			evalassign(env, &in);
		}
	}
}

static void
targetenv(struct GraphState *gs, struct Env *env, const char *name)
{
	copyenv(env, &gs->env);
	applytassigns(gs, env, name);
}

static void
addrule(struct GraphState *gs, const char *name, const struct RuleNode *rule)
{
	size_t i;
	struct Target *t;
	struct Env env;

	t = findtarget(gs->graph, name);
	if (!t) {
		gs->graph->v = xrealloc(gs->graph->v, (gs->graph->n + 1) * sizeof(gs->graph->v[0]));
		t = &gs->graph->v[gs->graph->n++];
		memset(t, 0, sizeof(*t));
		t->name = xstrdup(name);
	}
	addwords(&t->prereqs, &rule->prereqs);
	addwords(&t->order_only, &rule->order_only);
	targetenv(gs, &env, name);
	addexprecipes(&t->recipes, &rule->recipes, &env);
	freeenv(&env);

	for (i = 0; i < rule->prereqs.n; i++) {
		if (strchr(rule->prereqs.v[i], '%'))
			continue;
		if (!findtarget(gs->graph, rule->prereqs.v[i])) {
			gs->graph->v = xrealloc(gs->graph->v, (gs->graph->n + 1) * sizeof(gs->graph->v[0]));
			t = &gs->graph->v[gs->graph->n++];
			memset(t, 0, sizeof(*t));
			t->name = xstrdup(rule->prereqs.v[i]);
		}
	}
}
/* if the target is a pattern rule, store it in the graphstate
 * instead of making a target immediately */
static void
addpattern(struct GraphState *gs, const struct RuleNode *rule)
{
	size_t i;

	for (i = 0; i < rule->targets.n; i++) {
		if (strchr(rule->targets.v[i], '%')) {
			struct Pattern *p;

			gs->pats = xrealloc(gs->pats, (gs->npats + 1) * sizeof(gs->pats[0]));
			p = &gs->pats[gs->npats++];
			memset(p, 0, sizeof(*p));
			p->target = xstrdup(rule->targets.v[i]);
			addwords(&p->prereqs, &rule->prereqs);
			addwords(&p->order_only, &rule->order_only);
			addrecipes(&p->recipes, &rule->recipes);
		} else {
			addrule(gs, rule->targets.v[i], rule);
		}
	}
}

static void
addsuffix(struct GraphState *gs, const struct RuleNode *rule)
{
	char *from, *to;
	struct Suffix *sr;

	if (rule->targets.n != 1 || rule->prereqs.n != 0 || rule->order_only.n != 0) {
		addpattern(gs, rule);
		return;
	}
	if (!issuffix(rule->targets.v[0], &from, &to)) {
		addpattern(gs, rule);
		return;
	}
	gs->sufs = xrealloc(gs->sufs, (gs->nsufs + 1) * sizeof(gs->sufs[0]));
	sr = &gs->sufs[gs->nsufs++];
	memset(sr, 0, sizeof(*sr));
	sr->from = from;
	sr->to = to;
	addrecipes(&sr->recipes, &rule->recipes);
}

static void
addtassign(struct GraphState *gs, const struct AssignNode *assign)
{
	struct TAssign *ta;

	gs->tas = xrealloc(gs->tas, (gs->ntas + 1) * sizeof(gs->tas[0]));
	ta = &gs->tas[gs->ntas++];
	memset(ta, 0, sizeof(*ta));
	addwords(&ta->targets, &assign->targets);
	ta->lhs = xstrdup(assign->lhs);
	ta->rhs = xstrdup(assign->rhs);
	ta->op = assign->op;
}

static void
instantiate(struct GraphState *gs, struct Target *t, struct Pattern *p, const char *stem)
{
	size_t i;
	struct Env env;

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
	targetenv(gs, &env, t->name);
	for (i = 0; i < p->recipes.n; i++) {
		char *s, *vars, *exp;

		s = applystem(p->recipes.v[i], stem);
		vars = expandstr(&env, s);
		exp = expandstem(vars, stem);
		free(vars);
		free(s);
		if (!exp[0]) {
			free(exp);
			continue;
		}
		t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
		t->recipes.v[t->recipes.n++] = exp;
	}
	freeenv(&env);
}

static int
instantiatesuffix(struct GraphState *gs, struct Target *t)
{
	size_t i, k;

	for (i = 0; i < gs->nsufs; i++) {
		char *stem, *src;
		struct Env env;

		if (!matchsuf(gs->sufs[i].to, t->name, &stem))
			continue;
		src = cat3(stem, "", gs->sufs[i].from);
		t->prereqs.v = xrealloc(t->prereqs.v, (t->prereqs.n + 1) * sizeof(t->prereqs.v[0]));
		t->prereqs.v[t->prereqs.n++] = src;
		targetenv(gs, &env, t->name);
		for (k = 0; k < gs->sufs[i].recipes.n; k++) {
			char *vars, *exp;

			vars = expandstr(&env, gs->sufs[i].recipes.v[k]);
			exp = expandauto(vars, t, stem);
			free(vars);
			if (!exp[0]) {
				free(exp);
				continue;
			}
			t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
			t->recipes.v[t->recipes.n++] = exp;
		}
		freeenv(&env);
		free(stem);
		return 1;
	}
	return 0;
}

int
buildgraph(const struct Ast *ast, struct Graph *graph)
{
	size_t i, j, start;
	struct GraphState gs;

	memset(graph, 0, sizeof(*graph));
	memset(&gs, 0, sizeof(gs));
	gs.graph = graph;
	seedenv(&gs.env);

	for (i = 0; i < ast->n; i++) {
		if (ast->v[i].kind == NODE_ASSIGN) {
			if (ast->v[i].data.assign.tspec)
				addtassign(&gs, &ast->v[i].data.assign);
			else
				evalassign(&gs.env, &ast->v[i].data.assign);
		} else if (ast->v[i].kind == NODE_RULE) {
			collectrule(&gs, &ast->v[i].data.rule);
		}
	}

	for (i = 0; i < gs.nrules; i++)
		addsuffix(&gs, gs.rules[i]);

	start = 0;
	while (start < graph->n) {
		size_t current_n = graph->n;
		for (i = start; i < current_n; i++) {
			struct Target *t = &graph->v[i];
			if (t->recipes.n == 0) {
				for (j = 0; j < gs.npats; j++) {
					char *stem = matchpat(gs.pats[j].target, t->name);
					if (stem) {
						instantiate(&gs, t, &gs.pats[j], stem);
						free(stem);
						break;
					}
				}
				if (t->recipes.n == 0)
					instantiatesuffix(&gs, t);
			}
			for (j = 0; j < t->prereqs.n; j++) {
				if (!findtarget(graph, t->prereqs.v[j])) {
					struct Target *nt;

					graph->v = xrealloc(graph->v, (graph->n + 1) * sizeof(graph->v[0]));
					nt = &graph->v[graph->n++];
					memset(nt, 0, sizeof(*nt));
					nt->name = xstrdup(t->prereqs.v[j]);
				}
			}
		}
		start = current_n;
	}

	for (i = 0; i < gs.npats; i++) {
		free(gs.pats[i].target);
		freestrs(&gs.pats[i].prereqs);
		freestrs(&gs.pats[i].order_only);
		freerecipes(&gs.pats[i].recipes);
	}
	for (i = 0; i < gs.nsufs; i++) {
		free(gs.sufs[i].from);
		free(gs.sufs[i].to);
		freerecipes(&gs.sufs[i].recipes);
	}
	for (i = 0; i < gs.ntas; i++) {
		freestrs(&gs.tas[i].targets);
		free(gs.tas[i].lhs);
		free(gs.tas[i].rhs);
	}
	free(gs.tas);
	free(gs.pats);
	free(gs.sufs);
	free(gs.rules);
	freeenv(&gs.env);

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
