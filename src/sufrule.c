#include "posix.h"

#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char **environ;

static int matchsuf(const char *suf, const char *name, char **stem);

static int
sufeq(const char *a, const char *b)
{
	return strcmp(a, b) == 0;
}

static int
sufidx(const struct SuffixList *list, const char *suf)
{
	size_t i;

	for (i = 0; i < list->n; i++) {
		if (sufeq(list->v[i], suf))
			return (int)i;
	}
	return -1;
}

static int
sufactive(const struct SuffixList *list, const char *suf)
{
	return sufidx(list, suf) >= 0;
}

/* $* of an explicit rule: the name before its last dot, when the part from that dot is a known suffix.
 * the last dot of the whole name counts, so a dot in a directory gives no stem */
char *
explicitstem(const struct SuffixList *list, const char *name)
{
	const char *dot;

	dot = strrchr(name, '.');
	if (!dot || dot == name || sufidx(list, dot) < 0)
		return 0;
	return xstrndup(name, (size_t)(dot - name));
}

static int
pathorargetexists(const struct Graph *graph, const char *name)
{
	const struct Target *t;

	t = findctarget(graph, name);
	if (t && (t->defined || t->recipes.n > 0 || totalprereqs(t) > 0))
		return 1;
	return access(name, F_OK) == 0;
}

/* do multi layer suf rule inference: check whether a missing suffix rule
 * source can be created by another suffix rule or suffix rule chain, so
 * we can infer things like .ssa -> .s -> .o without inventing fkae prereqs 
 * such as all.scd. (examples from hare compiler makefile which makes 
 * quite heavy use of this) */
static int
sufbuildable(const struct SufRules *rules, const struct Graph *graph, const char *name, size_t depth)
{
	size_t i;

	if (pathorargetexists(graph, name))
		return 1;
	if (depth > rules->active.n + rules->nsufs + rules->nsinglesuf)
		return 0;

	for (i = 0; i < rules->nsufs; i++) {
		size_t j;
		char *stem;

		if (sufidx(&rules->active, rules->sufs[i].to) < 0 ||
		    sufidx(&rules->active, rules->sufs[i].from) < 0)
			continue;
		if (!matchsuf(rules->sufs[i].to, name, &stem))
			continue;
		j = strlen(stem);
		free(stem);
		{
			char *src;
			int ok;

			src = xmalloc(j + strlen(rules->sufs[i].from) + 1);
			memcpy(src, name, j);
			strcpy(src + j, rules->sufs[i].from);
			ok = sufbuildable(rules, graph, src, depth + 1);
			free(src);
			if (ok)
				return 1;
		}
	}

	if (strchr(name, '.'))
		return 0;
	for (i = 0; i < rules->nsinglesuf; i++) {
		char *src;
		int ok;

		if (sufidx(&rules->active, rules->singlesuf[i].from) < 0)
			continue;
		src = cat3(name, "", rules->singlesuf[i].from);
		ok = sufbuildable(rules, graph, src, depth + 1);
		free(src);
		if (ok)
			return 1;
	}
	return 0;
}

/* a rule named by two of the listed suffixes, as make splits it: either may
 * hold a dot of its own, .cc.opt.o. with no list, or none that fits, the two
 * are single extensions */
int
issuf(const struct SuffixList *list, const char *s, char **from, char **to)
{
	const char *mid;

	if (!s || s[0] != '.' || strchr(s, '/'))
		return 0;
	for (mid = list ? strchr(s + 1, '.') : 0; mid; mid = strchr(mid + 1, '.')) {
		char *head = xstrndup(s, (size_t)(mid - s));

		if (sufactive(list, head) && sufactive(list, mid)) {
			*from = head;
			*to = xstrdup(mid);
			return 1;
		}
		free(head);
	}
	mid = strchr(s + 1, '.');
	if (!mid || mid == s + 1 || !mid[1] || strchr(mid + 1, '.'))
		return 0;
	*from = xstrndup(s, (size_t)(mid - s));
	*to = xstrdup(mid);
	return 1;
}

