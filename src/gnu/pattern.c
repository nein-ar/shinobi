#include "gnu/pattern.h"

#include <unistd.h>
#include <stdlib.h>
#include <string.h>

/*helpers for handling gnu % pattern rules*/

char *
patmatchstem(const char *pat, const char *name)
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

char *
patapplystem(const char *s, const char *stem)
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

char *
patexpandstem(const char *s, const char *stem)
{
	size_t i, n, cap, len;
	char *out;

	n = strlen(s);
	cap = n + 1;
	len = 0;
	out = xmalloc(cap);
	for (i = 0; i < n; i++) {
		size_t rlen;
		char kind;

		kind = stemref(s + i, &rlen);
		if (kind) {
			char *part = autopart(stem ? stem : "", kind);
			size_t plen = strlen(part);

			if (len + plen + (n - i) + 1 > cap) {
				cap = len + plen + (n - i) + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, part, plen);
			len += plen;
			free(part);
			i += rlen - 1;
			continue;
		}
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

int
ispat(const char *s)
{
	return strchr(s, '%') != 0;
}

int
patmatches(const char *pat, const char *name)
{
	char *stem;

	stem = patmatchstem(pat, name);
	if (!stem)
		return 0;
	free(stem);
	return 1;
}

static void
freepat(struct PatRule *p)
{
	free(p->target);
	freestrs(&p->prereqs);
	freestrs(&p->order_only);
	freerecipes(&p->recipes);
}

static int
samewords(const struct StrList *have, const struct StrList *words)
{
	size_t i;

	if (have->n != words->n)
		return 0;
	for (i = 0; i < words->n; i++)
		if (strcmp(have->v[i], words->v[i]))
			return 0;
	return 1;
}

/* a pattern rule with no recipe cancels the one with its target and prerequisites, and is kept so that a
 * built-in one, which is read later, is cancelled too */
static int
cancelled(struct PatRules *rules, const char *target, const struct StrList *prereqs)
{
	size_t i;

	for (i = 0; i < rules->n; i++)
		if (!rules->v[i].recipes.n && !strcmp(rules->v[i].target, target) && samewords(&rules->v[i].prereqs, prereqs))
			return 1;
	return 0;
}

static void
droppat(struct PatRules *rules, const char *target, const struct StrList *prereqs)
{
	size_t i, n;

	for (i = n = 0; i < rules->n; i++) {
		if (!strcmp(rules->v[i].target, target) && samewords(&rules->v[i].prereqs, prereqs)) {
			freepat(&rules->v[i]);
			continue;
		}
		rules->v[n++] = rules->v[i];
	}
	rules->n = n;
}

void
collectpat(struct PatRules *rules, const struct RuleNode *rule, int builtin)
{
	size_t i;

	for (i = 0; i < rule->targets.n; i++) {
		struct PatRule *p;

		if (!ispat(rule->targets.v[i]))
			continue;
		if (builtin && cancelled(rules, rule->targets.v[i], &rule->prereqs))
			continue;
		if (!rule->recipes.n)
			droppat(rules, rule->targets.v[i], &rule->prereqs);
		rules->v = xrealloc(rules->v, (rules->n + 1) * sizeof(rules->v[0]));
		p = &rules->v[rules->n++];
		memset(p, 0, sizeof(*p));
		p->target = xstrdup(rule->targets.v[i]);
		addwords(&p->prereqs, &rule->prereqs);
		addwords(&p->order_only, &rule->order_only);
		addrecipes(&p->recipes, &rule->recipes);
		p->builtin = builtin;
		p->empty = rule->empty;
	}
}

/* make reads a suffix rule with recipes as the pattern rule it names: .c.o is %.o: %.c and .c is %: %.c.
 * as a makefile rule it comes before, and cancels, the built-in pattern of the same name */
void
collectsufpat(struct PatRules *rules, const struct RuleNode *rule)
{
	size_t i;

	if (!rule->recipes.n)
		return;
	for (i = 0; i < rule->targets.n; i++) {
		const char *t = rule->targets.v[i];
		const char *dst;
		struct PatRule *p;
		char *target, *prereq;

		if (t[0] != '.' || !t[1])
			continue;
		dst = strchr(t + 1, '.');
		if (dst) {
			char *src = xstrndup(t, (size_t)(dst - t));

			target = cat3("%", dst, "");
			prereq = cat3("%", src, "");
			free(src);
		} else {
			target = xstrdup("%");
			prereq = cat3("%", t, "");
		}
		rules->v = xrealloc(rules->v, (rules->n + 1) * sizeof(rules->v[0]));
		p = &rules->v[rules->n++];
		memset(p, 0, sizeof(*p));
		p->target = target;
		addstr(&p->prereqs, prereq);
		addrecipes(&p->recipes, &rule->recipes);
		free(prereq);
	}
}

/* "pattern dir:dir", "pattern" to forget its dirs, nothing to forget all */
void
addvpaths(struct PatRules *rules, const struct StrList *directives)
{
	size_t i, j, k;

	for (i = 0; i < directives->n; i++) {
		struct StrList words;
		struct VPath *vp;
		char *line;

		memset(&words, 0, sizeof(words));
		line = xstrdup(directives->v[i]);
		for (j = 0; line[j]; j++)
			if (line[j] == ':')
				line[j] = ' ';
		splitwords(&words, line, strlen(line));
		free(line);
		if (words.n == 0) {
			for (j = 0; j < rules->nvpath; j++) {
				free(rules->vpath[j].pattern);
				freestrs(&rules->vpath[j].dirs);
			}
			rules->nvpath = 0;
		} else if (words.n == 1) {
			for (j = 0; j < rules->nvpath; j++) {
				if (strcmp(rules->vpath[j].pattern, words.v[0]))
					continue;
				free(rules->vpath[j].pattern);
				freestrs(&rules->vpath[j].dirs);
				memmove(rules->vpath + j, rules->vpath + j + 1,
				        (rules->nvpath - j - 1) * sizeof(rules->vpath[0]));
				rules->nvpath--;
				j--;
			}
		} else {
			rules->vpath = xrealloc(rules->vpath, (rules->nvpath + 1) * sizeof(rules->vpath[0]));
			vp = &rules->vpath[rules->nvpath++];
			memset(vp, 0, sizeof(*vp));
			vp->pattern = xstrdup(words.v[0]);
			for (k = 1; k < words.n; k++)
				addstr(&vp->dirs, words.v[k]);
		}
		freestrs(&words);
	}
}

/* a name that exists here is used as it is, as make does: vpath is for what is not */
char *
vpathfind(const struct PatRules *rules, const char *name)
{
	size_t i, j;

	if (!rules || !rules->nvpath || access(name, F_OK) == 0)
		return xstrdup(name);
	for (i = 0; i < rules->nvpath; i++) {
		const struct VPath *vp = &rules->vpath[i];

		if (strcmp(vp->pattern, name) && !patmatches(vp->pattern, name))
			continue;
		for (j = 0; j < vp->dirs.n; j++) {
			char *path;

			path = cat3(vp->dirs.v[j], "/", name);
			if (access(path, F_OK) == 0)
				return path;
			free(path);
		}
	}
	return xstrdup(name);
}

static int
pattargetexists(const struct PatRules *rules, const struct Graph *graph, const char *name)
{
	const struct Target *t;
	char *found;
	int there;

	found = vpathfind(rules, name);
	there = access(found, F_OK) == 0;
	free(found);
	if (there)
		return 1;
	t = findctarget(graph, name);
	if (!t)
		return 0;
	return t->recipes.n > 0 || t->defined;
}

#define PATCHAINMAX 8

static int patruleviable(const struct PatRules *rules, const struct PatRule *rule,
                         const struct Graph *graph, const struct Target *target,
                         const char *stem, size_t depth, int chain);

/* the rules of the chain being searched, by depth, so a rule is not used twice in one chain */
static const struct PatRule *patchain[PATCHAINMAX];

/* a prerequisite that leads back to the target would make the target depend on itself, which
 * ninja reports as a cycle; the reference make drops such a pattern rule and the target stays a leaf */
static int
reachestarget(const struct Graph *graph, const char *from, const struct Target *target)
{
	const struct StrList *lists[3];
	const struct Target *f;
	size_t *stack, sp, i, k;
	char *seen;
	int found;

	f = findctarget(graph, from);
	if (!f)
		return 0;
	if (f == target)
		return 1;
	seen = xmalloc(graph->n);
	memset(seen, 0, graph->n);
	stack = xmalloc(graph->n * sizeof(stack[0]));
	sp = 0;
	seen[f - graph->v] = 1;
	stack[sp++] = f - graph->v;
	found = 0;
	while (sp > 0 && !found) {
		const struct Target *u = &graph->v[stack[--sp]];

		lists[0] = &u->prereqs;
		lists[1] = &u->impprereqs;
		lists[2] = &u->order_only;
		for (i = 0; i < 3 && !found; i++) {
			for (k = 0; k < lists[i]->n && !found; k++) {
				const struct Target *q = findctarget(graph, lists[i]->v[k]);

				if (!q)
					continue;
				if (q == target) {
					found = 1;
				} else if (!seen[q - graph->v]) {
					seen[q - graph->v] = 1;
					stack[sp++] = q - graph->v;
				}
			}
		}
	}
	free(seen);
	free(stack);
	return found;
}

/* the chain has to end in a file that exists */
static int
patbuildable(const struct PatRules *rules, const struct Graph *graph, const char *name, size_t depth)
{
	size_t i, d;
	int ok;

	if (depth >= PATCHAINMAX)
		return 0;
	ok = 0;
	for (i = 0; i < rules->n && !ok; i++) {
		char *stem;

		/* an empty rule, `%.x: ;`, makes its target with nothing to run, as make counts it */
		if (!rules->v[i].empty && (!rules->v[i].recipes.n || !rules->v[i].prereqs.n))
			continue;
		if (strcmp(rules->v[i].target, "%") == 0)
			continue;
		for (d = 0; d < depth && patchain[d] != &rules->v[i]; d++)
			;
		if (d < depth)
			continue;
		stem = patmatchstem(rules->v[i].target, name);
		if (!stem)
			continue;
		patchain[depth] = &rules->v[i];
		ok = patruleviable(rules, &rules->v[i], graph, 0, stem, depth + 1, 1);
		free(stem);
	}
	return ok;
}

static int
patruleviable(const struct PatRules *rules, const struct PatRule *rule, const struct Graph *graph,
              const struct Target *target, const char *stem, size_t depth, int chain)
{
	size_t i;

	for (i = 0; i < rule->prereqs.n; i++) {
		char *s;
		int ok;

		s = patapplystem(rule->prereqs.v[i], stem);
		if (target && reachestarget(graph, s, target)) {
			free(s);
			return 0;
		}
		/* a name that some rule of the makefile mentions is only taken as makeable in the chain pass:
		 * the first pass prefers the rules whose prerequisites exist, as make does */
		ok = pattargetexists(rules, graph, s) ||
		     (target && (hasword(&target->prereqs, s) || hasword(&target->order_only, s))) ||
		     (chain && (hasword(&graph->phony, s) || findctarget(graph, s) || patbuildable(rules, graph, s, depth)));
		free(s);
		if (!ok)
			return 0;
	}
	return 1;
}

int
instpatrule(const struct PatRules *rules, const struct Graph *graph, struct Target *t, struct EvalCtx *ctx, struct Env *global, int allow_builtin)
{
	size_t i, j;
	int chain;

	/* prefer rules whose prerequisites exist */
	for (chain = 0; chain < 2; chain++)
	for (i = 0; i < rules->n; i++) {
		char *stem;

		if ((!rules->v[i].recipes.n && !rules->v[i].empty) || (rules->v[i].builtin && !allow_builtin))
			continue;
		stem = patmatchstem(rules->v[i].target, t->name);
		if (!stem)
			continue;
		if (!patruleviable(rules, &rules->v[i], graph, t, stem, 0, chain)) {
			free(stem);
			continue;
		}
		if (rules->v[i].empty) {
			t->defined = 1;
			t->norule = 1;
			t->implicit = 1;
		}
		if (rules->v[i].empty || rules->v[i].recipes.n > 0)
			t->commands = 1;
		/* prepend so $< is the inferred pattern source, before explicit prereqs */
		if (rules->v[i].prereqs.n > 0) {
			size_t np = rules->v[i].prereqs.n;
			t->impprereqs.v = xrealloc(t->impprereqs.v,
			                           (t->impprereqs.n + np) * sizeof(t->impprereqs.v[0]));
			memmove(t->impprereqs.v + np, t->impprereqs.v,
			        t->impprereqs.n * sizeof(t->impprereqs.v[0]));
			for (j = 0; j < np; j++)
			{
				char *want = patapplystem(rules->v[i].prereqs.v[j], stem);

				t->impprereqs.v[j] = vpathfind(rules, want);
				free(want);
			}
			t->impprereqs.n += np;
		}
		for (j = 0; j < rules->v[i].order_only.n; j++) {
			char *s;

			s = patapplystem(rules->v[i].order_only.v[j], stem);
			t->order_only.v = xrealloc(t->order_only.v,
			                           (t->order_only.n + 1) * sizeof(t->order_only.v[0]));
			t->order_only.v[t->order_only.n++] = s;
		}
		if (rules->v[i].recipes.n && rules->v[i].prereqs.n > 0) {
			free(t->recipefirst);
			t->recipefirst = xstrdup(t->impprereqs.v[0]);
		}
		for (j = 0; j < rules->v[i].recipes.n; j++) {
			char *exp;

			exp = patexpandstem(rules->v[i].recipes.v[j].body, stem);
			if (!exp[0]) {
				free(exp);
				continue;
			}
			t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
			t->recipes.v[t->recipes.n].body = exp;
			t->recipes.v[t->recipes.n].prefix = 0;
			t->recipes.v[t->recipes.n].silent = rules->v[i].recipes.v[j].silent;
			t->recipes.v[t->recipes.n].where = rules->v[i].recipes.v[j].where ? xstrdup(rules->v[i].recipes.v[j].where) : 0;
			t->recipes.v[t->recipes.n].ignore = rules->v[i].recipes.v[j].ignore;
			t->recipes.v[t->recipes.n].recursive = rules->v[i].recipes.v[j].recursive;
			t->recipes.v[t->recipes.n].submake = rules->v[i].recipes.v[j].submake;
			copysubmake(&t->recipes.v[t->recipes.n].sm, &rules->v[i].recipes.v[j].sm);
			t->recipes.n++;
		}
		freeenv(&t->env);
		envdelta(&t->env, global, ctx->env);
		free(stem);
		return 1;
	}
	return 0;
}

void
freepatrule(struct PatRules *rules)
{
	size_t i;

	for (i = 0; i < rules->n; i++)
		freepat(&rules->v[i]);
	free(rules->v);
	rules->v = 0;
	rules->n = 0;
	for (i = 0; i < rules->nvpath; i++) {
		free(rules->vpath[i].pattern);
		freestrs(&rules->vpath[i].dirs);
	}
	free(rules->vpath);
	rules->vpath = 0;
	rules->nvpath = 0;
}
