#include "internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct SubGraphStack {
	char **v;
	size_t n;
	struct Arena arena;
};

static int
isempty(const char *s)
{
	return !s || !s[0];
}

static int
sameprefix(const char *a, const char *b)
{
	if (isempty(a))
		return isempty(b);
	if (isempty(b))
		return 0;
	return strcmp(a, b) == 0;
}

static int
isunderprefix(const char *prefix, const char *name)
{
	size_t n;

	if (isempty(prefix))
		return 1;
	n = strlen(prefix);
	if (strncmp(name, prefix, n) != 0)
		return 0;
	return name[n] == 0 || name[n] == '/';
}

static int
samelist(const struct StrList *a, const struct StrList *b)
{
	size_t i;

	if (a->n != b->n)
		return 0;
	for (i = 0; i < a->n; i++) {
		if (strcmp(a->v[i], b->v[i]) != 0)
			return 0;
	}
	return 1;
}

static void
addenvassign(struct StrList *list, const char *name, const char *val)
{
	char *s;

	s = xmalloc(strlen(name) + 1 + strlen(val) + 1);
	strcpy(s, name);
	strcat(s, "=");
	strcat(s, val);
	list->v = xrealloc(list->v, (list->n + 1) * sizeof(list->v[0]));
	list->v[list->n++] = s;
}

/* an exported variable goes down as its value here, as make does: a recursive one is
 * expanded in this directory, and its dollars are doubled for the child's parse */
static void
addexported(struct StrList *list, struct Env *env, enum ShinMode mode, const struct Var *v)
{
	struct EvalCtx ctx;
	char *val, *out;
	size_t i, n;

	if (v->simple || !strchr(v->val, '$')) {
		addenvassign(list, v->name, v->val);
		return;
	}
	memset(&ctx, 0, sizeof(ctx));
	ctx.env = env;
	ctx.mode = mode;
	val = expandstr(&ctx, v->val);
	out = xmalloc(2 * strlen(val) + 1);
	n = 0;
	for (i = 0; val[i]; i++) {
		if (val[i] == '$')
			out[n++] = '$';
		out[n++] = val[i];
	}
	out[n] = 0;
	addenvassign(list, v->name, out);
	free(out);
	free(val);
}

static char *
joinprefix(const char *parent, const char *child)
{
	char *raw, *norm;

	if (isempty(child))
		return parent ? xstrdup(parent) : 0;
	if (child[0] == '/')
		return normpath(child);
	if (isempty(parent))
		return normpath(child);
	raw = cat3(parent, "/", child);
	norm = normpath(raw);
	free(raw);
	return norm;
}

static char *
rebaseword(const char *prefix, const char *name)
{
	char *raw, *norm;

	if (!name[0] || name[0] == '/')
		return normpath(name);
	if (isempty(prefix))
		return normpath(name);
	raw = cat3(prefix, "/", name);
	norm = normpath(raw);
	free(raw);
	return norm;
}

static char *
prefixrecipe(const char *prefix, const char *body)
{
	size_t nprefix, nbody;
	char *out;

	if (isempty(prefix) || strcmp(prefix, ".") == 0)
		return xstrdup(body);
	nprefix = strlen(prefix);
	nbody = strlen(body);
	out = xmalloc(5 + nprefix + 4 + nbody + 1);
	memcpy(out, "cd ", 3);
	memcpy(out + 3, prefix, nprefix);
	memcpy(out + 3 + nprefix, " && ", 4);
	memcpy(out + 7 + nprefix, body, nbody);
	out[7 + nprefix + nbody] = 0;
	return out;
}

static int
resolvegoals(const struct SubGraph *sg, const char *prefix, struct StrList *out)
{
	const struct Target *t;

	memset(out, 0, sizeof(*out));
	if (sg->goals.n) {
		size_t i;

		for (i = 0; i < sg->goals.n; i++) {
			char *name;

			name = rebaseword(prefix, sg->goals.v[i]);
			addstr(out, name);
			free(name);
		}
		return 0;
	}
	t = defaulttarget(&sg->graph, prefix);
	if (t) {
		addstr(out, t->name);
		return 0;
	}
	return -1;
}

/* when expanding a submake, start from a target name and walk the graph backwards
 * only for that target. if we expand the entire subgraph from the beginning,
 * we get a lot of cases where the subgraph will recurse and try to create a new
 * subgraph of itself */
static void
markreachable(const struct Graph *graph, const char *name, unsigned char *seen)
{
	const struct Target *t;
	size_t i, idx;

	t = findctarget(graph, name);
	if (!t)
		return;
	idx = (size_t)(t - graph->v);
	if (seen[idx])
		return;
	seen[idx] = 1;
	for (i = 0; i < t->prereqs.n; i++)
		markreachable(graph, t->prereqs.v[i], seen);
	for (i = 0; i < t->impprereqs.n; i++)
		markreachable(graph, t->impprereqs.v[i], seen);
	for (i = 0; i < t->order_only.n; i++)
		markreachable(graph, t->order_only.v[i], seen);
}

static int
goalreaches(const struct Graph *graph, const char *goal, const char *name)
{
	const struct Target *t;
	unsigned char *seen;
	int ok;

	t = findctarget(graph, name);
	if (!t)
		return 0;
	seen = xmalloc(graph->n ? graph->n : 1);
	memset(seen, 0, graph->n ? graph->n : 1);
	markreachable(graph, goal, seen);
	ok = seen[(size_t)(t - graph->v)] != 0;
	free(seen);
	return ok;
}

