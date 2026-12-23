#include "internal.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* $() ${} expansion is handled here */

struct Buf {
	char *s;
	size_t len;
	size_t cap;
};

static void
evalerr(struct EvalCtx *ctx, const char *msg, const char *detail)
{
	dielikemake(ctx->cur_path, ctx->cur_line, msg, detail);
	ctx->errors++;
}

static void
bufinit(struct Buf *buf, size_t cap)
{
	buf->cap = cap ? cap : 1;
	buf->len = 0;
	buf->s = xmalloc(buf->cap);
	buf->s[0] = 0;
}

static void
bufgrow(struct Buf *buf, size_t need)
{
	while (buf->cap < need)
		buf->cap *= 2;
	buf->s = xrealloc(buf->s, buf->cap);
}

static void
bufappendn(struct Buf *buf, const char *s, size_t n)
{
	if (buf->len + n + 1 > buf->cap)
		bufgrow(buf, buf->len + n + 1);
	memcpy(buf->s + buf->len, s, n);
	buf->len += n;
	buf->s[buf->len] = 0;
}

static void
bufappend(struct Buf *buf, const char *s)
{
	bufappendn(buf, s, strlen(s));
}

static void
bufappendc(struct Buf *buf, char c)
{
	if (buf->len + 2 > buf->cap)
		bufgrow(buf, buf->len + 2);
	buf->s[buf->len++] = c;
	buf->s[buf->len] = 0;
}

static char *
bufdone(struct Buf *buf)
{
	return buf->s;
}

static int
isplainvar(const char *s, size_t n)
{
	size_t i;

	if (!n)
		return 0;
	for (i = 0; i < n; i++) {
		if (!(isalnum((unsigned char)s[i]) || s[i] == '_'))
			return 0;
	}
	return 1;
}

static char *
substword(const char *word, size_t n, const char *from, const char *to)
{
	size_t nfrom, nto;
	const char *pct;
	char *out;

	nfrom = strlen(from);
	nto = strlen(to);
	pct = strchr(from, '%');
	if (!pct) {
		if (n < nfrom || memcmp(word + n - nfrom, from, nfrom) != 0)
			return xstrndup(word, n);
		out = xmalloc(n - nfrom + nto + 1);
		memcpy(out, word, n - nfrom);
		memcpy(out + n - nfrom, to, nto);
		out[n - nfrom + nto] = 0;
		return out;
	}
	{
		size_t pre, suf, stem;
		const char *tpct;

		pre = (size_t)(pct - from);
		suf = nfrom - pre - 1;
		if (n < pre + suf)
			return xstrndup(word, n);
		if (memcmp(word, from, pre) != 0 || memcmp(word + n - suf, pct + 1, suf) != 0)
			return xstrndup(word, n);
		stem = n - pre - suf;
		tpct = strchr(to, '%');
		if (!tpct)
			return xstrdup(to);
		{
			size_t tpre, tsuf;

			tpre = (size_t)(tpct - to);
			tsuf = nto - tpre - 1;
			out = xmalloc(tpre + stem + tsuf + 1);
			memcpy(out, to, tpre);
			memcpy(out + tpre, word + pre, stem);
			memcpy(out + tpre + stem, tpct + 1, tsuf);
			out[tpre + stem + tsuf] = 0;
			return out;
		}
	}
}

static char *
substval(const char *val, const char *from, const char *to)
{
	size_t i, j, n;
	char *part;
	struct Buf out;

	n = strlen(val);
	bufinit(&out, n + 1);
	for (i = 0; i < n;) {
		if (isspace((unsigned char)val[i])) {
			bufappendc(&out, val[i]);
			i++;
			continue;
		}
		j = i;
		while (j < n && !isspace((unsigned char)val[j]))
			j++;
		part = substword(val + i, j - i, from, to);
		bufappend(&out, part);
		free(part);
		i = j;
	}
	return bufdone(&out);
}

static int
issubstref(const char *s, size_t n, size_t *colon, size_t *eq)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (s[i] == ':') {
			*colon = i;
			break;
		}
		if (isspace((unsigned char)s[i]))
			return 0;
	}
	if (i == 0 || i >= n)
		return 0;
	for (i = *colon + 1; i < n; i++) {
		if (s[i] == '=') {
			*eq = i;
			return 1;
		}
	}
	return 0;
}

