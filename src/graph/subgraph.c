#include "internal.h"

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
resolvegoals(const struct SubGraph *sg, struct StrList *out)
{
	const struct Target *t;

	memset(out, 0, sizeof(*out));
	if (sg->goals.n) {
		size_t i;

		for (i = 0; i < sg->goals.n; i++) {
			char *name;

			name = rebaseword(sg->prefix, sg->goals.v[i]);
			addstr(out, name);
			free(name);
		}
		return 0;
	}
	t = defaulttarget(&sg->graph, sg->prefix);
	if (t) {
		addstr(out, t->name);
		return 0;
	}
	fprintf(stderr, "submake has no default target\n");
	return -1;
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
		if (graph->v[i].defined || graph->v[i].recipes.n > 0)
			graph->v[i].owner = xstrdup(prefix);
		else
			graph->v[i].owner = 0;
		scopelist(&graph->v[i].prereqs, prefix);
		scopelist(&graph->v[i].order_only, prefix);
		scoperecipes(&graph->v[i].recipes, prefix);
	}
}

static int
mergetarget(struct Graph *graph, const struct Target *src)
{
	struct Target *dst;

	dst = findtarget(graph, src->name);
	if (!dst) {
		graph->v = xrealloc(graph->v, (graph->n + 1) * sizeof(graph->v[0]));
		dst = &graph->v[graph->n++];
		memset(dst, 0, sizeof(*dst));
		dst->name = src->name;
		if (src->owner)
			dst->owner = xstrdup(src->owner);
	} else if (!dst->owner && src->owner) {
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
	if (src->defined)
		dst->dcolon = src->dcolon;
	addwords(&dst->prereqs, &src->prereqs);
	addwords(&dst->order_only, &src->order_only);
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

/* in make, recursive make calls run sequentially*/
static void
subgraphorder(struct Graph *graph, const char *owner, const struct StrList *prev)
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
		for (j = 0; j < prev->n; j++) {
			if (!hasword(&t->order_only, prev->v[j]))
				addstr(&t->order_only, prev->v[j]);
		}
	}
}

