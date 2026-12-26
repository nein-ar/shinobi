#include "shinobi.h"
#include "internal.h"
#include "posix.h"
#include "gnu/pattern.h"

#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* graph builder */

struct TAssign {
	struct StrList targets;
	char *lhs;
	char *rhs;
	enum AssignOp op;
	enum Origin origin;
	int private;
};

struct GraphState {
	struct Graph *graph;
	struct Env env;
	const struct StrList *phony;
	const struct RecipeList *defaultrule;
	const struct RuleNode *rules;
	size_t nrules;
	struct PatRules patterns;
	struct SufRules sufs;
	struct TAssign *tas;
	size_t ntas;
	int saw_suffixes;
	enum ShinMode mode;
};

static void
seedsufs(struct SufRules *rules, const struct RuleNode *rule)
{
	char *from, *to;

	if (rule->targets.n != 1 || rule->prereqs.n != 0 || rule->order_only.n != 0)
		return;
	if (issinglesuf(rule->targets.v[0], &from)) {
		struct StrList list;

		memset(&list, 0, sizeof(list));
		list.v = &from;
		list.n = 1;
		addsufs(&rules->active, &list);
		free(from);
		return;
	}
	if (!issuf(0, rule->targets.v[0], &from, &to))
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

/* we apply target assignments from the graphstate (gs.tas) to those specific
 * targets, for some target like
 *
 * binary : LDFLAGS += -static
 */
/* a private assignment keeps the value the variable had before it, which the prerequisites of
 * the target inherit; a plain assignment after it makes the variable ordinary again */
static void
applytassign(struct EvalCtx *ctx, const struct AssignNode *in)
{
	struct Var *v;
	char *prev;
	int privsimple;

	prev = 0;
	privsimple = 0;
	v = findvar(ctx->env, in->lhs);
	if (in->private && v && !v->private) {
		prev = xstrdup(v->val);
		privsimple = v->simple;
	}
	evalassign(ctx, in);
	v = findvar(ctx->env, in->lhs);
	if (!v)
		return;
	if (in->private && !v->private) {
		v->private = 1;
		v->privval = prev;
		v->privsimple = privsimple;
		prev = 0;
	} else if (!in->private && v->private) {
		v->private = 0;
		free(v->privval);
		v->privval = 0;
	}
	free(prev);
}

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
			in.origin = gs->tas[i].origin;
			in.private = gs->tas[i].private;
			applytassign(ctx, &in);
		}
	}
}

static void
targetenv(struct GraphState *gs, struct EvalCtx *ctx, const struct Env *base, const char *name)
{
	if (base && base->n)
		copyinherited(ctx->env, base);
	else
		copyinherited(ctx->env, &gs->env);
	applytassigns(gs, ctx, name);
}

static void
settargetenv(struct Env *global, struct Target *t, const struct Env *env)
{
	freeenv(&t->env);
	envdelta(&t->env, global, env);
}

/* blanks and the backslash newlines a recipe line may start with, before its prefix characters */
static const char *
skipblank(const char *s)
{
	for (;;) {
		if (*s == ' ' || *s == '\t')
			s++;
		else if (s[0] == '\\' && s[1] == '\n')
			s += 2;
		else
			return s;
	}
}

/* the value of a variable with its references expanded, empty when it is not set */
static char *
envexpanded(struct Env *env, const char *name, enum ShinMode mode)
{
	struct Var *v;
	struct EvalCtx ctx;

	v = findvar(env, name);
	if (!v)
		return xstrdup("");
	memset(&ctx, 0, sizeof(ctx));
	ctx.env = env;
	ctx.mode = mode;
	return expandstr(&ctx, v->val);
}

/* buf holds the merged env when the target has its own variables; the caller frees it */
const struct Env *
graphtargetenv(const struct Graph *graph, const struct Target *t, struct Env *buf)
{
	if (!t->env.n)
		return &graph->env;
	envmerge(buf, &graph->env, &t->env);
	return buf;
}

/* dont apply target assigns twice */
static void
ownenv(struct GraphState *gs, struct EvalCtx *ctx, const struct Target *t)
{
	if (t->env.n)
		envmerge(ctx->env, &gs->env, &t->env);
	else
		targetenv(gs, ctx, 0, t->name);
}