static int
allsubmake(const struct Target *t)
{
	size_t i;

	if (!t || t->recipes.n == 0)
		return 0;
	for (i = 0; i < t->recipes.n; i++) {
		if (!t->recipes.v[i].submake)
			return 0;
	}
	return 1;
}

static void
pushstack(struct SubGraphStack *stack, const char *key)
{
	stack->v = xrealloc(stack->v, (stack->n + 1) * sizeof(stack->v[0]));
	stack->v[stack->n++] = arena_strdup(&stack->arena, key);
}

static void
popstack(struct SubGraphStack *stack)
{
	if (!stack->n)
		return;
	stack->n--;
}

static int
instack(const struct SubGraphStack *stack, const char *key)
{
	size_t i;

	for (i = 0; i < stack->n; i++) {
		if (strcmp(stack->v[i], key) == 0)
			return 1;
	}
	return 0;
}

static char *
subgraphkey(const struct SubGraph *sg)
{
	size_t i, n, pos, len;
	char *key;

	n = strlen(sg->cwd) + 1 + strlen(sg->makefile ? sg->makefile : "") + 1;
	for (i = 0; i < sg->envassigns.n; i++)
		n += strlen(sg->envassigns.v[i]) + 1;
	for (i = 0; i < sg->assigns.n; i++)
		n += strlen(sg->assigns.v[i]) + 1;
	key = xmalloc(n + 1);
	pos = 0;
	len = strlen(sg->cwd);
	memcpy(key + pos, sg->cwd, len);
	pos += len;
	key[pos++] = '|';
	if (sg->makefile) {
		len = strlen(sg->makefile);
		memcpy(key + pos, sg->makefile, len);
		pos += len;
	}
	for (i = 0; i < sg->envassigns.n; i++) {
		key[pos++] = '|';
		len = strlen(sg->envassigns.v[i]);
		memcpy(key + pos, sg->envassigns.v[i], len);
		pos += len;
	}
	for (i = 0; i < sg->assigns.n; i++) {
		key[pos++] = '|';
		len = strlen(sg->assigns.v[i]);
		memcpy(key + pos, sg->assigns.v[i], len);
		pos += len;
	}
	key[pos] = 0;
	return key;
}

static void
removerecipe(struct RecipeList *list, size_t idx)
{
	size_t i;

	free(list->v[idx].body);
	freesubmake(&list->v[idx].sm);
	for (i = idx + 1; i < list->n; i++)
		list->v[i - 1] = list->v[i];
	list->n--;
	if (!list->n) {
		free(list->v);
		list->v = 0;
		return;
	}
	list->v = xrealloc(list->v, list->n * sizeof(list->v[0]));
}

static void
scopelist(struct StrList *list, const char *prefix)
{
	size_t i;

	for (i = 0; i < list->n; i++) {
		char *name;

		name = rebaseword(prefix, list->v[i]);
		free(list->v[i]);
		list->v[i] = name;
	}
}

static void
scoperecipes(struct RecipeList *list, const char *prefix)
{
	size_t i;

	for (i = 0; i < list->n; i++) {
		char *body;

		body = prefixrecipe(prefix, list->v[i].body);
		free(list->v[i].body);
		list->v[i].body = body;
	}
}

static void
scopegraph(struct Graph *graph, const char *prefix)
{
	size_t i;

	if (isempty(prefix))
		return;
	for (i = 0; i < graph->n; i++) {
		char *name;

		name = rebaseword(prefix, graph->v[i].name);
		graph->v[i].name = intern(name);
		free(name);
		free(graph->v[i].owner);
		if ((graph->v[i].defined || graph->v[i].recipes.n > 0) &&
		    isunderprefix(prefix, graph->v[i].name))
			graph->v[i].owner = xstrdup(prefix);
		else
			graph->v[i].owner = 0;
		scopelist(&graph->v[i].prereqs, prefix);
		scopelist(&graph->v[i].impprereqs, prefix);
		scopelist(&graph->v[i].order_only, prefix);
		scoperecipes(&graph->v[i].recipes, prefix);
	}
	reindexgraph(graph);
}

static int
mergetarget(struct Graph *graph, const struct Target *src)
{
	struct Target *dst;

	dst = findtarget(graph, src->name);
	if (!dst) {
		dst = gettarget(graph, src->name, 0);
		if (src->owner)
			dst->owner = xstrdup(src->owner);
	} else if (!dst->owner && src->owner && !dst->defined && !dst->recipes.n) {
		/* a target this graph defines with recipes stays here; the sub-make only adds its own */
		dst->owner = xstrdup(src->owner);
	} else if (dst->owner && src->owner && !sameprefix(dst->owner, src->owner)) {
		/*
		 * shared targets like ../lib/libzstd.a may be referenced from
		 * multiple sibling subgraphs; if that happens, treat the
		 * target as shared instead of attributing it to one owner and erroring.
		 */
		free(dst->owner);
		dst->owner = 0;
	} else if (dst->defined && src->defined && dst->dcolon != src->dcolon) {
		fprintf(stderr, "target file `%s' has both : and :: entries, i can't handle that!\n", dst->name);
		return -1;
	}
	if (!dst->defined && src->defined)
		dst->dcolon = src->dcolon;
	dst->defined |= src->defined;
	dst->wanted |= src->wanted;
	if (src->defined)
		dst->dcolon = src->dcolon;
	addwords(&dst->prereqs, &src->prereqs);
	addwords(&dst->impprereqs, &src->impprereqs);
	addwords(&dst->order_only, &src->order_only);
	/* a file with no prerequisites in the sub-make runs its recipe only while the file is missing, and
	 * the recipe this graph already has for it made the file: the sub-make's copy is left out, so the
	 * file is not made twice. a phony target runs its recipe every time, so its copy stays. */
	if (dst->recipes.n == 0 || src->prereqs.n > 0 || hasword(&graph->phony, src->name))
		addrecipes(&dst->recipes, &src->recipes);
	return 0;
}