static struct SubGraph *
findgraphsub(struct Graph *graph, const char *prefix)
{
	size_t i;

	for (i = 0; i < graph->nsubs; i++) {
		if (sameprefix(graph->subs[i].prefix, prefix))
			return &graph->subs[i];
	}
	return 0;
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

static int
mergechildgraph(struct SubGraph *parent,
                const char *tname,
                struct SubGraph *child,
                const struct StrList *goals)
{
	struct SubGraph *known;
	struct Target *t;
	size_t i;

	known = sameprefix(parent->prefix, child->prefix) ? 0 : findgraphsub(&parent->graph, child->prefix);
	if (known && !sameinvocation(known, child)) {
		fprintf(stderr, "multiple incompatible subgraphs map to %s/build.ninja\n",
		        child->prefix ? child->prefix : ".");
		return -1;
	}
	if (!known) {
		for (i = 0; i < child->graph.n; i++) {
			if (mergetarget(&parent->graph, &child->graph.v[i]) < 0)
				return -1;
		}
	}
	t = findtarget(&parent->graph, tname);
	if (!t) {
		fprintf(stderr, "lost parent target `%s' while expanding submake\n", tname);
		return -1;
	}
	for (i = 0; i < goals->n; i++) {
		if (!hasword(&t->prereqs, goals->v[i]))
			addstr(&t->prereqs, goals->v[i]);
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

static int buildsubgraph0(struct SubGraph *sg, struct SubGraphStack *stack);

static int
expandsubgraphs(struct SubGraph *sg, struct SubGraphStack *stack)
{
	size_t i;

	for (i = 0; i < sg->graph.n; i++) {
		size_t k;
		const char *tname;
		struct StrList prevgoals;

		memset(&prevgoals, 0, sizeof(prevgoals));
		tname = sg->graph.v[i].name;
		for (k = 0; k < sg->graph.v[i].recipes.n;) {
			struct Recipe *r;
			struct SubGraph child;
			struct StrList goals;
			int rc;

			r = &sg->graph.v[i].recipes.v[k];
			if (!r->submake) {
				k++;
				continue;
			}
			memset(&child, 0, sizeof(child));
			child.cwd = r->sm.dir ? joinpath(sg->cwd, r->sm.dir) : xstrdup(sg->cwd);
			child.prefix = joinprefix(sg->prefix, r->sm.dir);
			addstr(&child.parents, tname);
			if (r->sm.makefile)
				child.makefile = xstrdup(r->sm.makefile);
			addwords(&child.assigns, &r->sm.assigns);
			addwords(&child.flags, &r->sm.flags);
			addwords(&child.goals, &r->sm.goals);
			if (strcmp(child.cwd, sg->cwd) == 0 &&
			    (!child.makefile || strcmp(child.makefile, sg->makefile) == 0)) {
				fprintf(stderr, "cannot expand recursive submake graph: %s\n",
				        r->body);
				freesubgraph(&child);
				freestrs(&prevgoals);
				return -1;
			}
			rc = buildsubgraph0(&child, stack);
			if (rc > 0) {
				freesubgraph(&child);
				k++;
				continue;
			}
			if (rc < 0) {
				freesubgraph(&child);
				freestrs(&prevgoals);
				return -1;
			}
			/* remove the make invocation, we replace it with a graph*/
			removerecipe(&sg->graph.v[i].recipes, k);
			if (resolvegoals(&child, &goals) < 0) {
				freesubgraph(&child);
				freestrs(&prevgoals);
				return -1;
			}
			subgraphorder(&child.graph, child.prefix, &prevgoals);
			if (mergechildgraph(sg, tname, &child, &goals) < 0) {
				freesubgraph(&child);
				freestrs(&goals);
				freestrs(&prevgoals);
				return -1;
			}
			freestrs(&prevgoals);
			prevgoals = goals;
			if (!sameprefix(sg->prefix, child.prefix))
				continue;
			freesubgraph(&child);
		}
		freestrs(&prevgoals);
	}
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

	memset(&ast, 0, sizeof(ast));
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
	if (sg->assigns.n) {
		char *assignsrc;

		assignsrc = appendassigns(xstrdup(""), &sg->assigns);
		rc = parse("<command line>", assignsrc, &pre);
		free(assignsrc);
		if (rc < 0) {
			if (rc != -2)
				fprintf(stderr, "parse error in command line assignments\n");
			goto out;
		}
		for (i = 0; i < pre.n; i++) {
			if (pre.v[i].kind == NODE_ASSIGN)
				pre.v[i].data.assign.origin = ORIGIN_COMMAND;
		}
	}
	rc = parse(path, src, &ast);
	if (rc < 0) {
		if (rc != -2)
			fprintf(stderr, "parse error in %s/%s\n", sg->cwd, path);
		goto out;
	}
	rc = eval(&ast, sg->assigns.n ? &pre : 0, envoverride, &rs);
	if (rc < 0) {
		fprintf(stderr, "eval error in %s/%s\n", sg->cwd, path);
		goto out;
	}
	rc = buildgraph(&rs, &sg->graph);
	if (rc < 0) {
		fprintf(stderr, "graph error in %s/%s\n", sg->cwd, path);
		goto out;
	}
	rc = expandgraph(&sg->graph);
	if (rc < 0) {
		fprintf(stderr, "expand error in %s/%s\n", sg->cwd, path);
		goto out;
	}
	scopegraph(&sg->graph, sg->prefix);
	rc = expandsubgraphs(sg, stack);
out:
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
	freestrs(&sg->assigns);
	freestrs(&sg->flags);
	freestrs(&sg->goals);
	freegraph(&sg->graph);
}