static int
hasglobmeta(const char *s)
{
	size_t i;

	for (i = 0; s[i]; i++) {
		if (s[i] == '\\' && s[i + 1]) {
			i++;
			continue;
		}
		if (s[i] == '*' || s[i] == '?' || s[i] == '[')
			return 1;
	}
	return 0;
}

static void
addglobword(struct StrList *out, const char *s)
{
	glob_t g;
	size_t i;
	int rc;

	if (!hasglobmeta(s)) {
		addstr(out, s);
		return;
	}

	memset(&g, 0, sizeof(g));
	rc = glob(s, 0, 0, &g);
	if (rc == 0 && g.gl_pathc > 0) {
		for (i = 0; i < g.gl_pathc; i++)
			addstr(out, g.gl_pathv[i]);
	} else {
		addstr(out, s);
	}
	globfree(&g);
}

static void
addstaticpatrecipe(struct Target *t, const struct Recipe *src, const char *stem)
{
	char *exp;

	exp = patexpandstem(src->body, stem);
	if (!exp[0]) {
		free(exp);
		return;
	}
	t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
	t->recipes.v[t->recipes.n].body = exp;
	t->recipes.v[t->recipes.n].prefix = 0;
	t->recipes.v[t->recipes.n].silent = src->silent;
	t->recipes.v[t->recipes.n].where = src->where ? xstrdup(src->where) : 0;
	t->recipes.v[t->recipes.n].ignore = src->ignore;
	t->recipes.v[t->recipes.n].recursive = src->recursive;
	t->recipes.v[t->recipes.n].submake = src->submake;
	copysubmake(&t->recipes.v[t->recipes.n].sm, &src->sm);
	t->recipes.n++;
}

/*
 * the second expansion of .SECONDEXPANSION, once the target is known: $@ is the target and $* the stem
 * of a pattern rule. an explicit rule has no stem and no prerequisite yet, so those are empty.
 */
static void
secondexpand(struct EvalCtx *ctx, const struct StrList *in, const char *name, const char *stem,
             struct StrList *out)
{
	struct StrList none;
	char *joined, *exp;

	memset(&none, 0, sizeof(none));
	memset(out, 0, sizeof(*out));
	joined = joinstrs(in, " ");
	ctx->auto_target = name;
	ctx->auto_stem = stem ? stem : "";
	ctx->auto_prereqs = &none;
	exp = expandstr(ctx, joined);
	splitwords(out, exp, strlen(exp));
	free(exp);
	free(joined);
	ctx->auto_target = 0;
	ctx->auto_stem = 0;
	ctx->auto_prereqs = 0;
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
	struct StrList prereqs;
	struct StrList order_only;
	struct StrList sprereqs;
	struct StrList sorder;
	const struct StrList *pl, *ol;
	char *stem;

	memset(&ctx, 0, sizeof(ctx));
	memset(&prereqs, 0, sizeof(prereqs));
	memset(&order_only, 0, sizeof(order_only));
	ctx.env = &env;
	stem = 0;

	if (rule->target_pattern) {
		stem = patmatchstem(rule->target_pattern, name);
		if (!stem)
			return;
	}

	t = gettarget(gs->graph, name, 0);
	if (!t->defined) {
		t->dcolon = rule->dcolon;
	} else if (t->defined && t->dcolon != rule->dcolon) {
		fprintf(stderr, "target file `%s' has both : and :: entries, i can't handle that!\n", name);
		exit(1);
	}
	t->defined = 1;
	t->dcolon = rule->dcolon;
	if (rule->empty)
		t->norule = 1;
	if (rule->empty || rule->recipes.n > 0)
		t->commands = 1;
	if (hasword(gs->phony, name))
		t->phony = 1;
	ownenv(gs, &ctx, t);
	if (rule->secondexp) {
		secondexpand(&ctx, &rule->prereqs, name, stem, &sprereqs);
		secondexpand(&ctx, &rule->order_only, name, stem, &sorder);
	} else {
		memset(&sprereqs, 0, sizeof(sprereqs));
		memset(&sorder, 0, sizeof(sorder));
	}
	pl = rule->secondexp ? &sprereqs : &rule->prereqs;
	ol = rule->secondexp ? &sorder : &rule->order_only;
	for (i = 0; i < pl->n; i++) {
		char *word;

		word = stem ? patapplystem(pl->v[i], stem) : xstrdup(pl->v[i]);
		addglobword(&prereqs, word);
		free(word);
	}
	for (i = 0; i < ol->n; i++) {
		char *word;

		word = stem ? patapplystem(ol->v[i], stem) : xstrdup(ol->v[i]);
		addglobword(&order_only, word);
		free(word);
	}
	addwords(&t->prereqs, &prereqs);
	addwords(&t->order_only, &order_only);
	if (stem) {
		for (i = 0; i < rule->recipes.n; i++)
			addstaticpatrecipe(t, &rule->recipes.v[i], stem);
	} else {
		addrecipes(&t->recipes, &rule->recipes);
		free(t->stem);
		t->stem = rule->recipes.n ? explicitstem(&gs->sufs.active, name) : 0;
	}
	if (rule->recipes.n && prereqs.n > 0) {
		free(t->recipefirst);
		t->recipefirst = xstrdup(prereqs.v[0]);
	}
	settargetenv(&gs->env, t, &env);