static int
addgraphsub(struct Graph *graph, struct SubGraph *child)
{
	graph->subs = xrealloc(graph->subs, (graph->nsubs + 1) * sizeof(graph->subs[0]));
	graph->subs[graph->nsubs++] = *child;
	memset(child, 0, sizeof(*child));
	return 0;
}

static int
inmain(const struct Graph *main, const unsigned char *mainreach, size_t nmain, const char *name)
{
	const struct Target *t;

	if (!mainreach)
		return 0;
	t = findctarget(main, name);
	return t && (size_t)(t - main->v) < nmain && mainreach[t - main->v];
}

/* in make, recursive make calls run sequentially*/
static void
subgraphorder(struct Graph *graph, const char *owner, const struct StrList *prev,
              const struct Graph *main, const unsigned char *mainreach, size_t nmain)
{
	size_t i, j, n;

	if (!prev->n)
		return;
	n = owner ? strlen(owner) : 0;
	for (i = 0; i < graph->n; i++) {
		struct Target *t = &graph->v[i];

		if (!t->owner)
			continue;
		if (strncmp(t->owner, owner, n) != 0)
			continue;
		if (t->owner[n] != 0 && t->owner[n] != '/')
			continue;
		if (inmain(main, mainreach, nmain, t->name))
			continue;
		for (j = 0; j < prev->n; j++) {
			if (!hasword(&t->order_only, prev->v[j]))
				addstr(&t->order_only, prev->v[j]);
		}
	}
}

static int
sameinvocation(const struct SubGraph *a, const struct SubGraph *b);

static struct SubGraph *
findsubgraph(struct Graph *graph, const struct SubGraph *want)
{
	size_t i;

	for (i = 0; i < graph->nsubs; i++) {
		if (!sameprefix(graph->subs[i].prefix, want->prefix))
			continue;
		if (sameinvocation(&graph->subs[i], want))
			return &graph->subs[i];
	}
	return 0;
}

static int
haswantedclash(const struct Graph *graph, const struct SubGraph *want)
{
	size_t i;

	for (i = 0; i < graph->nsubs; i++) {
		const struct SubGraph *sg;

		sg = &graph->subs[i];
		if (!sameprefix(sg->prefix, want->prefix))
			continue;
		if (sameinvocation(sg, want))
			continue;
		if (sg->wanted && want->wanted)
			return 1;
	}
	return 0;
}

static void
markwanted(struct SubGraph *sg, const char *prefix)
{
	struct StrList roots;
	unsigned char *reachable;
	size_t i, n;

	n = sg->graph.n;
	if (!sg->wanted) {
		for (i = 0; i < n; i++)
			sg->graph.v[i].wanted = 0;
		return;
	}
	if (resolvegoals(sg, prefix, &roots) < 0)
		return;
	reachable = xmalloc(n ? n : 1);
	memset(reachable, 0, n ? n : 1);
	for (i = 0; i < roots.n; i++)
		markreachable(&sg->graph, roots.v[i], reachable);
	for (i = 0; i < n; i++)
		sg->graph.v[i].wanted = reachable[i] != 0;
	free(reachable);
	freestrs(&roots);
}

static void
markwantedtree(struct SubGraph *sg)
{
	size_t i;

	markwanted(sg, sg->prefix);
	for (i = 0; i < sg->graph.nsubs; i++)
		markwantedtree(&sg->graph.subs[i]);
}

static int
sameinvocation(const struct SubGraph *a, const struct SubGraph *b)
{
	if (strcmp(a->cwd, b->cwd) != 0)
		return 0;
	if (!!a->makefile != !!b->makefile)
		return 0;
	if (a->makefile && strcmp(a->makefile, b->makefile) != 0)
		return 0;
	if (!samelist(&a->envassigns, &b->envassigns))
		return 0;
	if (!samelist(&a->assigns, &b->assigns))
		return 0;
	if (!samelist(&a->flags, &b->flags))
		return 0;
	return 1;
}

static void
mergesubmeta(struct SubGraph *dst, struct SubGraph *src)
{
	size_t i;

	for (i = 0; i < src->parents.n; i++) {
		if (!hasword(&dst->parents, src->parents.v[i]))
			addstr(&dst->parents, src->parents.v[i]);
	}
	for (i = 0; i < src->goals.n; i++) {
		if (!hasword(&dst->goals, src->goals.v[i]))
			addstr(&dst->goals, src->goals.v[i]);
	}
	freesubgraph(src);
	memset(src, 0, sizeof(*src));
}

