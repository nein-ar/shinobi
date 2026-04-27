#include "posix.h"

#include <unistd.h>
#include <stdlib.h>
#include <string.h>

extern char **environ;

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

static void
addimprecipe(struct RecipeList *recipes, const char *line)
{
	addrecipe(recipes, line);
}

static void
addimpsingle(struct SufRules *rules, const char *from, const char *const *recipev, size_t nrecipe)
{
	size_t i, k;
	struct SingleSufRule *sr;

	for (i = 0; i < rules->nsinglesuf; i++) {
		if (strcmp(rules->singlesuf[i].from, from) == 0) {
			freerecipes(&rules->singlesuf[i].recipes);
			memset(&rules->singlesuf[i].recipes, 0, sizeof(rules->singlesuf[i].recipes));
			for (k = 0; k < nrecipe; k++)
				addimprecipe(&rules->singlesuf[i].recipes, recipev[k]);
			return;
		}
	}
	rules->singlesuf = xrealloc(rules->singlesuf,
	                            (rules->nsinglesuf + 1) * sizeof(rules->singlesuf[0]));
	sr = &rules->singlesuf[rules->nsinglesuf++];
	memset(sr, 0, sizeof(*sr));
	sr->from = xstrdup(from);
	for (k = 0; k < nrecipe; k++)
		addimprecipe(&sr->recipes, recipev[k]);
}

static void
addimpdouble(struct SufRules *rules,
             const char *from,
             const char *to,
             const char *const *recipev,
             size_t nrecipe)
{
	size_t i, k;
	struct SufRule *sr;

	for (i = 0; i < rules->nsufs; i++) {
		if (strcmp(rules->sufs[i].from, from) == 0 &&
		    strcmp(rules->sufs[i].to, to) == 0) {
			freerecipes(&rules->sufs[i].recipes);
			memset(&rules->sufs[i].recipes, 0, sizeof(rules->sufs[i].recipes));
			for (k = 0; k < nrecipe; k++)
				addimprecipe(&rules->sufs[i].recipes, recipev[k]);
			return;
		}
	}
	rules->sufs = xrealloc(rules->sufs, (rules->nsufs + 1) * sizeof(rules->sufs[0]));
	sr = &rules->sufs[rules->nsufs++];
	memset(sr, 0, sizeof(*sr));
	sr->from = xstrdup(from);
	sr->to = xstrdup(to);
	for (k = 0; k < nrecipe; k++)
		addimprecipe(&sr->recipes, recipev[k]);
}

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

int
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

