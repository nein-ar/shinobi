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
			} else if (s[i + 1] == '^' || s[i + 1] == '+' || s[i + 1] == '?') {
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

/* rules shared by all dialects except the .c.o rule, which differs */
#define IMPRULES_COMMON \
	".c:\n" \
	"\t$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $<\n" \
	".sh:\n" \
	"\tcp $< $@\n" \
	"\tchmod a+x $@\n" \
	".y.o:\n" \
	"\t$(YACC) $(YFLAGS) $<\n" \
	"\t$(CC) $(CPPFLAGS) $(CFLAGS) -c y.tab.c\n" \
	"\trm -f y.tab.c\n" \
	"\tmv y.tab.o $@\n" \
	".l.o:\n" \
	"\t$(LEX) $(LFLAGS) $<\n" \
	"\t$(CC) $(CPPFLAGS) $(CFLAGS) -c lex.yy.c\n" \
	"\trm -f lex.yy.c\n" \
	"\tmv lex.yy.o $@\n" \
	".y.c:\n" \
	"\t$(YACC) $(YFLAGS) $<\n" \
	"\tmv y.tab.c $@\n" \
	".l.c:\n" \
	"\t$(LEX) $(LFLAGS) $<\n" \
	"\tmv lex.yy.c $@\n"

/* posix 2008 includes fortran; posix 2024 dropped it */
#define IMPRULES_POSIX_2008 \
	".SUFFIXES: .o .c .f .y .l .sh\n" \
	IMPRULES_COMMON \
	".f:\n" \
	"\t$(FC) $(FFLAGS) $(LDFLAGS) -o $@ $<\n" \
	".c.o:\n" \
	"\t$(CC) $(CFLAGS) -c $<\n" \
	".f.o:\n" \
	"\t$(FC) $(FFLAGS) -c $<\n"

#define IMPRULES_POSIX_2024 \
	".SUFFIXES: .o .c .y .l .sh\n" \
	IMPRULES_COMMON \
	".c.o:\n" \
	"\t$(CC) $(CFLAGS) -c $<\n"

#define IMPRULES_GNU \
	".SUFFIXES: .o .c .f .y .l .sh\n" \
	IMPRULES_COMMON \
	".f:\n" \
	"\t$(FC) $(FFLAGS) $(LDFLAGS) -o $@ $<\n" \
	".c.o:\n" \
	"\t$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<\n" \
	".f.o:\n" \
	"\t$(FC) $(FFLAGS) -c -o $@ $<\n"

static int
loadimprules(struct SufRules *rules, const char *src)
{
	struct Ast ast;
	size_t i;
	int rc;

	rc = parse("<built-in-rules>", src, &ast);
	if (rc < 0)
		return -1;
	for (i = 0; i < ast.n; i++) {
		struct Node *node = &ast.v[i];

		if (node->kind != NODE_RULE)
			continue;
		if (issufrule(&node->data.rule)) {
			addsufs(&rules->active, &node->data.rule.prereqs);
			continue;
		}
		(void)collectsufrule(rules, &node->data.rule);
	}
	freeast(&ast);
	return 0;
}

void
seedenv(struct Env *env, int posix, int envoverride, enum ShinMode mode)
{
	char *cwd;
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
	cwd = getcwddup();
	/*TODO: do this properly, this only expands at evaluation time,
	 * unsure about behaviour under directory change condition or 
	 * in submakes. should work for most simple cases. */
	envsetvar(env, "CURDIR", cwd, 1, ORIGIN_FILE, 0);
	if (posix || mode != MODE_GNU) {
		const char *cc = "c99";

		if (mode == MODE_POSIX_2024)
			cc = "c17";
		envsetvar(env, "CC", xstrdup(cc), 1, ORIGIN_DEFAULT, 0);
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
imprules(struct SufRules *rules, int posix, enum ShinMode mode)
{
	const char *src;

	if (mode == MODE_POSIX_2024)
		src = IMPRULES_POSIX_2024;
	else if (mode == MODE_POSIX_2008 || posix)
		src = IMPRULES_POSIX_2008;
	else
		src = IMPRULES_GNU;
	if (loadimprules(rules, src) < 0) {
		fprintf(stderr, "failed to load built-in implicit rules\n");
		exit(1);
	}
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
	size_t i;

	if (rule->targets.n == 0 || rule->prereqs.n != 0 || rule->order_only.n != 0)
		return 0;
	for (i = 0; i < rule->targets.n; i++) {
		char *from, *to;

		if (issinglesuf(rule->targets.v[i], &from)) {
			free(from);
			continue;
		}
		if (issuf(rule->targets.v[i], &from, &to)) {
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
					goto next_target;
				}
			}
			rules->singlesuf = xrealloc(rules->singlesuf,
			                            (rules->nsinglesuf + 1) * sizeof(rules->singlesuf[0]));
			sr = &rules->singlesuf[rules->nsinglesuf++];
			memset(sr, 0, sizeof(*sr));
			sr->from = from;
			addrecipes(&sr->recipes, &rule->recipes);
			continue;
		}
		issuf(rule->targets.v[i], &from, &to);

		for (k = 0; k < rules->nsufs; k++) {
			if (strcmp(rules->sufs[k].from, from) == 0 &&
			    strcmp(rules->sufs[k].to, to) == 0) {
				free(from);
				free(to);
				freerecipes(&rules->sufs[k].recipes);
				memset(&rules->sufs[k].recipes, 0, sizeof(rules->sufs[k].recipes));
				addrecipes(&rules->sufs[k].recipes, &rule->recipes);
				goto next_target;
			}
		}
		rules->sufs = xrealloc(rules->sufs, (rules->nsufs + 1) * sizeof(rules->sufs[0]));
		memset(&rules->sufs[rules->nsufs], 0, sizeof(rules->sufs[rules->nsufs]));
		rules->sufs[rules->nsufs].from = from;
		rules->sufs[rules->nsufs].to = to;
		addrecipes(&rules->sufs[rules->nsufs].recipes, &rule->recipes);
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
            struct EvalCtx *ctx)
{
	size_t i, k;

	for (i = 0; i < rules->active.n; i++) {
		size_t j, r;

		for (j = 0; j < rules->active.n; j++) {
			for (r = 0; r < rules->nsufs; r++) {
				char *stem, *src;
				int exists;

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

	for (i = 0; i < rules->active.n; i++) {
		size_t j;

		for (j = 0; j < rules->nsinglesuf; j++) {
			char *src;
			int exists;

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