/* a goal that leads back to the target whose recipe runs the submake cannot be
 * required by it. what the goal wants beside that target still is: make builds
 * it in the submake, so it must not be left with nothing that asks for it */
static void
requirebeside(const struct Graph *sub, const char *name, const char *tname, struct Target *t)
{
	const struct Target *g;
	size_t i;

	if (strcmp(name, tname) == 0)
		return;
	if (!goalreaches(sub, name, tname)) {
		if (!hasword(&t->order_only, name))
			addstr(&t->order_only, name);
		return;
	}
	g = findctarget(sub, name);
	for (i = 0; g && i < g->prereqs.n; i++)
		requirebeside(sub, g->prereqs.v[i], tname, t);
}

static int
mergechildgraph(struct SubGraph *parent,
                const char *tname,
                struct SubGraph *child,
                const struct StrList *goals)
{
	struct SubGraph *known;
	unsigned char *reachable;
	struct Target *t;
	size_t i;

	known = sameprefix(parent->prefix, child->prefix) ? 0 : findsubgraph(&parent->graph, child);
	if (!sameprefix(parent->prefix, child->prefix) && haswantedclash(&parent->graph, child)) {
		fprintf(stderr, "multiple incompatible subgraphs map to %s/build.ninja\n",
		        child->prefix ? child->prefix : ".");
		return -1;
	}
	if (!known && child->wanted) {
		reachable = xmalloc(child->graph.n ? child->graph.n : 1);
		memset(reachable, 0, child->graph.n ? child->graph.n : 1);
		for (i = 0; i < goals->n; i++)
			markreachable(&child->graph, goals->v[i], reachable);
		for (i = 0; i < child->graph.n; i++) {
			if (!reachable[i])
				continue;
			if (mergetarget(&parent->graph, &child->graph.v[i]) < 0) {
				free(reachable);
				return -1;
			}
		}
		free(reachable);
	}
	t = findtarget(&parent->graph, tname);
	if (!t) {
		fprintf(stderr, "lost parent target `%s' while expanding submake\n", tname);
		return -1;
	}
	for (i = 0; i < goals->n; i++) {
		/* the child graph might have a default goal like "lib/all" to build
		 * the parent. if we add that goal back as a prerequisite of
		 * the parent target would create a synthetic cycle; dont do that. */
		if (goalreaches(&child->graph, goals->v[i], tname)) {
			requirebeside(&child->graph, goals->v[i], tname, t);
			continue;
		}
		if (!hasword(&t->prereqs, goals->v[i]))
			addstr(&t->prereqs, goals->v[i]);
	}
	if (child->prefix && child->prefix[0] && isunderprefix(child->prefix, tname)) {
		size_t n;
		const char *local;

		n = strlen(child->prefix);
		local = tname + n;
		if (*local == '/')
			local++;
		/* the child name is a prerequisite only when the parent names a target so, else it is a file of no rule */
		if (*local && !hasword(&t->prereqs, local) && findtarget(&parent->graph, local))
			addstr(&t->prereqs, local);
	}
	if (!sameprefix(parent->prefix, child->prefix)) {
		if (known) {
			mergesubmeta(known, child);
		} else if (addgraphsub(&parent->graph, child) < 0) {
			return -1;
		}
	}
	return 0;
}

/* make builds a target's prerequisites before it runs the recipe, so what a
 * submake in that recipe builds waits on them, except what they need
 * themselves. a file no recipe makes runs nothing to order */
static void
orderafter(struct Graph *graph, const struct StrList *before, const struct StrList *goals,
           const unsigned char *mainreach, size_t nmain)
{
	unsigned char *early, *late;
	size_t i, j, n;

	n = graph->n;
	if (!before->n || !n)
		return;
	early = xmalloc(n);
	late = xmalloc(n);
	memset(early, 0, n);
	memset(late, 0, n);
	for (i = 0; i < before->n; i++)
		markreachable(graph, before->v[i], early);
	for (i = 0; i < goals->n; i++)
		markreachable(graph, goals->v[i], late);
	for (i = 0; i < n; i++) {
		struct Target *t = &graph->v[i];

		if (!late[i] || early[i] || !t->recipes.n)
			continue;
		if (mainreach && i < nmain && mainreach[i])
			continue;
		for (j = 0; j < before->n; j++) {
			if (!hasword(&t->order_only, before->v[j]))
				addstr(&t->order_only, before->v[j]);
		}
	}
	free(early);
	free(late);
}

/* a make of the same makefile in the same directory, automake's
 * "all: $(BUILT_SOURCES) config.h; $(MAKE) all-am", is its goals in this
 * graph, ordered as make would. returns 0 when the goals are not all in the
 * graph or one leads back */