static ptrdiff_t
findargcomma(const char *s, size_t n)
{
	size_t i, depth, rawdepth;

	depth = 0;
	rawdepth = 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && i + 1 < n && s[i + 1] == '$') {
			i++;
			continue;
		}
		if (s[i] == '$' && i + 1 < n && (s[i + 1] == '(' || s[i + 1] == '{')) {
			depth++;
			i++;
			continue;
		}
		if (s[i] == '(') {
			rawdepth++;
			continue;
		}
		if (s[i] == ')' && rawdepth > 0) {
			rawdepth--;
			continue;
		}
		if ((s[i] == ')' || s[i] == '}') && depth > 0) {
			depth--;
			continue;
		}
		if (s[i] == ',' && depth == 0 && rawdepth == 0)
			return (ptrdiff_t)i;
	}
	return -1;
}

static size_t
findclose(const char *s, size_t i, size_t n, char close)
{
	size_t j, inner;
	char open;

	j = i + 2;
	inner = 1;
	open = close == ')' ? '(' : '{';
	while (j < n && inner) {
		if (s[j] == '$' && j + 1 < n && s[j + 1] == '$') {
			j += 2;
			continue;
		}
		if (s[j] == '$' && j + 1 < n && (s[j + 1] == '(' || s[j + 1] == '{')) {
			inner++;
			j += 2;
			continue;
		}
		if (s[j] == open) {
			inner++;
			j++;
			continue;
		}
		if (s[j] == close)
			inner--;
		j++;
	}
	return inner ? 0 : j;
}

static char *expandvarref(struct EvalCtx *ctx, const char *s, size_t n);
static char *expandref(struct EvalCtx *ctx, const char *s, size_t n);

static char *
autoprereqsval(const struct StrList *prereqs, char kind)
{
	if (kind == '+')
		return joinstrs(prereqs, " ");

	{
		size_t i;
		struct StrList uniq;
		char *joined;

		memset(&uniq, 0, sizeof(uniq));
		for (i = 0; i < prereqs->n; i++) {
			if (!hasword(&uniq, prereqs->v[i]))
				addstr(&uniq, prereqs->v[i]);
		}
		joined = joinstrs(&uniq, " ");
		freestrs(&uniq);
		return joined;
	}
}

static char *
expandname(struct EvalCtx *ctx, const char *s)
{
	size_t i, j, n;
	char close;
	char *val;
	struct Buf out;

	n = strlen(s);
	bufinit(&out, n + 1);
	for (i = 0; i < n; i++) {
		if (s[i] != '$' || i + 1 >= n) {
			bufappendc(&out, s[i]);
			continue;
		}
		if (s[i + 1] == '$') {
			bufappendc(&out, '$');
			i++;
			continue;
		}
		if (s[i + 1] == '@' && ctx->auto_target) {
			bufappend(&out, ctx->auto_target);
			i++;
			continue;
		}
		if ((s[i + 1] == '<') && ctx->auto_prereqs) {
			if (ctx->auto_prereqs->n > 0)
				bufappend(&out, ctx->auto_prereqs->v[0]);
			i++;
			continue;
		}
		if ((s[i + 1] == '^' || s[i + 1] == '+' || s[i + 1] == '?') &&
		    ctx->auto_prereqs) {
			char *joined;

			joined = autoprereqsval(ctx->auto_prereqs, s[i + 1]);
			bufappend(&out, joined);
			free(joined);
			i++;
			continue;
		}
		if (s[i + 1] == '*' && ctx->auto_stem) {
			bufappend(&out, ctx->auto_stem);
			i++;
			continue;
		}
		if (s[i + 1] != '(' && s[i + 1] != '{') {
			val = expandvarref(ctx, s + i + 1, 1);
			bufappend(&out, val);
			free(val);
			i++;
			continue;
		}
		close = s[i + 1] == '(' ? ')' : '}';
		j = findclose(s, i, n, close);
		if (!j) {
			bufappendn(&out, s + i, n - i);
			break;
		}
		val = expandref(ctx, s + i + 2, j - i - 3);
		bufappend(&out, val);
		free(val);
		i = j - 1;
	}
	return bufdone(&out);
}

