#include "shinobi.h"
#include "internal.h"
#include "posix.h"
#include "gnu/pattern.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* graph builder */

struct TAssign {
	struct StrList targets;
	char *lhs;
	char *rhs;
	enum AssignOp op;
};

struct GraphState {
	struct Graph *graph;
	struct Env env;
	const struct RuleNode *rules;
	size_t nrules;
	struct PatRules patterns;
	struct SufRules sufs;
	struct TAssign *tas;
	size_t ntas;
	int saw_suffixes;
};

static int
isonesuffix(const char *s, char **from)
{
	if (!s || s[0] != '.')
		return 0;
	if (!s[1] || strchr(s + 1, '.'))
		return 0;
	*from = xstrdup(s);
	return 1;
}

static int
istwosuffix(const char *s, char **from, char **to)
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

static void
seedsufs(struct SufRules *rules, const struct RuleNode *rule)
{
	char *from, *to;

	if (rule->targets.n != 1 || rule->prereqs.n != 0 || rule->order_only.n != 0)
		return;
	if (isonesuffix(rule->targets.v[0], &from)) {
		struct StrList list;

		memset(&list, 0, sizeof(list));
		list.v = &from;
		list.n = 1;
		addsufs(&rules->active, &list);
		free(from);
		return;
	}
	if (!istwosuffix(rule->targets.v[0], &from, &to))
		return;
	{
		char *tmp[2];
		struct StrList list;

		tmp[0] = from;
		tmp[1] = to;
		memset(&list, 0, sizeof(list));
		list.v = tmp;
		list.n = 2;
		addsufs(&rules->active, &list);
	}
	free(from);
	free(to);
}

static int
targetmatches(const char *pat, const char *name)
{
	if (!ispat(pat))
		return strcmp(pat, name) == 0;
	return patmatches(pat, name);
}

static void
addexprecipes(struct RecipeList *dest, const struct RecipeList *src, struct EvalCtx *ctx)
{
	size_t i;

	for (i = 0; i < src->n; i++) {
		char *exp;

		exp = expandstr(ctx, src->v[i].body);
		if (!exp[0]) {
			free(exp);
			continue;
		}
		dest->v = xrealloc(dest->v, (dest->n + 1) * sizeof(dest->v[0]));
		dest->v[dest->n].body = exp;
		dest->v[dest->n].silent = src->v[i].silent;
		dest->v[dest->n].ignore = src->v[i].ignore;
		dest->v[dest->n].recursive = src->v[i].recursive;
		dest->v[dest->n].submake = src->v[i].submake;
		copysubmake(&dest->v[dest->n].sm, &src->v[i].sm);
		dest->n++;
	}
}

static int
hasword(const struct StrList *list, const char *word)
{
	size_t i;

	for (i = 0; i < list->n; i++) {
		if (strcmp(list->v[i], word) == 0)
			return 1;
	}
	return 0;
}

static void
marksubmake(struct Graph *graph, const char *tname)
{
	const char *name = "SubMake";
	struct Target *t;

	if (!findtarget(graph, name)) {
		graph->v = xrealloc(graph->v, (graph->n + 1) * sizeof(graph->v[0]));
		memset(&graph->v[graph->n], 0, sizeof(graph->v[graph->n]));
		graph->v[graph->n].name = xstrdup(name);
		graph->n++;
	}
	t = tname ? findtarget(graph, tname) : 0;
	if (t && !hasword(&t->order_only, name)) {
		t->order_only.v = xrealloc(t->order_only.v, (t->order_only.n + 1) * sizeof(t->order_only.v[0]));
		t->order_only.v[t->order_only.n++] = xstrdup(name);
	}
}

/* we apply target assignments from the graphstate (gs.tas) to those specific
 * targets, for some target like
 *
 * binary : LDFLAGS += -static
 */
static void
applytassigns(struct GraphState *gs, struct EvalCtx *ctx, const char *name)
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
			evalassign(ctx, &in);
		}
	}
}

static void
targetenv(struct GraphState *gs, struct EvalCtx *ctx, const char *name)
{
	copyenv(ctx->env, &gs->env);
	applytassigns(gs, ctx, name);
}

/* add an explicit target rule to the graph, and add all
 * non-pattern prereqs also as placeholder nodes. later
 * we discorver how to build them if they need to be built */