static int
inlinesubmake(struct Graph *graph, size_t ti, const char *prefix, const struct StrList *goals,
             const unsigned char *mainreach, size_t nmain)
{
	struct StrList names, before;
	size_t i;
	int ok;

	memset(&names, 0, sizeof(names));
	memset(&before, 0, sizeof(before));
	ok = goals->n > 0;
	for (i = 0; ok && i < goals->n; i++) {
		char *name;

		name = rebaseword(prefix, goals->v[i]);
		addstr(&names, name);
		free(name);
		ok = findctarget(graph, names.v[i]) != 0 &&
		     !goalreaches(graph, names.v[i], graph->v[ti].name);
	}
	if (!ok) {
		freestrs(&names);
		return 0;
	}
	addwords(&before, &graph->v[ti].prereqs);
	orderafter(graph, &before, &names, mainreach, nmain);
	for (i = 0; i < names.n; i++) {
		if (!hasword(&graph->v[ti].prereqs, names.v[i]))
			addstr(&graph->v[ti].prereqs, names.v[i]);
	}
	freestrs(&before);
	freestrs(&names);
	return 1;
}

/* of the calls a makefile makes of itself with other variables only one for the target that makes it is taken,
 * and which target it calls for is known without reading the makefile again. reading it for every such call
 * does not end when each adds to a variable */
static int
callsfor(const struct SubGraph *sg, const struct SubGraph *child, const char *tname)
{
	const struct Target *t;
	char *name;
	int ok;

	if (child->goals.n > 1)
		return 0;
	if (!child->goals.n) {
		t = defaulttarget(&sg->graph, sg->prefix);
		return t && strcmp(t->name, tname) == 0;
	}
	name = rebaseword(child->prefix, child->goals.v[0]);
	ok = strcmp(name, tname) == 0;
	free(name);
	return ok;
}

/* the name of a variable assignment word, before its operator */
static int
assignedin(const struct StrList *list, const char *word)
{
	size_t n, i, m;

	n = strcspn(word, "=:+?!");
	for (i = 0; i < list->n; i++) {
		m = strcspn(list->v[i], "=:+?!");
		if (m == n && strncmp(list->v[i], word, n) == 0)
			return 1;
	}
	return 0;
}

static int buildsubgraph0(struct SubGraph *sg, struct SubGraphStack *stack);

/* MAKEFLAGS as make writes it: the single letter options in one word, sorted with a lowercase
 * letter before its capital, -R implying -r; then the job and load counts; then the long options.
 * a project tests MAKEFLAGS for an option it was run with, so the words must be there. returns 0
 * when the run has no such option. */
static int
letterbefore(int a, int b)
{
	int la, lb;

	la = tolower((unsigned char)a);
	lb = tolower((unsigned char)b);
	if (la != lb)
		return la < lb;
	return islower((unsigned char)a) && !islower((unsigned char)b);
}

/* appends the words, each after a space, to a line that was built already */
static void
appendwords(char **line, const struct StrList *words)
{
	char *joined, *more;

	if (!words->n)
		return;
	joined = joinstrs(words, " ");
	more = cat3(*line, " ", joined);
	free(*line);
	free(joined);
	*line = more;
}

/* the name of the variable a sub-make reads its options from, and the text that starts its line */
#define MAKEFLAGS_PREFIX "MAKEFLAGS := "

static char *
makeflagsline(const struct SubGraph *sg)
{
	struct StrList counts, longs, incs;
	char letters[sizeof("bikeRnqrSstw")];
	char *line;
	size_t i, nletters, k;
	int any;

	memset(&counts, 0, sizeof(counts));
	memset(&longs, 0, sizeof(longs));
	memset(&incs, 0, sizeof(incs));
	nletters = 0;
	any = 0;
	for (i = 0; i < sg->flags.n; i++) {
		const char *f;

		f = sg->flags.v[i];
		if (f[0] == '-' && (f[1] == 'j' || f[1] == 'l')) {
			addstr(&counts, f);
			any = 1;
		} else if (strcmp(f, "--no-print-directory") == 0 || strcmp(f, "--print-directory") == 0 ||
		           strcmp(f, "--warn-undefined-variables") == 0) {
			addstr(&longs, f);
			any = 1;
		} else if (f[0] == '-' && f[1] == 'I' && f[2]) {
			addstr(&incs, f);
			any = 1;
		} else if (f[0] == '-' && f[1] && !f[2] && strchr("bikeRnqrSstw", f[1])) {
			for (k = 0; k < nletters && letters[k] != f[1]; k++)
				;
			if (k == nletters)
				letters[nletters++] = f[1];
			any = 1;
		}
	}
	if (!any) {
		freestrs(&counts);
		freestrs(&longs);
		freestrs(&incs);
		return 0;
	}
	for (k = 0; k < nletters && letters[k] != 'R'; k++)
		;
	for (i = 0; i < nletters && letters[i] != 'r'; i++)
		;
	if (k < nletters && i == nletters)
		letters[nletters++] = 'r';
	for (i = 1; i < nletters; i++) {
		char c;

		c = letters[i];
		for (k = i; k > 0 && letterbefore(c, letters[k - 1]); k--)
			letters[k] = letters[k - 1];
		letters[k] = c;
	}
	letters[nletters] = 0;
	line = cat3(MAKEFLAGS_PREFIX, letters, "");
	appendwords(&line, &counts);
	appendwords(&line, &longs);
	appendwords(&line, &incs);
	freestrs(&counts);
	freestrs(&longs);
	freestrs(&incs);
	return line;
}