int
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
				val = joinstrs(&t->prereqs, " ");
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
seedenv(struct Env *env, int posix, int envoverride)
{
	size_t i;

	envsetvar(env, "CC", xstrdup("cc"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "CFLAGS", xstrdup(""), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "CXX", xstrdup("c++"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "CPP", xstrdup("$(CC) -E"), 0, ORIGIN_DEFAULT, 0);
	envsetvar(env, "FC", xstrdup("fort77"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "FFLAGS", xstrdup(""), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "AR", xstrdup("ar"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "ARFLAGS", xstrdup("-rv"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "RANLIB", xstrdup("ranlib"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "AS", xstrdup("as"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "GET", xstrdup("get"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "GFLAGS", xstrdup(""), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "LD", xstrdup("ld"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "LDFLAGS", xstrdup(""), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "LEX", xstrdup("lex"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "LFLAGS", xstrdup(""), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "SCCSFLAGS", xstrdup(""), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "SCCSGETFLAGS", xstrdup("-s"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "YACC", xstrdup("yacc"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "YFLAGS", xstrdup(""), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "SHELL", xstrdup("/bin/sh"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "MAKE", xstrdup("make"), 1, ORIGIN_DEFAULT, 0);
	envsetvar(env, "RM", xstrdup("rm -f"), 1, ORIGIN_DEFAULT, 0);
	if (posix) {
		envsetvar(env, "CC", xstrdup("c99"), 1, ORIGIN_DEFAULT, 0);
		envsetvar(env, "CFLAGS", xstrdup("-O1"), 1, ORIGIN_DEFAULT, 0);
		envsetvar(env, "FFLAGS", xstrdup("-O1"), 1, ORIGIN_DEFAULT, 0);
	}
	for (i = 0; environ && environ[i]; i++) {
		const char *eq;
		char *name;

		eq = strchr(environ[i], '=');
		if (!eq || eq == environ[i])
			continue;
		name = xstrndup(environ[i], (size_t)(eq - environ[i]));
		envsetvar(env, name, xstrdup(eq + 1), 1,
		          envoverride ? ORIGIN_ENV_OVERRIDE : ORIGIN_ENV, 0);
		free(name);
	}
}

void
imprules(struct SufRules *rules, int posix)
{
	static const char *const c_bin[] = {
	    "$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $<",
	};
	static const char *const f_bin[] = {
	    "$(FC) $(FFLAGS) $(LDFLAGS) -o $@ $<",
	};
	static const char *const sh_bin[] = {
	    "cp $< $@",
	    "chmod a+x $@",
	};
	static const char *const c_o[] = {
	    "$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<",
	};
	static const char *const c_o_posix[] = {
	    "$(CC) $(CPPFLAGS) $(CFLAGS) -c $<",
	};
	static const char *const f_o[] = {
	    "$(FC) $(FFLAGS) -c -o $@ $<",
	};
	static const char *const f_o_posix[] = {
	    "$(FC) $(FFLAGS) -c $<",
	};
	static const char *const y_o[] = {
	    "$(YACC) $(YFLAGS) $<",
	    "$(CC) $(CPPFLAGS) $(CFLAGS) -c y.tab.c",
	    "rm -f y.tab.c",
	    "mv y.tab.o $@",
	};
	static const char *const l_o[] = {
	    "$(LEX) $(LFLAGS) $<",
	    "$(CC) $(CPPFLAGS) $(CFLAGS) -c lex.yy.c",
	    "rm -f lex.yy.c",
	    "mv lex.yy.o $@",
	};
	static const char *const y_c[] = {
	    "$(YACC) $(YFLAGS) $<",
	    "mv y.tab.c $@",
	};
	static const char *const l_c[] = {
	    "$(LEX) $(LFLAGS) $<",
	    "mv lex.yy.c $@",
	};
	static const char *const suffixes[] = {
	    ".o",
	    ".c",
	    ".f",
	    ".y",
	    ".l",
	    ".sh",
	};
	struct StrList list;

	memset(&list, 0, sizeof(list));
	list.v = (char **)suffixes;
	list.n = sizeof(suffixes) / sizeof(suffixes[0]);
	addsufs(&rules->active, &list);

	addimpsingle(rules, ".c", c_bin, sizeof(c_bin) / sizeof(c_bin[0]));
	addimpsingle(rules, ".f", f_bin, sizeof(f_bin) / sizeof(f_bin[0]));
	addimpsingle(rules, ".sh", sh_bin, sizeof(sh_bin) / sizeof(sh_bin[0]));
	addimpdouble(rules, ".c", ".o",
	             posix ? c_o_posix : c_o,
	             posix ? sizeof(c_o_posix) / sizeof(c_o_posix[0]) : sizeof(c_o) / sizeof(c_o[0]));
	addimpdouble(rules, ".f", ".o",
	             posix ? f_o_posix : f_o,
	             posix ? sizeof(f_o_posix) / sizeof(f_o_posix[0]) : sizeof(f_o) / sizeof(f_o[0]));
	addimpdouble(rules, ".y", ".o", y_o, sizeof(y_o) / sizeof(y_o[0]));
	addimpdouble(rules, ".l", ".o", l_o, sizeof(l_o) / sizeof(l_o[0]));
	addimpdouble(rules, ".y", ".c", y_c, sizeof(y_c) / sizeof(y_c[0]));
	addimpdouble(rules, ".l", ".c", l_c, sizeof(l_c) / sizeof(l_c[0]));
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
            struct EvalCtx *ctx)
{
	size_t i, k;

	for (i = 0; i < rules->active.n; i++) {
		size_t j, r;

		for (j = 0; j < rules->active.n; j++) {
			for (r = 0; r < rules->nsufs; r++) {
				char *stem, *src;

				if (!sufeq(rules->sufs[r].to, rules->active.v[i]))
					continue;
				if (!sufeq(rules->sufs[r].from, rules->active.v[j]))
					continue;
				if (!matchsuf(rules->sufs[r].to, t->name, &stem))
					continue;
				src = cat3(stem, "", rules->sufs[r].from);
				if (!pathorargetexists(graph, src)) {
					free(stem);
					free(src);
					continue;
				}
				t->prereqs.v = xrealloc(t->prereqs.v, (t->prereqs.n + 1) * sizeof(t->prereqs.v[0]));
				memmove(t->prereqs.v + 1, t->prereqs.v, t->prereqs.n * sizeof(t->prereqs.v[0]));
				t->prereqs.v[0] = src;
				t->prereqs.n++;
				for (k = 0; k < rules->sufs[r].recipes.n; k++) {
					char *exp;

					exp = expandauto(rules->sufs[r].recipes.v[k].body, t, stem);
					if (!exp[0]) {
						free(exp);
						continue;
					}
					t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
					t->recipes.v[t->recipes.n].body = exp;
					t->recipes.v[t->recipes.n].silent = rules->sufs[r].recipes.v[k].silent;
					t->recipes.v[t->recipes.n].ignore = rules->sufs[r].recipes.v[k].ignore;
					t->recipes.v[t->recipes.n].recursive = rules->sufs[r].recipes.v[k].recursive;
					t->recipes.v[t->recipes.n].submake = rules->sufs[r].recipes.v[k].submake;
					copysubmake(&t->recipes.v[t->recipes.n].sm, &rules->sufs[r].recipes.v[k].sm);
					t->recipes.n++;
				}
				freeenv(&t->env);
				copyenv(&t->env, ctx->env);
				free(stem);
				return 1;
			}
		}
	}

	if (strchr(t->name, '.'))
		return 0;
	for (i = 0; i < rules->active.n; i++) {
		size_t j;

		for (j = 0; j < rules->nsinglesuf; j++) {
			char *src;

			if (!sufeq(rules->singlesuf[j].from, rules->active.v[i]))
				continue;
			src = cat3(t->name, "", rules->singlesuf[j].from);
			if (!pathorargetexists(graph, src)) {
				free(src);
				continue;
			}
			t->prereqs.v = xrealloc(t->prereqs.v, (t->prereqs.n + 1) * sizeof(t->prereqs.v[0]));
			memmove(t->prereqs.v + 1, t->prereqs.v, t->prereqs.n * sizeof(t->prereqs.v[0]));
			t->prereqs.v[0] = src;
			t->prereqs.n++;
			for (k = 0; k < rules->singlesuf[j].recipes.n; k++) {
				char *exp;

				exp = expandauto(rules->singlesuf[j].recipes.v[k].body, t, t->name);
				if (!exp[0]) {
					free(exp);
					continue;
				}
				t->recipes.v = xrealloc(t->recipes.v, (t->recipes.n + 1) * sizeof(t->recipes.v[0]));
				t->recipes.v[t->recipes.n].body = exp;
				t->recipes.v[t->recipes.n].silent = rules->singlesuf[j].recipes.v[k].silent;
				t->recipes.v[t->recipes.n].ignore = rules->singlesuf[j].recipes.v[k].ignore;
				t->recipes.v[t->recipes.n].recursive = rules->singlesuf[j].recipes.v[k].recursive;
				t->recipes.v[t->recipes.n].submake = rules->singlesuf[j].recipes.v[k].submake;
				copysubmake(&t->recipes.v[t->recipes.n].sm, &rules->singlesuf[j].recipes.v[k].sm);
				t->recipes.n++;
			}
			freeenv(&t->env);
			copyenv(&t->env, ctx->env);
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