	for (i = 0; i < prereqs.n; i++) {
		struct Env penv;
		struct EvalCtx pctx;

		if (strchr(prereqs.v[i], '%'))
			continue;
		t = gettarget(gs->graph, prereqs.v[i], 0);
		if (hasword(gs->phony, t->name))
			t->phony = 1;
		memset(&penv, 0, sizeof(penv));
		memset(&pctx, 0, sizeof(pctx));
		pctx.env = &penv;
		targetenv(gs, &pctx, &env, t->name);
		settargetenv(&gs->env, t, pctx.env);
		freeenv(&penv);
	}
	freestrs(&prereqs);
	freestrs(&order_only);
	freestrs(&sprereqs);
	freestrs(&sorder);
	freeenv(&env);
	free(stem);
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
	ta->origin = assign->origin;
	ta->private = assign->private;
}

static void
instdefaultrule(struct GraphState *gs, struct Target *t, struct EvalCtx *ctx)
{
	if (!gs->defaultrule || gs->defaultrule->n == 0 || t->defined || t->phony || t->recipes.n > 0)
		return;
	addrecipes(&t->recipes, gs->defaultrule);
	settargetenv(&gs->env, t, ctx->env);
}

/*generate the graph from the evaluated rule set
 * get the env and target specific assignments,
 * then expand placeholder targets until all prereqs
 * we can find are in the graph. */
/* a goal is the root of the walk: its variables are the global ones with its own assignments, and
 * nothing a parent it was expanded from gave it, since that parent is not built */
static void
rootenv(struct GraphState *gs, struct Target *t)
{
	struct EvalCtx ctx;
	struct Env env;

	memset(&env, 0, sizeof(env));
	memset(&ctx, 0, sizeof(ctx));
	ctx.env = &env;
	targetenv(gs, &ctx, 0, t->name);
	settargetenv(&gs->env, t, &env);
	freeenv(&env);
}

/* target vars come from the first goal that reaches it */
static void
inheritenv(struct GraphState *gs, struct Graph *graph, char *seen, const struct Target *t)
{
	const struct StrList *lists[3];
	size_t i, j;

	lists[0] = &t->prereqs;
	lists[1] = &t->impprereqs;
	lists[2] = &t->order_only;
	for (i = 0; i < 3; i++) {
		for (j = 0; j < lists[i]->n; j++) {
			struct Target *p;
			struct EvalCtx pctx;
			struct Env penv, full;

			p = findtarget(graph, lists[i]->v[j]);
			if (!p || seen[p - graph->v])
				continue;
			seen[p - graph->v] = 1;
			memset(&penv, 0, sizeof(penv));
			memset(&pctx, 0, sizeof(pctx));
			memset(&full, 0, sizeof(full));
			pctx.env = &penv;
			if (t->env.n)
				envmerge(&full, &gs->env, &t->env);
			targetenv(gs, &pctx, t->env.n ? &full : 0, p->name);
			settargetenv(&gs->env, p, pctx.env);
			freeenv(&penv);
			freeenv(&full);
			inheritenv(gs, graph, seen, p);
		}
	}
}

/* whether the MAKEFLAGS value holds r or R. its words are option letters, a bare first word
 * being the letters too; a long option or a variable assignment is not, and an option that takes
 * an argument ends the letters of its word. */
