#include "gnu/pattern.h"

#include <unistd.h>
#include <stdlib.h>
#include <string.h>

/*helpers for handling gnu % pattern rules*/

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

int
ispat(const char *s)
{
	return strchr(s, '%') != 0;
}

int
patmatches(const char *pat, const char *name)
{
	char *stem;

	stem = matchpat(pat, name);
	if (!stem)
		return 0;
	free(stem);
	return 1;
}

void
collectpat(struct PatRules *rules, const struct RuleNode *rule)
{
	size_t i;

	for (i = 0; i < rule->targets.n; i++) {
		struct PatRule *p;

		if (!ispat(rule->targets.v[i]))
			continue;
		rules->v = xrealloc(rules->v, (rules->n + 1) * sizeof(rules->v[0]));
		p = &rules->v[rules->n++];
		memset(p, 0, sizeof(*p));
		p->target = xstrdup(rule->targets.v[i]);
		addwords(&p->prereqs, &rule->prereqs);
		addwords(&p->order_only, &rule->order_only);
		addrecipes(&p->recipes, &rule->recipes);
	}
}

static int
pattargetexists(const struct Graph *graph, const char *name)
{
	const struct Target *t;

	if (access(name, F_OK) == 0)
		return 1;
	t = findctarget(graph, name);
	if (!t)
		return 0;
	return t->recipes.n > 0;
}

static int
patruleviable(const struct PatRule *rule, const struct Graph *graph, const char *stem)
{
	size_t i;

	for (i = 0; i < rule->prereqs.n; i++) {
		char *s;
		int ok;

		s = applystem(rule->prereqs.v[i], stem);
		ok = pattargetexists(graph, s);
		free(s);
		if (!ok)
			return 0;
	}
	return 1;
}

int
instpatrule(const struct PatRules *rules, const struct Graph *graph, struct Target *t, struct EvalCtx *ctx)
{
	size_t i, j;

	for (i = 0; i < rules->n; i++) {
		char *stem;

		stem = matchpat(rules->v[i].target, t->name);
		if (!stem)
			continue;
		if (!patruleviable(&rules->v[i], graph, stem)) {
			free(stem);
			continue;
		}
		/* prepend so $< is the pattern source, not an extra dep
		 * added by an explicit rule for the same target */
		if (rules->v[i].prereqs.n > 0) {
			size_t np = rules->v[i].prereqs.n;
			t->prereqs.v = xrealloc(t->prereqs.v,
			                        (t->prereqs.n + np) * sizeof(t->prereqs.v[0]));
			memmove(t->prereqs.v + np, t->prereqs.v,
			        t->prereqs.n * sizeof(t->prereqs.v[0]));
			for (j = 0; j < np; j++)
				t->prereqs.v[j] = applystem(rules->v[i].prereqs.v[j], stem);
			t->prereqs.n += np;
		}
		for (j = 0; j < rules->v[i].order_only.n; j++) {
			char *s;

			s = applystem(rules->v[i].order_only.v[j], stem);
			t->order_only.v = xrealloc(t->order_only.v,
			                           (t->order_only.n + 1) * sizeof(t->order_only.v[0]));
			t->order_only.v[t->order_only.n++] = s;
		}
		for (j = 0; j < rules->v[i].recipes.n; j++) {
			char *s, *vars, *exp;

			s = applystem(rules->v[i].recipes.v[j].body, stem);
			vars = expandstr(ctx, s);
			exp = expandstem(vars, stem);
			free(vars);
			free(s);
			if (!exp[0]) {
				free(exp);
				continue;
			}
			t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
			t->recipes.v[t->recipes.n].body = exp;
			t->recipes.v[t->recipes.n].silent = rules->v[i].recipes.v[j].silent;
			t->recipes.v[t->recipes.n].ignore = rules->v[i].recipes.v[j].ignore;
			t->recipes.v[t->recipes.n].recursive = rules->v[i].recipes.v[j].recursive;
			t->recipes.v[t->recipes.n].submake = rules->v[i].recipes.v[j].submake;
			copysubmake(&t->recipes.v[t->recipes.n].sm, &rules->v[i].recipes.v[j].sm);
			t->recipes.n++;
		}
		free(stem);
		return 1;
	}
	return 0;
}

void
freepatrule(struct PatRules *rules)
{
	size_t i;

	for (i = 0; i < rules->n; i++) {
		free(rules->v[i].target);
		freestrs(&rules->v[i].prereqs);
		freestrs(&rules->v[i].order_only);
		freerecipes(&rules->v[i].recipes);
	}
	free(rules->v);
	rules->v = 0;
	rules->n = 0;
}