void
subgraphincdirs(const struct SubGraph *sg, struct StrList *out)
{
	size_t i;

	memset(out, 0, sizeof(*out));
	for (i = 0; i < sg->flags.n; i++) {
		const char *f = sg->flags.v[i];

		if (f[0] != '-' || f[1] != 'I' || !f[2])
			continue;
		/* -I- drops the directories given before it, as make has it */
		if (strcmp(f + 2, "-") == 0) {
			freestrs(out);
			memset(out, 0, sizeof(*out));
		} else {
			addstr(out, f + 2);
		}
	}
}

static int
expandsubgraphs(struct SubGraph *sg, struct SubGraphStack *stack)
{
	struct StrList roots;
	unsigned char *reachable, *mainreach;
	size_t i, n, nmain;

	markwanted(sg, sg->prefix);
	if (resolvegoals(sg, sg->prefix, &roots) < 0) {
		dielikemake(0, 0, "No targets", 0);
		return -1;
	}
	nmain = sg->graph.n;
	mainreach = xmalloc(sg->graph.n ? sg->graph.n : 1);
	memset(mainreach, 0, sg->graph.n ? sg->graph.n : 1);
	for (i = 0; i < roots.n; i++)
		markreachable(&sg->graph, roots.v[i], mainreach);
	for (i = 0; !(sg->parents.n && sg->goals.n) && i < sg->graph.n; i++) {
		if (!targetownedby(&sg->graph.v[i], sg->prefix))
			continue;
		if (!sg->graph.v[i].phony && !allsubmake(&sg->graph.v[i]))
			continue;
		/* dont remake the caller, its vars would grow each level */
		if (hasword(&sg->parents, sg->graph.v[i].name))
			continue;
		if (!hasword(&roots, sg->graph.v[i].name))
			addstr(&roots, sg->graph.v[i].name);
	}
	n = sg->graph.n;
	reachable = xmalloc(n ? n : 1);
	memset(reachable, 0, n ? n : 1);
	for (i = 0; i < roots.n; i++)
		markreachable(&sg->graph, roots.v[i], reachable);
	freestrs(&roots);

	for (i = 0; i < n; i++) {
		size_t k;
		const char *tname;
		struct StrList prevgoals;
		const unsigned char *skipmain;

		/* a pattern has no stem until it is matched, so what it calls make with is not known yet */
		if (!reachable[i] || strchr(sg->graph.v[i].name, '%'))
			continue;
		skipmain = mainreach[i] ? 0 : mainreach;

		memset(&prevgoals, 0, sizeof(prevgoals));
		tname = sg->graph.v[i].name;
		for (k = 0; k < sg->graph.v[i].recipes.n;) {
			struct Recipe *r;
			struct SubGraph child;
			struct StrList goals;
			int rc, samedir;

			samedir = 0;
			memset(&goals, 0, sizeof(goals));
			r = &sg->graph.v[i].recipes.v[k];
			if (!r->submake) {
				k++;
				continue;
			}
			memset(&child, 0, sizeof(child));
			child.cwd = r->sm.dir ? joinpath(sg->cwd, r->sm.dir) : xstrdup(sg->cwd);
			child.prefix = joinprefix(sg->prefix, r->sm.dir);
			child.mode = sg->mode;
			child.wanted = sg->graph.v[i].wanted;
			addstr(&child.parents, tname);
			if (r->sm.makefile)
				child.makefile = xstrdup(r->sm.makefile);
			{
				size_t ei;

				struct Env tenv, merged;

				/* a copy, since expanding a value may update the env it reads */
				memset(&merged, 0, sizeof(merged));
				memset(&tenv, 0, sizeof(tenv));
				copyenv(&tenv, graphtargetenv(&sg->graph, &sg->graph.v[i], &merged));
				freeenv(&merged);
				for (ei = 0; ei < tenv.n; ei++) {
					const struct Var *v = &tenv.v[ei];

					if (!v->exported)
						continue;
					addexported(&child.envassigns, &tenv, sg->mode, v);
				}
				freeenv(&tenv);
			}
			addwords(&child.assigns, &r->sm.assigns);
			addwords(&child.flags, &r->sm.flags);
			addwords(&child.goals, &r->sm.goals);
			if (strcmp(child.cwd, sg->cwd) == 0 &&
			    (!child.makefile || strcmp(child.makefile, sg->makefile) == 0)) {
				int inl;

				inl = !child.assigns.n && !child.envassigns.n && !child.flags.n &&
				      inlinesubmake(&sg->graph, i, sg->prefix, &child.goals, skipmain, nmain);
				if (inl || !(child.assigns.n || child.envassigns.n || child.flags.n)) {
					freesubgraph(&child);
					if (inl)
						removerecipe(&sg->graph.v[i].recipes, k);
					else
						k++;
					continue;
				}
				if (!callsfor(sg, &child, tname)) {
					freesubgraph(&child);
					k++;
					continue;
				}
				samedir = 1;
			}
			/* the command line assignments reach a sub-make through MAKEFLAGS, as in the reference make;
			   the assignments of the recipe come last so they win, and a name the recipe sets again is
			   taken once, or every level of a makefile that calls itself adds a copy and its key never repeats */
			{
				struct StrList inherited;
				size_t j;

				memset(&inherited, 0, sizeof(inherited));
				for (j = 0; j < sg->assigns.n; j++) {
					if (!assignedin(&child.assigns, sg->assigns.v[j]))
						addstr(&inherited, sg->assigns.v[j]);
				}
				addwords(&inherited, &child.assigns);
				freestrs(&child.assigns);
				child.assigns = inherited;
			}
			rc = buildsubgraph0(&child, stack);
			/* self call with other vars, take the child rules */
			if (samedir) {
				int mine;

				mine = rc == 0 && resolvegoals(&child, child.prefix, &goals) == 0 && goals.n == 1 &&
				       strcmp(goals.v[0], tname) == 0;
				if (rc == 0)
					freestrs(&goals);
				if (!mine) {
					freesubgraph(&child);
					k++;
					continue;
				}
			}
			if (rc > 0) {
				struct SubGraph *known;

				known = sameprefix(sg->prefix, child.prefix) ? 0 : findsubgraph(&sg->graph, &child);
				if (known && sameinvocation(known, &child) && child.goals.n > 0) {
					size_t gi;
					struct Target *pt;

					removerecipe(&sg->graph.v[i].recipes, k);
					pt = findtarget(&sg->graph, tname);
					for (gi = 0; pt && gi < child.goals.n; gi++) {
						char *gname;

						gname = rebaseword(child.prefix, child.goals.v[gi]);
						if (!hasword(&pt->prereqs, gname))
							addstr(&pt->prereqs, gname);
						free(gname);
					}
					freesubgraph(&child);
					continue;
				}
				freesubgraph(&child);
				k++;
				continue;
			}
			if (rc < 0) {
				freesubgraph(&child);
				freestrs(&prevgoals);
				free(reachable);
				free(mainreach);
				return -1;
			}
			/* remove the make invocation, we replace it with a graph*/
			removerecipe(&sg->graph.v[i].recipes, k);
			if (resolvegoals(&child, child.prefix, &goals) < 0) {
				dielikemake(0, 0, "No targets", 0);
				freesubgraph(&child);
				freestrs(&prevgoals);
				free(reachable);
				free(mainreach);
				return -1;
			}
			subgraphorder(&child.graph, child.prefix, &prevgoals, sameprefix(sg->prefix, child.prefix) ? &sg->graph : 0,
			              sameprefix(sg->prefix, child.prefix) ? skipmain : 0, nmain);
			{
				struct StrList before;

				memset(&before, 0, sizeof(before));
				addwords(&before, &sg->graph.v[i].prereqs);
				if (mergechildgraph(sg, tname, &child, &goals) < 0) {
					freestrs(&before);
					freesubgraph(&child);
					freestrs(&goals);
					freestrs(&prevgoals);
					free(reachable);
					free(mainreach);
					return -1;
				}
				orderafter(&sg->graph, &before, &goals, skipmain, nmain);
				freestrs(&before);
			}
			freestrs(&prevgoals);
			prevgoals = goals;
			if (!sameprefix(sg->prefix, child.prefix))
				continue;
			freesubgraph(&child);
		}
		freestrs(&prevgoals);
	}
	free(reachable);
	free(mainreach);
	return 0;
}