static int
makeflagsnorules(struct Env *env)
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
				if (w[k] == 'r' || w[k] == 'R')
					found = 1;
				if (strchr("CfIjlWoOE", w[k]))
					break;
			}
		}
		first = 0;
	}
	return found;
}

int
buildgraph(const struct RuleSet *ruleset, const struct StrList *goals, struct Graph *graph, enum ShinMode mode)
{
	size_t i, j;
	struct GraphState gs;
	struct EvalCtx ctx;
	int nobuiltinrules;

	memset(graph, 0, sizeof(*graph));
	memset(&gs, 0, sizeof(gs));
	memset(&ctx, 0, sizeof(ctx));
	gs.graph = graph;
	gs.phony = &ruleset->phony;
	gs.defaultrule = &ruleset->defaultrule;
	seedenv(&gs.env, ruleset->posix, ruleset->envoverride, ruleset->nobuiltinvars, mode);
	for (i = 0; i < ruleset->unexports.n; i++) {
		struct Var *uv;

		uv = findvar(&gs.env, ruleset->unexports.v[i]);
		if (uv)
			uv->unexported = 1;
	}
	gs.rules = ruleset->rules;
	gs.nrules = ruleset->nrules;
	gs.mode = mode;
	ctx.env = &gs.env;
	ctx.export_all = ruleset->export_all;
	graph->secondary = ruleset->secondary;
	graph->oneshell = ruleset->oneshell;
	graph->silent = ruleset->silent;
	graph->touch = ruleset->touch;
	addwords(&graph->silenttargets, &ruleset->silenttargets);
	addwords(&graph->phony, &ruleset->phony);
	ctx.mode = mode;

	for (i = 0; i < ruleset->nvars; i++)
		evalassign(&ctx, &ruleset->vars[i]);

	for (i = 0; i < ruleset->ntvars; i++)
		addtassign(&gs, &ruleset->tvars[i]);

	/* the makefile may set MAKEFLAGS to -r or -R, which holds for the whole run, so the builtin
	 * rules are decided once its assignments are in */
	nobuiltinrules = ruleset->nobuiltinrules || makeflagsnorules(&gs.env);
	if (!nobuiltinrules)
		imprules(&gs.sufs, mode);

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

		if (issufrule(&gs.rules[i]))
			continue;
		if (collectsufrule(&gs.sufs, &gs.rules[i], 0)) {
			if (gs.mode == MODE_GNU)
				collectsufpat(&gs.patterns, &gs.rules[i]);
			continue;
		}
		/* pattern rules (%.o: %.c) are a gnu extension */
		if (gs.mode == MODE_GNU)
			collectpat(&gs.patterns, &gs.rules[i], 0);
		for (k = 0; k < gs.rules[i].targets.n; k++) {
			if (!ispat(gs.rules[i].targets.v[k]))
				addrule(&gs, gs.rules[i].targets.v[k], &gs.rules[i]);
		}
	}
	/* the VPATH variable is "vpath % dirs", before any directive */
	if (gs.mode == MODE_GNU) {
		struct Var *vp = findvar(&gs.env, "VPATH");

		if (vp && vp->val && *vp->val) {
			struct StrList all;
			struct EvalCtx vctx;
			char *val, *dir;

			/* VPATH is usually recursive, as in $(SRC_DIR):$(BUILD_DIR), so its value is expanded */
			memset(&vctx, 0, sizeof(vctx));
			vctx.env = &gs.env;
			vctx.mode = gs.mode;
			val = expandstr(&vctx, vp->val);
			if (vctx.errors) {
				free(val);
				free(gs.tas);
				freepatrule(&gs.patterns);
				freesufrules(&gs.sufs);
				freeenv(&gs.env);
				return -1;
			}
			memset(&all, 0, sizeof(all));
			dir = cat3("% ", val, "");
			free(val);
			addstr(&all, dir);
			free(dir);
			for (i = 0; i < ruleset->vpaths.n; i++)
				addstr(&all, ruleset->vpaths.v[i]);
			addvpaths(&gs.patterns, &all);
			freestrs(&all);
		} else {
			addvpaths(&gs.patterns, &ruleset->vpaths);
		}
	} else {
		addvpaths(&gs.patterns, &ruleset->vpaths);
	}
	if (!nobuiltinrules && imppatrules(&gs.patterns, gs.mode) < 0) {
		free(gs.tas);
		freepatrule(&gs.patterns);
		freesufrules(&gs.sufs);
		freeenv(&gs.env);
		return -1;
	}

	if (goals) {
		/* explicitly requested goals need to exist in the generated graph before ninja runs.
		 * if a requested goal is missing but a .DEFAULT rule exists, create a
		 * placeholder target here so the default recipe will be attached later. */
		for (i = 0; i < goals->n; i++) {
			struct Target *t;

			t = findtarget(graph, goals->v[i]);
			if (t)
				continue;
			t = gettarget(graph, goals->v[i], 0);
			if (hasword(gs.phony, t->name))
				t->phony = 1;
		}
	}

	for (;;) {
		int changed;

		changed = 0;
		for (i = 0; i < graph->n; i++) {
			struct Target *t = &graph->v[i];
			size_t nprereqs;
			size_t old_graph_n, old_recipes_n, old_impprereqs_n;

			/* a prerequisite not here but on a vpath is that file, as in make */
			for (j = 0; j < t->prereqs.n; j++) {
				char *found = vpathfind(&gs.patterns, t->prereqs.v[j]);

				if (strcmp(found, t->prereqs.v[j]) == 0) {
					free(found);
					continue;
				}
				free(t->prereqs.v[j]);
				t->prereqs.v[j] = found;
			}
			old_graph_n = graph->n;
			old_recipes_n = t->recipes.n;
			old_impprereqs_n = t->impprereqs.n;
			/* for targets with no recipe, try a pattern rule or
			 * suffix rule. existing prereqs dont block this,
			 * the rule may still supply the recipe */
			if (t->recipes.n == 0 && !t->norule) {
				int matched;
				struct Env env;
				struct EvalCtx targetctx;

				memset(&targetctx, 0, sizeof(targetctx));
				targetctx.env = &env;
				targetctx.mode = gs.mode;
				ownenv(&gs, &targetctx, t);
				/* rule precedence in GNU mode:
				 * 1) user-defined pattern rules
				 * 2) user-defined suffix rules
				 * 3) built-in pattern rules
				 * 4) built-in suffix rules
				 *
				 * this makes sure we keep local suffix compile recipes ahead of GNU builtins,
				 * while allowing builtins such as %: %.o to beat the built-in .c
				 * link rule when we are interpreting a GNU makefile which matches what gmake does. */
				if (gs.mode == MODE_GNU)
					instpatrule(&gs.patterns, graph, t, &targetctx, &gs.env, 0);
				matched = t->recipes.n > 0;
				if (!matched) {
					instsufrule(&gs.sufs, graph, t, &targetctx, &gs.env, 0);
					if (gs.mode == MODE_GNU && t->recipes.n == 0) {
						instpatrule(&gs.patterns, graph, t, &targetctx, &gs.env, 1);
					}
					if (t->recipes.n == 0)
						instsufrule(&gs.sufs, graph, t, &targetctx, &gs.env, 1);
					if (t->recipes.n == 0)
						instdefaultrule(&gs, t, &targetctx);
				}
				freeenv(&env);
				if (targetctx.errors)
					ctx.errors += targetctx.errors;
			}
			if (graph->n != old_graph_n || t->recipes.n != old_recipes_n ||
			    t->impprereqs.n != old_impprereqs_n)
				changed = 1;
			nprereqs = totalprereqs(t);
			for (j = 0; j < nprereqs + t->order_only.n; j++) {
				const char *prereq;

				if (j < t->impprereqs.n)
					prereq = t->impprereqs.v[j];
				else if (j < nprereqs)
					prereq = t->prereqs.v[j - t->impprereqs.n];
				else
					prereq = t->order_only.v[j - nprereqs];

				if (!findtarget(graph, prereq)) {
					struct Target *nt;

					nt = gettarget(graph, prereq, 0);
					if (hasword(gs.phony, nt->name))
						nt->phony = 1;
					changed = 1;
					t = &graph->v[i];
					{
						struct Env penv;
						struct EvalCtx pctx;
						struct Env full;

						memset(&penv, 0, sizeof(penv));
						memset(&pctx, 0, sizeof(pctx));
						memset(&full, 0, sizeof(full));
						pctx.env = &penv;
						pctx.mode = gs.mode;
						if (t->env.n)
							envmerge(&full, &gs.env, &t->env);
						targetenv(&gs, &pctx, t->env.n ? &full : 0, nt->name);
						settargetenv(&gs.env, nt, pctx.env);
						freeenv(&penv);
						freeenv(&full);
					}
				}
			}
		}
		if (!changed)
			break;
	}

	for (i = 0; goals && ruleset->defaultrule.n == 0 && i < goals->n; i++) {
		const struct Target *t;
		char *detail;

		t = findctarget(graph, goals->v[i]);
		if (t && (t->defined || t->recipes.n > 0 || totalprereqs(t) > 0))
			continue;
		detail = cat3("'", goals->v[i], "'");
		dielikemake(0, 0, "No rule to make target", detail);
		free(detail);
		ctx.errors++;
		break;
	}

	if (graph->n) {
		char *seen;
		struct Target *g;
		const struct Target *d;

		seen = xmalloc(graph->n);
		memset(seen, 0, graph->n);
		if (goals && goals->n) {
			for (i = 0; i < goals->n; i++) {
				g = findtarget(graph, goals->v[i]);
				if (g && !seen[g - graph->v]) {
					seen[g - graph->v] = 1;
					rootenv(&gs, g);
					inheritenv(&gs, graph, seen, g);
				}
			}
		} else if ((d = defaulttarget(graph, 0))) {
			g = &graph->v[d - graph->v];
			seen[g - graph->v] = 1;
			rootenv(&gs, g);
			inheritenv(&gs, graph, seen, g);
		}
		free(seen);
	}

	for (i = 0; i < gs.ntas; i++) {
		freestrs(&gs.tas[i].targets);
		free(gs.tas[i].lhs);
		free(gs.tas[i].rhs);
	}
	free(gs.tas);
	freepatrule(&gs.patterns);
	freesufrules(&gs.sufs);
	freeenv(&graph->env);
	copyenv(&graph->env, &gs.env);
	free(graph->shell);
	free(graph->shellflags);
	graph->shell = envexpanded(&gs.env, "SHELL", mode);
	graph->shellflags = envexpanded(&gs.env, ".SHELLFLAGS", mode);
	freeenv(&gs.env);

	return ctx.errors ? -1 : 0;
}

