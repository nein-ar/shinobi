#include "posix.h"

#include <unistd.h>
#include <stdlib.h>
#include <string.h>

static int
pathorargetexists(const struct Graph *graph, const char *name)
{
	size_t i;

	for (i = 0; i < graph->n; i++) {
		if (strcmp(graph->v[i].name, name) == 0)
			return 1;
	}
	return access(name, F_OK) == 0;
}

static int
issuf(const char *s, char **from, char **to)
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

static int
issinglesuf(const char *s, char **from)
{
	if (!s || s[0] != '.')
		return 0;
	if (!s[1] || strchr(s + 1, '.'))
		return 0;
	*from = xstrdup(s);
	return 1;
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

static char *
joinprereqs(const struct Target *t)
{
	size_t i;
	char *joined, *next;

	joined = xstrdup("");
	for (i = 0; i < t->prereqs.n; i++) {
		next = joined[0] ? cat3(joined, " ", t->prereqs.v[i]) : xstrdup(t->prereqs.v[i]);
		free(joined);
		joined = next;
	}
	return joined;
}

/*
 * expand automatic variables like so:
 *   $@  target
 *   $<  first prereq
 *   $^  all prereqs
 *   $+  all prereqs
 *   $?  all prereqs, let ninja decide
 *   $*  stem
 *   $$  literal $
 *
 *  this turns them into concrete strings,
 *  later during ninja generation
 *  translateauto() turns any remaining ones
 *  into ninja variables if possible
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
				val = t->prereqs.n > 0 ? t->prereqs.v[0] : "";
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

void
seedenv(struct Env *env)
{
	envsetvar(env, "CC", xstrdup("cc"), 1);
	envsetvar(env, "CFLAGS", xstrdup(""), 1);
	envsetvar(env, "CXX", xstrdup("c++"), 1);
	envsetvar(env, "CPP", xstrdup("$(CC) -E"), 0);
	envsetvar(env, "AR", xstrdup("ar"), 1);
	envsetvar(env, "ARFLAGS", xstrdup("-rv"), 1);
	envsetvar(env, "AS", xstrdup("as"), 1);
	envsetvar(env, "GET", xstrdup("get"), 1);
	envsetvar(env, "GFLAGS", xstrdup(""), 1);
	envsetvar(env, "LD", xstrdup("ld"), 1);
	envsetvar(env, "LDFLAGS", xstrdup(""), 1);
	envsetvar(env, "LEX", xstrdup("lex"), 1);
	envsetvar(env, "LFLAGS", xstrdup(""), 1);
	envsetvar(env, "SCCSFLAGS", xstrdup(""), 1);
	envsetvar(env, "SCCSGETFLAGS", xstrdup("-s"), 1);
	envsetvar(env, "YACC", xstrdup("yacc"), 1);
	envsetvar(env, "YFLAGS", xstrdup(""), 1);
	envsetvar(env, "SHELL", xstrdup("/bin/sh"), 1);
}

int
collectsufrule(struct SufRules *rules, const struct RuleNode *rule)
{
	char *from, *to;

	if (rule->targets.n != 1 || rule->prereqs.n != 0 || rule->order_only.n != 0)
		return 0;
	if (issinglesuf(rule->targets.v[0], &from)) {
		size_t k;
		struct SingleSufRule *sr;

		for (k = 0; k < rules->nsinglesuf; k++) {
			if (strcmp(rules->singlesuf[k].from, from) == 0) {
				free(from);
				freerecipes(&rules->singlesuf[k].recipes);
				memset(&rules->singlesuf[k].recipes, 0, sizeof(rules->singlesuf[k].recipes));
				addrecipes(&rules->singlesuf[k].recipes, &rule->recipes);
				return 1;
			}
		}
		rules->singlesuf = xrealloc(rules->singlesuf,
		                            (rules->nsinglesuf + 1) * sizeof(rules->singlesuf[0]));
		sr = &rules->singlesuf[rules->nsinglesuf++];
		memset(sr, 0, sizeof(*sr));
		sr->from = from;
		addrecipes(&sr->recipes, &rule->recipes);
		return 1;
	}
	if (!issuf(rule->targets.v[0], &from, &to))
		return 0;
	{
		size_t k;

		for (k = 0; k < rules->nsufs; k++) {
			if (strcmp(rules->sufs[k].from, from) == 0 &&
			    strcmp(rules->sufs[k].to, to) == 0) {
				free(from);
				free(to);
				freerecipes(&rules->sufs[k].recipes);
				memset(&rules->sufs[k].recipes, 0, sizeof(rules->sufs[k].recipes));
				addrecipes(&rules->sufs[k].recipes, &rule->recipes);
				return 1;
			}
		}
	}
	rules->sufs = xrealloc(rules->sufs, (rules->nsufs + 1) * sizeof(rules->sufs[0]));
	memset(&rules->sufs[rules->nsufs], 0, sizeof(rules->sufs[rules->nsufs]));
	rules->sufs[rules->nsufs].from = from;
	rules->sufs[rules->nsufs].to = to;
	addrecipes(&rules->sufs[rules->nsufs].recipes, &rule->recipes);
	rules->nsufs++;
	return 1;
}

int
instsufrule(const struct SufRules *rules,
            const struct Graph *graph,
            struct Target *t,
            struct Env *env)
{
	size_t i, k;

	for (i = 0; i < rules->nsufs; i++) {
		char *stem, *src;

		if (!matchsuf(rules->sufs[i].to, t->name, &stem))
			continue;
		src = cat3(stem, "", rules->sufs[i].from);
		t->prereqs.v = xrealloc(t->prereqs.v, (t->prereqs.n + 1) * sizeof(t->prereqs.v[0]));
		memmove(t->prereqs.v + 1, t->prereqs.v, t->prereqs.n * sizeof(t->prereqs.v[0]));
		t->prereqs.v[0] = src;
		t->prereqs.n++;
		for (k = 0; k < rules->sufs[i].recipes.n; k++) {
			char *vars, *exp;

			vars = expandstr(env, rules->sufs[i].recipes.v[k]);
			exp = expandauto(vars, t, stem);
			free(vars);
			if (!exp[0]) {
				free(exp);
				continue;
			}
			t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
			t->recipes.v[t->recipes.n++] = exp;
		}
		free(stem);
		return 1;
	}

	if (strchr(t->name, '.'))
		return 0;
	for (i = 0; i < rules->nsinglesuf; i++) {
		char *src;

		src = cat3(t->name, "", rules->singlesuf[i].from);
		if (!pathorargetexists(graph, src)) {
			free(src);
			continue;
		}
		t->prereqs.v = xrealloc(t->prereqs.v, (t->prereqs.n + 1) * sizeof(t->prereqs.v[0]));
		memmove(t->prereqs.v + 1, t->prereqs.v, t->prereqs.n * sizeof(t->prereqs.v[0]));
		t->prereqs.v[0] = src;
		t->prereqs.n++;
		for (k = 0; k < rules->singlesuf[i].recipes.n; k++) {
			char *vars, *exp;

			vars = expandstr(env, rules->singlesuf[i].recipes.v[k]);
			exp = expandauto(vars, t, t->name);
			free(vars);
			if (!exp[0]) {
				free(exp);
				continue;
			}
			t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
			t->recipes.v[t->recipes.n++] = exp;
		}
		return 1;
	}
	return 0;
}

void
freesufrules(struct SufRules *rules)
{
	size_t i;

	for (i = 0; i < rules->nsinglesuf; i++) {
		free(rules->singlesuf[i].from);
		freerecipes(&rules->singlesuf[i].recipes);
	}
	for (i = 0; i < rules->nsufs; i++) {
		free(rules->sufs[i].from);
		free(rules->sufs[i].to);
		freerecipes(&rules->sufs[i].recipes);
	}
	free(rules->singlesuf);
	free(rules->sufs);
	rules->singlesuf = 0;
	rules->nsinglesuf = 0;
	rules->sufs = 0;
	rules->nsufs = 0;
}