static int
buildsubgraph0(struct SubGraph *sg, struct SubGraphStack *stack)
{
	struct Ast ast;
	struct Ast pre;
	struct RuleSet rs;
	char *src;
	char *path;
	char *oldcwd;
	char *key;
	int rc;
	size_t i;
	int envoverride;
	size_t nenvassigns, k, goalidx, flagidx;
	int nobuiltinrules, nobuiltinvars;
	char *makeflags;
	int havepre;
	struct StrList incdirs;

	memset(&ast, 0, sizeof(ast));
	subgraphincdirs(sg, &incdirs);
	memset(&pre, 0, sizeof(pre));
	memset(&rs, 0, sizeof(rs));
	freegraph(&sg->graph);
	memset(&sg->graph, 0, sizeof(sg->graph));
	src = 0;
	path = 0;
	oldcwd = getcwddup();
	if (chdir(sg->cwd) != 0) {
		free(oldcwd);
		return 1;
	}
	free(sg->cwd);
	sg->cwd = getcwddup();
	if (loadmakefile(sg->makefile, &path, &src) < 0) {
		chdir(oldcwd);
		free(oldcwd);
		return 1;
	}
	free(sg->makefile);
	sg->makefile = xstrdup(path);
	key = subgraphkey(sg);
	if (instack(stack, key)) {
		free(key);
		free(path);
		free(src);
		chdir(oldcwd);
		free(oldcwd);
		return 1;
	}
	pushstack(stack, key);
	free(key);
	envoverride = 0;
	for (i = 0; i < sg->flags.n; i++) {
		if (strcmp(sg->flags.v[i], "-e") == 0) {
			envoverride = 1;
			break;
		}
	}
	nenvassigns = sg->envassigns.n;
	goalidx = flagidx = (size_t)-1;
	makeflags = makeflagsline(sg);
	havepre = sg->envassigns.n || sg->assigns.n || sg->evals.n || sg->goals.n || makeflags != 0;
	if (havepre) {
		char *assignsrc;
		struct StrList allassigns;

		memset(&allassigns, 0, sizeof(allassigns));
		addwords(&allassigns, &sg->envassigns);
		addwords(&allassigns, &sg->assigns);
		if (sg->goals.n) {
			char *goals = joinstrs(&sg->goals, " ");
			char *line = cat3("MAKECMDGOALS := ", goals, "");

			goalidx = allassigns.n;
			addstr(&allassigns, line);
			free(line);
			free(goals);
		}
		if (makeflags) {
			flagidx = allassigns.n;
			addstr(&allassigns, makeflags);
			free(makeflags);
		}
		assignsrc = appendassigns(xstrdup(""), &allassigns);
		assignsrc = appendassigns(assignsrc, &sg->evals);
		freestrs(&allassigns);
		rc = parse("<command line>", assignsrc, &pre, sg->mode, &incdirs);
		free(assignsrc);
		if (rc < 0)
			goto out;
		for (i = 0, k = 0; i < pre.n; i++) {
			if (pre.v[i].kind != NODE_ASSIGN)
				continue;
			if (k == goalidx)
				pre.v[i].data.assign.origin = ORIGIN_DEFAULT;
			else if (k == flagidx)
				pre.v[i].data.assign.origin = ORIGIN_DEFAULT;
			else if (k < nenvassigns)
				pre.v[i].data.assign.origin = envoverride ? ORIGIN_ENV_OVERRIDE : ORIGIN_ENV;
			else
				pre.v[i].data.assign.origin = ORIGIN_COMMAND;
			k++;
		}
	}
	rc = parse(path, src, &ast, sg->mode, &incdirs);
	if (rc < 0)
		goto out;
	nobuiltinrules = nobuiltinvars = 0;
	for (i = 0; i < sg->flags.n; i++) {
		if (strcmp(sg->flags.v[i], "-r") == 0 || strcmp(sg->flags.v[i], "-R") == 0)
			nobuiltinrules = 1;
		if (strcmp(sg->flags.v[i], "-R") == 0)
			nobuiltinvars = 1;
	}
	rc = eval(path, &ast, havepre ? &pre : 0, envoverride, nobuiltinrules, nobuiltinvars, sg->mode, &incdirs, &rs);
	if (rc < 0)
		goto out;
	for (i = 0; i < sg->flags.n; i++) {
		if (strcmp(sg->flags.v[i], "-s") == 0)
			rs.silent = 1;
		if (strcmp(sg->flags.v[i], "-t") == 0)
			rs.touch = 1;
	}
	addwords(&sg->pending, &rs.pending);
	addwords(&sg->pendingerr, &rs.pendingerr);
	if (sg->wanted) {
		struct StrList want;

		memset(&want, 0, sizeof(want));
		addwords(&want, &sg->goals);
		addwords(&want, &sg->pending);
		rc = buildgraph(&rs, &want, &sg->graph, sg->mode);
		freestrs(&want);
	} else {
		rc = buildgraph(&rs, 0, &sg->graph, sg->mode);
	}
	if (rc < 0)
		goto out;
	/* the names are not scoped yet, so the goals are matched without the prefix */
	markwanted(sg, "");
	rc = expandgraph(&sg->graph, sg->mode);
	if (rc < 0)
		goto out;
	scopegraph(&sg->graph, sg->prefix);
	rc = expandsubgraphs(sg, stack);
	if (rc >= 0)
		markwantedtree(sg);
out:
	freestrs(&incdirs);
	freeruleset(&rs);
	freeast(&pre);
	freeast(&ast);
	free(src);
	free(path);
	popstack(stack);
	chdir(oldcwd);
	free(oldcwd);
	return rc;
}