int
issinglesuf(const char *s, char **from)
{
	if (!s || s[0] != '.' || strchr(s, '/'))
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

/*
 * expand automatic variables like so:
 *   $@  target
 *   $<  first prereq
 *   $^  all prereqs
 *   $+  all prereqs
 *   $?  left for expandgraph, the shell has to pick the newer prereqs
 *   $*  stem
 *   $$  literal $
 *
 *  this turns them into concrete strings.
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
				val = firstprereq(t);
				if (!val)
					val = "";
			} else if (s[i + 1] == '^' || s[i + 1] == '+') {
				val = joinallprereqs(t, " ");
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


int
issufrule(const struct RuleNode *rule)
{
	return rule->targets.n == 1 && strcmp(rule->targets.v[0], ".SUFFIXES") == 0;
}

void
addsufs(struct SuffixList *list, const struct StrList *sufs)
{
	size_t i;

	for (i = 0; i < sufs->n; i++) {
		if (sufactive(list, sufs->v[i]))
			continue;
		list->v = xrealloc(list->v, (list->n + 1) * sizeof(list->v[0]));
		list->v[list->n++] = xstrdup(sufs->v[i]);
	}
}

void
clearsufs(struct SuffixList *list)
{
	size_t i;

	for (i = 0; i < list->n; i++)
		free(list->v[i]);
	free(list->v);
	list->v = 0;
	list->n = 0;
}

int
collectsufrule(struct SufRules *rules, const struct RuleNode *rule, int builtin)
{
	size_t i;

	if (rule->targets.n == 0 || rule->prereqs.n != 0 || rule->order_only.n != 0)
		return 0;
	for (i = 0; i < rule->targets.n; i++) {
		char *from, *to;

		if (issinglesuf(rule->targets.v[i], &from)) {
			free(from);
			continue;
		}
		if (issuf(&rules->active, rule->targets.v[i], &from, &to)) {
			free(from);
			free(to);
			continue;
		}
		return 0;
	}
	for (i = 0; i < rule->targets.n; i++) {
		char *from, *to;
		size_t k;

		if (issinglesuf(rule->targets.v[i], &from)) {
			struct SingleSufRule *sr;

			for (k = 0; k < rules->nsinglesuf; k++) {
				if (strcmp(rules->singlesuf[k].from, from) == 0) {
					free(from);
					freerecipes(&rules->singlesuf[k].recipes);
					memset(&rules->singlesuf[k].recipes, 0, sizeof(rules->singlesuf[k].recipes));
					addrecipes(&rules->singlesuf[k].recipes, &rule->recipes);
					rules->singlesuf[k].builtin = builtin;
					goto next_target;
				}
			}
			rules->singlesuf = xrealloc(rules->singlesuf,
			                            (rules->nsinglesuf + 1) * sizeof(rules->singlesuf[0]));
			sr = &rules->singlesuf[rules->nsinglesuf++];
			memset(sr, 0, sizeof(*sr));
			sr->from = from;
			addrecipes(&sr->recipes, &rule->recipes);
			sr->builtin = builtin;
			continue;
		}
		issuf(&rules->active, rule->targets.v[i], &from, &to);

		for (k = 0; k < rules->nsufs; k++) {
			if (strcmp(rules->sufs[k].from, from) == 0 &&
			    strcmp(rules->sufs[k].to, to) == 0) {
				free(from);
				free(to);
				freerecipes(&rules->sufs[k].recipes);
				memset(&rules->sufs[k].recipes, 0, sizeof(rules->sufs[k].recipes));
				addrecipes(&rules->sufs[k].recipes, &rule->recipes);
				rules->sufs[k].builtin = builtin;
				goto next_target;
			}
		}
		rules->sufs = xrealloc(rules->sufs, (rules->nsufs + 1) * sizeof(rules->sufs[0]));
		memset(&rules->sufs[rules->nsufs], 0, sizeof(rules->sufs[rules->nsufs]));
		rules->sufs[rules->nsufs].from = from;
		rules->sufs[rules->nsufs].to = to;
		addrecipes(&rules->sufs[rules->nsufs].recipes, &rule->recipes);
		rules->sufs[rules->nsufs].builtin = builtin;
		rules->nsufs++;
	next_target:
		;
	}
	return 1;
}

int
instsufrule(const struct SufRules *rules,
            const struct Graph *graph,
            struct Target *t,
            struct EvalCtx *ctx,
            struct Env *global,
            int allow_builtin)
{
	size_t i, k;

	for (i = 0; i < rules->active.n; i++) {
		size_t j, r;

		for (j = 0; j < rules->active.n; j++) {
			for (r = 0; r < rules->nsufs; r++) {
				char *stem, *src;
				int exists;

				if (rules->sufs[r].builtin && !allow_builtin)
					continue;
				if (!sufeq(rules->sufs[r].to, rules->active.v[i]))
					continue;
				if (!sufeq(rules->sufs[r].from, rules->active.v[j]))
					continue;
				if (!matchsuf(rules->sufs[r].to, t->name, &stem))
					continue;
				src = cat3(stem, "", rules->sufs[r].from);
				exists = pathorargetexists(graph, src);
				if (!exists && !sufbuildable(rules, graph, src, 0)) {
					free(stem);
					free(src);
					continue;
				}
				if (!hasword(&t->impprereqs, src)) {
					t->impprereqs.v = xrealloc(t->impprereqs.v,
					                            (t->impprereqs.n + 1) * sizeof(t->impprereqs.v[0]));
					memmove(t->impprereqs.v + 1, t->impprereqs.v,
					        t->impprereqs.n * sizeof(t->impprereqs.v[0]));
					t->impprereqs.v[0] = src;
					t->impprereqs.n++;
				} else {
					free(src);
				}
				(void)exists;
				for (k = 0; k < rules->sufs[r].recipes.n; k++) {
					char *exp;

					exp = expandauto(rules->sufs[r].recipes.v[k].body, t, stem);
					if (!exp[0]) {
						free(exp);
						continue;
					}
					t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
					t->recipes.v[t->recipes.n].body = exp;
					t->recipes.v[t->recipes.n].prefix = 0;
					t->recipes.v[t->recipes.n].silent = rules->sufs[r].recipes.v[k].silent;
					t->recipes.v[t->recipes.n].where = rules->sufs[r].recipes.v[k].where ? xstrdup(rules->sufs[r].recipes.v[k].where) : 0;
					t->recipes.v[t->recipes.n].ignore = rules->sufs[r].recipes.v[k].ignore;
					t->recipes.v[t->recipes.n].recursive = rules->sufs[r].recipes.v[k].recursive;
					t->recipes.v[t->recipes.n].submake = rules->sufs[r].recipes.v[k].submake;
					copysubmake(&t->recipes.v[t->recipes.n].sm, &rules->sufs[r].recipes.v[k].sm);
					t->recipes.n++;
				}
				freeenv(&t->env);
				envdelta(&t->env, global, ctx->env);
				free(stem);
				return 1;
			}
		}
	}

	for (i = 0; i < rules->active.n; i++) {
		size_t j;

		for (j = 0; j < rules->nsinglesuf; j++) {
			char *src;
			int exists;

			if (rules->singlesuf[j].builtin && !allow_builtin)
				continue;
			if (!sufeq(rules->singlesuf[j].from, rules->active.v[i]))
				continue;
			src = cat3(t->name, "", rules->singlesuf[j].from);
			exists = pathorargetexists(graph, src);
			if (!exists && !sufbuildable(rules, graph, src, 0)) {
				free(src);
				continue;
			}
			if (!hasword(&t->impprereqs, src)) {
				t->impprereqs.v = xrealloc(t->impprereqs.v,
				                            (t->impprereqs.n + 1) * sizeof(t->impprereqs.v[0]));
				memmove(t->impprereqs.v + 1, t->impprereqs.v,
				        t->impprereqs.n * sizeof(t->impprereqs.v[0]));
				t->impprereqs.v[0] = src;
				t->impprereqs.n++;
			} else {
				free(src);
			}
			(void)exists;
			for (k = 0; k < rules->singlesuf[j].recipes.n; k++) {
				char *exp;

				exp = expandauto(rules->singlesuf[j].recipes.v[k].body, t, t->name);
				if (!exp[0]) {
					free(exp);
					continue;
				}
				t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
				t->recipes.v[t->recipes.n].body = exp;
				t->recipes.v[t->recipes.n].prefix = 0;
				t->recipes.v[t->recipes.n].silent = rules->singlesuf[j].recipes.v[k].silent;
				t->recipes.v[t->recipes.n].where = rules->singlesuf[j].recipes.v[k].where ? xstrdup(rules->singlesuf[j].recipes.v[k].where) : 0;
				t->recipes.v[t->recipes.n].ignore = rules->singlesuf[j].recipes.v[k].ignore;
				t->recipes.v[t->recipes.n].recursive = rules->singlesuf[j].recipes.v[k].recursive;
				t->recipes.v[t->recipes.n].submake = rules->singlesuf[j].recipes.v[k].submake;
				copysubmake(&t->recipes.v[t->recipes.n].sm, &rules->singlesuf[j].recipes.v[k].sm);
				t->recipes.n++;
			}
			freeenv(&t->env);
			envdelta(&t->env, global, ctx->env);
			return 1;
		}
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
	clearsufs(&rules->active);
	free(rules->singlesuf);
	free(rules->sufs);
	rules->singlesuf = 0;
	rules->nsinglesuf = 0;
	rules->sufs = 0;
	rules->nsufs = 0;
}