static char *
expandvarref(struct EvalCtx *ctx, const char *s, size_t n)
{
	char *name, *raw, *val;
	struct Var *v;

	raw = xstrndup(s, n);
	name = expandname(ctx, raw);
	free(raw);

	if (n > 0 && ctx->call) {
		size_t i;
		int numeric;

		numeric = 1;
		for (i = 0; name[i]; i++) {
			if (!isdigit((unsigned char)name[i])) {
				numeric = 0;
				break;
			}
		}
		if (numeric) {
			unsigned long idx;
			char *end;

			idx = strtoul(name, &end, 10);
			if (*end == 0 && idx < ctx->call->nargs) {
				val = expandstr(ctx, ctx->call->args[idx]);
				free(name);
				return val;
			}
		}
	}

	v = findvar(ctx->env, name);
	if (!v) {
		free(name);
		return xstrdup("");
	}
	if (v->simple) {
		free(name);
		return xstrdup(v->val);
	}
	/* expansion could be $(eval ...) and replace this var, freeing its
	 * current value so keep the input alive for the whole expansion */
	if (v->busy) {
		char *msg = xmalloc(strlen(name) + 64);

		sprintf(msg, "Recursive variable \"%s\" references itself (eventually)", name);
		dielikemake(ctx->cur_path, ctx->cur_line, msg, 0);
		free(msg);
		free(name);
		ctx->errors++;
		return xstrdup("");
	}
	v->busy = 1;
	raw = xstrdup(v->val);
	val = expandstr(ctx, raw);
	free(raw);
	v = findvar(ctx->env, name);
	if (v)
		v->busy = 0;
	free(name);
	return val;
}

static char *
expandsubstref(struct EvalCtx *ctx, const char *s, size_t colon, size_t eq, size_t n)
{
	char *name, *from, *to, *val;
	struct Var *v;
	char *base;
	int auto_name;

	{
		char *nameraw, *toraw, *fromraw;

		nameraw = xstrndup(s, colon);
		name = expandname(ctx, nameraw);
		free(nameraw);
		fromraw = xstrndup(s + colon + 1, eq - colon - 1);
		toraw = xstrndup(s + eq + 1, n - eq - 1);
		from = expandstr(ctx, fromraw);
		to = expandstr(ctx, toraw);
		free(fromraw);
		free(toraw);
		v = findvar(ctx->env, name);
	}
	base = 0;
	auto_name = 0;
	if (ctx->call && name[0] && name[strspn(name, "0123456789")] == 0) {
		unsigned long idx;

		idx = strtoul(name, 0, 10);
		if (idx < ctx->call->nargs)
			base = expandstr(ctx, ctx->call->args[idx]);
	}
	if (base) {
	} else if (v) {
		char *rawval;

		rawval = xstrdup(v->val);
		base = expandstr(ctx, rawval);
		free(rawval);
	} else if (name[0] && name[1] == 0) {
		/* we handle some substitution refs on automatic vars like $(@:.o=.c). */
		switch (name[0]) {
		case '@':
			auto_name = 1;
			if (ctx->auto_target)
				base = xstrdup(ctx->auto_target);
			break;
		case '<':
			auto_name = 1;
			if (ctx->auto_prereqs && ctx->auto_prereqs->n > 0)
				base = xstrdup(ctx->auto_prereqs->v[0]);
			break;
		case '^':
		case '+':
		case '?':
			auto_name = 1;
			if (ctx->auto_prereqs)
				base = autoprereqsval(ctx->auto_prereqs, name[0]);
			break;
		case '*':
			auto_name = 1;
			if (ctx->auto_stem)
				base = xstrdup(ctx->auto_stem);
			break;
		}
	}
	free(name);

	if (base) {
		if (ctx->mode == MODE_POSIX_2008 && (strchr(from, '%') || strchr(to, '%'))) {
			evalerr(ctx,
			        "pattern macros in substitution references are not valid in POSIX 2008",
			        0);
			free(base);
			free(from);
			free(to);
			return xstrdup("");
		}
		val = substval(base, from, to);
		free(base);
	} else if (auto_name) {
		char *inner;

		inner = xstrndup(s, n);
		val = cat3("$(", inner, ")");
		free(inner);
	} else {
		val = xstrdup("");
	}
	free(from);
	free(to);
	return val;
}

typedef char *(*fn1_t)(const char *);
typedef char *(*fn2_t)(const char *, const char *);
typedef char *(*fn3_t)(const char *, const char *, const char *);
typedef char *(*ctxfn_t)(struct EvalCtx *, const char *);

enum FuncMode {
	FNEXP1,
	FNEXP2,
	FNEXP3,
	FNCTX,
};

/* posix2008 and posix2024 both have no builtin functions, gnu has all of them */

struct func {
	const char *name;
	enum FuncMode mode;
	union {
		fn1_t f1;
		fn2_t f2;
		fn3_t f3;
		ctxfn_t ctx;
	} fn;
};

static const char *const allfuncs[] = {
    "abspath",
    "addprefix",
    "addsuffix",
    "and",
    "basename",
    "call",
    "dir",
    "error",
    "eval",
    "file",
    "filter",
    "filter-out",
    "findstring",
    "firstword",
    "flavor",
    "foreach",
    "guile",
    "if",
    "info",
    "intcmp",
    "join",
    "lastword",
    "let",
    "notdir",
    "or",
    "origin",
    "patsubst",
    "realpath",
    "shell",
    "sort",
    "strip",
    "subst",
    "suffix",
    "value",
    "warning",
    "wildcard",
    "word",
    "wordlist",
    "words",
    0,
};