/* the value of MAKEFLAGS for the options of sg, so a wrapper exports it without a second copy of the rules */
int
printmakeflags(const struct SubGraph *sg)
{
	char *line;

	line = makeflagsline(sg);
	printf("%s\n", line ? line + sizeof(MAKEFLAGS_PREFIX) - 1 : "");
	free(line);
	return 0;
}

int
buildsubgraph(struct SubGraph *sg)
{
	struct SubGraphStack stack;
	int rc;

	memset(&stack, 0, sizeof(stack));
	arena_init(&stack.arena, 0);
	if (!sg->cwd)
		sg->cwd = getcwddup();
	rc = buildsubgraph0(sg, &stack);
	if (rc > 0) {
		/* a failed include is left as a sub-make recipe, which reports it. nothing above the
		 * top makefile does, so the makefile named by -f is reported here, as make does. */
		fprintf(stderr, "%s: %s: %s\n", shinprogname(), sg->makefile, strerror(errno));
		fprintf(stderr, "%s: *** No rule to make target '%s'.  Stop.\n", shinprogname(), sg->makefile);
		rc = -2;
	}
	if (rc < 0) {
		while (stack.n)
			popstack(&stack);
		arena_free(&stack.arena);
		free(stack.v);
		return rc;
	}
	arena_free(&stack.arena);
	free(stack.v);
	return 0;
}

void
freesubgraph(struct SubGraph *sg)
{
	if (!sg)
		return;
	free(sg->cwd);
	sg->cwd = 0;
	free(sg->prefix);
	sg->prefix = 0;
	free(sg->makefile);
	sg->makefile = 0;
	freestrs(&sg->parents);
	freestrs(&sg->pending);
	freestrs(&sg->pendingerr);
	freestrs(&sg->envassigns);
	freestrs(&sg->assigns);
	freestrs(&sg->evals);
	freestrs(&sg->flags);
	freestrs(&sg->goals);
	freegraph(&sg->graph);
}