int
expandgraph(struct Graph *graph, enum ShinMode mode)
{
	size_t i, k, j;
	int errors;

	errors = 0;
	for (i = 0; i < graph->n; i++) {
		struct Target *t = &graph->v[i];
		struct EvalCtx ctx;
		struct StrList side_effects;
		struct RecipeList new_recipes;
		struct Env tenv;

		if (!t->env.n && t->recipes.n == 0) {
			freeenv(&t->env);
			continue;
		}
		memset(&ctx, 0, sizeof(ctx));
		memset(&side_effects, 0, sizeof(side_effects));
		memset(&new_recipes, 0, sizeof(new_recipes));
		envmerge(&tenv, &graph->env, &t->env);
		ctx.env = &tenv;
		ctx.quiet = !t->wanted;
		ctx.mode = mode;
		ctx.auto_target = t->name;
		ctx.auto_stem = t->stem;
		{
			struct StrList allprereqs;

			memset(&allprereqs, 0, sizeof(allprereqs));
			addwords(&allprereqs, &t->impprereqs);
			addwords(&allprereqs, &t->prereqs);
			ctx.auto_prereqs = &allprereqs;
			ctx.auto_first = t->recipefirst;
			ctx.avoid_io = 1;
			ctx.side_effects = &side_effects;

			for (k = 0; k < t->recipes.n; k++) {
				struct Recipe *r = &t->recipes.v[k];
				struct StrList loop;
				char *exp;

			freestrs(&side_effects);
			exp = expandstr(&ctx, r->body);
			/* strip recipe prefixes that may have been
			 * introduced by variable expansion, eg something like Q_CC = @echo ... .
			 * a .ONESHELL recipe has its prefixes on its first line only, the rest is script */
			if (!graph->oneshell || k == 0) {
				const char *s = exp;
				s = skipblank(s);
				while (*s == '@' || *s == '-' || *s == '+') {
					if (*s == '@')
						r->silent = 1;
					else if (*s == '-')
						r->ignore = 1;
					else if (*s == '+')
						r->recursive = 1;
					s++;
					s = skipblank(s);
				}
				if (s != exp) {
					char *trimmed = xstrdup(s);
					free(exp);
					exp = trimmed;
				}
			}
			for (j = 0; j < side_effects.n; j++) {
				struct Recipe *nr;

				new_recipes.v = xrealloc(new_recipes.v,
				                         (new_recipes.n + 1) * sizeof(new_recipes.v[0]));
				nr = &new_recipes.v[new_recipes.n++];
				memset(nr, 0, sizeof(*nr));
				nr->body = xstrdup(side_effects.v[j]);
				/* the text of $(info) is printed by its command, make echoes no line for it */
				nr->silent = 1;
				nr->where = 0;
				nr->ignore = r->ignore;
			}
			memset(&loop, 0, sizeof(loop));
			if (exp[0] && unrollfor(&loop, exp)) {
				for (j = 0; j < loop.n; j++) {
					struct Recipe *nr;

					new_recipes.v = xrealloc(new_recipes.v,
					                         (new_recipes.n + 1) * sizeof(new_recipes.v[0]));
					nr = &new_recipes.v[new_recipes.n++];
					*nr = *r;
					nr->prefix = r->prefix ? xstrdup(r->prefix) : 0;
					nr->where = r->where ? xstrdup(r->where) : 0;
					memset(&nr->sm, 0, sizeof(nr->sm));
					nr->body = loop.v[j];
					nr->submake = parsesubmake(&nr->sm, nr->body);
				}
				free(loop.v);
				free(exp);
				free(r->body);
				r->body = 0;
				freesubmake(&r->sm);
				memset(&r->sm, 0, sizeof(r->sm));
			} else if (exp[0]) {
				struct Recipe *nr;

				new_recipes.v = xrealloc(new_recipes.v,
				                         (new_recipes.n + 1) * sizeof(new_recipes.v[0]));
				nr = &new_recipes.v[new_recipes.n++];
				*nr = *r;
				nr->prefix = r->prefix ? xstrdup(r->prefix) : 0;
				nr->where = r->where ? xstrdup(r->where) : 0;
				nr->body = exp;
					freesubmake(&nr->sm);
					nr->submake = parsesubmake(&nr->sm, nr->body);
					free(r->body);
					r->body = 0;
					memset(&r->sm, 0, sizeof(r->sm));
				} else {
					free(exp);
				}
			}
			freestrs(&allprereqs);
		}

		freestrs(&side_effects);
		freerecipes(&t->recipes);
		t->recipes = new_recipes;
		settargetenv(&graph->env, t, &tenv);
		freeenv(&tenv);
		if (t->wanted)
			errors += ctx.errors;
	}

	/* an $(error) in a recipe is fatal, the recipes of the rest are still expanded so every one is reported */
	if (errors)
		return -2;
	for (i = 0; i < graph->nsubs; i++) {
		if (expandgraph(&graph->subs[i].graph, mode) < 0)
			return -1;
	}
	return 0;
}

void
freegraph(struct Graph *graph)
{
	size_t i;

	if (!graph)
		return;
	for (i = 0; i < graph->n; i++) {
		free(graph->v[i].owner);
		freestrs(&graph->v[i].prereqs);
		freestrs(&graph->v[i].impprereqs);
		free(graph->v[i].recipefirst);
		free(graph->v[i].stem);
		freestrs(&graph->v[i].order_only);
		freerecipes(&graph->v[i].recipes);
		freeenv(&graph->v[i].env);
	}
	freeenv(&graph->env);
	freestrs(&graph->silenttargets);
	freestrs(&graph->phony);
	free(graph->shell);
	free(graph->shellflags);
	for (i = 0; i < graph->nsubs; i++)
		freesubgraph(&graph->subs[i]);
	free(graph->v);
	free(graph->targetindex);
	free(graph->subs);
	graph->v = 0;
	graph->n = 0;
	graph->targetindex = 0;
	graph->ntargetindex = 0;
	graph->cap_targetindex = 0;
	graph->subs = 0;
	graph->nsubs = 0;
}