static void
addrule(struct GraphState *gs, const char *name, const struct RuleNode *rule)
{
	size_t i;
	struct Target *t;
	struct Env env;
	struct EvalCtx ctx;

	memset(&ctx, 0, sizeof(ctx));
	ctx.env = &env;

	t = findtarget(gs->graph, name);
	if (!t) {
		gs->graph->v = xrealloc(gs->graph->v, (gs->graph->n + 1) * sizeof(gs->graph->v[0]));
		t = &gs->graph->v[gs->graph->n++];
		memset(t, 0, sizeof(*t));
		t->name = xstrdup(name);
		t->dcolon = rule->dcolon;
	} else if (t->defined && t->dcolon != rule->dcolon) {
		fprintf(stderr, "target file `%s' has both : and :: entries, i can't handle that!\n", name);
		exit(1);
	}
	t->defined = 1;
	t->dcolon = rule->dcolon;
	addwords(&t->prereqs, &rule->prereqs);
	addwords(&t->order_only, &rule->order_only);
	targetenv(gs, &ctx, name);
	addexprecipes(&t->recipes, &rule->recipes, &ctx);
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

/*generate the graph from the evaluated rule set
 * get the env and target specific assignments,
 * then expand placeholder targets until all prereqs
 * we can find are in the graph. */
int
buildgraph(const struct RuleSet *ruleset, struct Graph *graph)
{
	size_t i, j, start;
	struct GraphState gs;
	struct EvalCtx ctx;

	memset(graph, 0, sizeof(*graph));
	memset(&gs, 0, sizeof(gs));
	memset(&ctx, 0, sizeof(ctx));
	gs.graph = graph;
	seedenv(&gs.env);
	gs.rules = ruleset->rules;
	gs.nrules = ruleset->nrules;
	ctx.env = &gs.env;
	imprules(&gs.sufs);

	for (i = 0; i < ruleset->nvars; i++)
		evalassign(&ctx, &ruleset->vars[i]);

	for (i = 0; i < ruleset->ntvars; i++)
		addtassign(&gs, &ruleset->tvars[i]);

	for (i = 0; i < gs.nrules; i++) {
		if (!issufrule(&gs.rules[i]))
			continue;
		gs.saw_suffixes = 1;
		if (gs.rules[i].prereqs.n == 0)
			clearsufs(&gs.sufs.active);
		else
			addsufs(&gs.sufs.active, &gs.rules[i].prereqs);
	}

	if (!gs.saw_suffixes) {
		for (i = 0; i < gs.nrules; i++)
			seedsufs(&gs.sufs, &gs.rules[i]);
	}

	for (i = 0; i < gs.nrules; i++) {
		size_t k;

		if (collectsufrule(&gs.sufs, &gs.rules[i]))
			continue;
		collectpat(&gs.patterns, &gs.rules[i]);
		for (k = 0; k < gs.rules[i].targets.n; k++) {
			if (!ispat(gs.rules[i].targets.v[k]))
				addrule(&gs, gs.rules[i].targets.v[k], &gs.rules[i]);
		}
	}

	start = 0;
	while (start < graph->n) {
		size_t current_n = graph->n;
		for (i = start; i < current_n; i++) {
			struct Target *t = &graph->v[i];
			size_t nprereqs;
			/* for targets with no recipe, try a pattern rule or
			 * suffix rule. existing prereqs dont block this,
			 * the rule may still supply the recipe */
			if (t->recipes.n == 0) {
				int matched;
				struct Env env;
				struct EvalCtx targetctx;

				memset(&targetctx, 0, sizeof(targetctx));
				targetctx.env = &env;
				targetenv(&gs, &targetctx, t->name);
				instpatrule(&gs.patterns, graph, t, &targetctx);
				matched = t->recipes.n > 0;
				if (!matched) {
					instsufrule(&gs.sufs, graph, t, &targetctx);
				}
				freeenv(&env);
				if (targetctx.errors)
					ctx.errors += targetctx.errors;
			}
			nprereqs = t->prereqs.n;
			for (j = 0; j < nprereqs; j++) {
				const char *prereq = t->prereqs.v[j];

				if (!findtarget(graph, prereq)) {
					struct Target *nt;

					graph->v = xrealloc(graph->v, (graph->n + 1) * sizeof(graph->v[0]));
					nt = &graph->v[graph->n++];
					memset(nt, 0, sizeof(*nt));
					nt->name = xstrdup(prereq);
					t = &graph->v[i];
				}
			}
		}
		start = current_n;
	}

	for (i = 0; i < graph->n; i++) {
		struct Target *t = &graph->v[i];
		size_t k;

		for (k = 0; k < t->recipes.n; k++) {
			char *tname;

			if (!t->recipes.v[k].submake)
				continue;
			tname = xstrdup(t->name);
			marksubmake(graph, tname);
			free(tname);
			fprintf(stderr, "recursive make detected! i dont know how to handle that yet!\n");
			ctx.errors++;
			i = graph->n;
			break;
		}
	}

	for (i = 0; i < gs.ntas; i++) {
		freestrs(&gs.tas[i].targets);
		free(gs.tas[i].lhs);
		free(gs.tas[i].rhs);
	}
	free(gs.tas);
	freepatrule(&gs.patterns);
	freesufrules(&gs.sufs);
	freeenv(&gs.env);

	return ctx.errors ? -1 : 0;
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