static const struct func funcs[] = {
    {"wildcard",   FNEXP1, {.f1 = fnwildcard}},
    {"shell",      FNEXP1, {.f1 = fnshell}},
    {"sort",       FNEXP1, {.f1 = fnsort}},
    {"info",       FNCTX,  {.ctx = fninfo}},
    {"warning",    FNCTX,  {.ctx = fnwarning}},
    {"error",      FNCTX,  {.ctx = fnerror}},
    {"origin",     FNCTX,  {.ctx = fnorigin}},
    {"notdir",     FNEXP1, {.f1 = fnnotdir}},
    {"dir",        FNEXP1, {.f1 = fndir}},
    {"basename",   FNEXP1, {.f1 = fnbasename}},
    {"suffix",     FNEXP1, {.f1 = fnsuffix}},
    {"filter-out", FNEXP2, {.f2 = fnfilterout}},
    {"filter",     FNEXP2, {.f2 = fnfilter}},
    {"findstring", FNEXP2, {.f2 = fnfindstring}},
    {"addprefix",  FNEXP2, {.f2 = fnaddprefix}},
    {"addsuffix",  FNEXP2, {.f2 = fnaddsuffix}},
    {"join",       FNEXP2, {.f2 = fnjoin}},
    {"strip",      FNEXP1, {.f1 = fnstrip}},
    {"subst",      FNEXP3, {.f3 = fnsubst}},
    {"patsubst",   FNEXP3, {.f3 = fnpatsubst}},
    {"if",         FNCTX,  {.ctx = fnif}},
    {"and",        FNCTX,  {.ctx = fnand}},
    {"or",         FNCTX,  {.ctx = fnor}},
    {"call",       FNCTX,  {.ctx = fncall}},
    {"foreach",    FNCTX,  {.ctx = fnforeach}},
    {"eval",       FNCTX,  {.ctx = fneval}},
    {"value",      FNCTX,  {.ctx = fnvalue}},
    {"words",      FNEXP1, {.f1 = fnwords}},
    {"word",       FNEXP2, {.f2 = fnword}},
    {"wordlist",   FNEXP3, {.f3 = fnwordlist}},
    {"firstword",  FNEXP1, {.f1 = fnfirstword}},
    {"lastword",   FNEXP1, {.f1 = fnlastword}},
    {"realpath",   FNEXP1, {.f1 = fnrealpath}},
    {"abspath",    FNEXP1, {.f1 = fnabspath}},
    {0,            FNEXP1, {.f1 = 0}},
};

static char *
funcref(struct EvalCtx *ctx, const char *s, size_t n)
{
	size_t i, namelen, start;
	const struct func *f;
	char *val;

	if (ctx->mode != MODE_GNU)
		return 0;
	for (i = 0; funcs[i].name; i++) {
		f = &funcs[i];
		namelen = strlen(f->name);
		if (n <= namelen || memcmp(s, f->name, namelen) != 0 ||
		    !isspace((unsigned char)s[namelen]))
			continue;
		start = namelen;
		while (start < n && isspace((unsigned char)s[start]))
			start++;
		if (f->mode == FNCTX) {
			char *args;

			args = xstrndup(s + start, n - start);
			val = f->fn.ctx(ctx, args);
			free(args);
		} else if (f->mode == FNEXP1) {
			char *raw, *exp;

			raw = xstrndup(s + start, n - start);
			exp = expandstr(ctx, raw);
			free(raw);
			val = f->fn.f1(exp);
			free(exp);
		} else if (f->mode == FNEXP2) {
			char *args, *lhs_raw, *rhs_raw, *lhs_exp, *rhs_exp, *detail;
			ptrdiff_t comma;

			args = xstrndup(s + start, n - start);
			comma = findargcomma(args, strlen(args));
			if (comma < 0) {
				detail = cat3("$(", f->name, ")");
				evalerr(ctx, "malformed function arguments", detail);
				free(detail);
				free(args);
				return xstrdup("");
			}
			lhs_raw = xstrndup(args, (size_t)comma);
			rhs_raw = xstrdup(args + comma + 1);
			free(args);
			lhs_exp = expandstr(ctx, lhs_raw);
			rhs_exp = expandstr(ctx, rhs_raw);
			free(lhs_raw);
			free(rhs_raw);
			val = f->fn.f2(lhs_exp, rhs_exp);
			free(lhs_exp);
			free(rhs_exp);
		} else {
			char *args, *a1r, *a2r, *a3r, *a1e, *a2e, *a3e, *detail;
			ptrdiff_t c1, c2;
			size_t rest;

			args = xstrndup(s + start, n - start);
			c1 = findargcomma(args, strlen(args));
			if (c1 < 0) {
				detail = cat3("$(", f->name, ")");
				evalerr(ctx, "malformed function arguments", detail);
				free(detail);
				free(args);
				return xstrdup("");
			}
			a1r = xstrndup(args, (size_t)c1);
			rest = (size_t)c1 + 1;
			c2 = findargcomma(args + rest, strlen(args + rest));
			if (c2 < 0) {
				a2r = xstrdup(args + rest);
				a3r = xstrdup("");
			} else {
				a2r = xstrndup(args + rest, (size_t)c2);
				a3r = xstrdup(args + rest + (size_t)c2 + 1);
			}
			free(args);
			a1e = expandstr(ctx, a1r);
			a2e = expandstr(ctx, a2r);
			a3e = expandstr(ctx, a3r);
			free(a1r);
			free(a2r);
			free(a3r);
			val = f->fn.f3(a1e, a2e, a3e);
			free(a1e);
			free(a2e);
			free(a3e);
		}
		return val;
	}
	return 0;
}

static int
isfunc(const char *s, size_t n)
{
	size_t i;

	for (i = 0; allfuncs[i]; i++) {
		if (strlen(allfuncs[i]) == n && strncmp(allfuncs[i], s, n) == 0)
			return 1;
	}
	return 0;
}

static char *
expandref(struct EvalCtx *ctx, const char *s, size_t n)
{
	size_t colon, eq, i;
	char *val;

	if (isplainvar(s, n))
		return expandvarref(ctx, s, n);
	if (issubstref(s, n, &colon, &eq))
		return expandsubstref(ctx, s, colon, eq, n);
	val = funcref(ctx, s, n);
	if (val)
		return val;
	for (i = 0; i < n && !isspace((unsigned char)s[i]); i++)
		;
	if (i < n && isfunc(s, i)) {
		char *detail;

		detail = xstrndup(s, n);
		if (ctx->mode != MODE_GNU)
			evalerr(ctx, "functions are only valid in GNU", detail);
		else
			evalerr(ctx, "i don't know how to handle that yet", detail);
		free(detail);
		return xstrdup("");
	}
	return expandvarref(ctx, s, n);
}

char *
expandstr(struct EvalCtx *ctx, const char *s)
{
	size_t i, j, n;
	char close;
	char *val;
	struct Buf out;

	n = strlen(s);
	bufinit(&out, n + 1);
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && i + 1 < n && s[i + 1] == '$') {
			bufappendc(&out, '$');
			i++;
			continue;
		}
		if (s[i] != '$' || i + 1 >= n) {
			bufappendc(&out, s[i]);
			continue;
		}
		if (s[i + 1] != '(' && s[i + 1] != '{') {
			if (s[i + 1] == '@' && ctx->auto_target) {
				bufappend(&out, ctx->auto_target);
				i++;
				continue;
			}
			if (s[i + 1] == '<' && ctx->auto_prereqs) {
				if (ctx->auto_prereqs->n > 0)
					bufappend(&out, ctx->auto_prereqs->v[0]);
				i++;
				continue;
			}
			if ((s[i + 1] == '^' || s[i + 1] == '+' || s[i + 1] == '?') &&
			    ctx->auto_prereqs) {
				char *joined;

				joined = autoprereqsval(ctx->auto_prereqs, s[i + 1]);
				bufappend(&out, joined);
				free(joined);
				i++;
				continue;
			}
			if (s[i + 1] == '*' && ctx->auto_stem) {
				bufappend(&out, ctx->auto_stem);
				i++;
				continue;
			}
			/* leave unresolved automatic vars for later translation */
			if (s[i + 1] == '@' || s[i + 1] == '<' || s[i + 1] == '^' ||
			    s[i + 1] == '+' || s[i + 1] == '?' || s[i + 1] == '*' ||
			    s[i + 1] == '%') {
				bufappendc(&out, s[i]);
				continue;
			}
			/* some single char variable like $x */
			val = expandvarref(ctx, s + i + 1, 1);
			bufappend(&out, val);
			free(val);
			i++;
			continue;
		}
		close = s[i + 1] == '(' ? ')' : '}';
		j = findclose(s, i, n, close);
		if (!j) {
			bufappendn(&out, s + i, n - i);
			break;
		}
		val = expandref(ctx, s + i + 2, j - i - 3);
		bufappend(&out, val);
		free(val);
		i = j - 1;
	}
	return bufdone(&out);
}
