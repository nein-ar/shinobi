#include "internal.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* $() ${} expansion is handled here */

static int evalerrs;

struct Buf {
	char *s;
	size_t len;
	size_t cap;
};

static void
evalerr(const char *msg, const char *detail)
{
	if (detail)
		fprintf(stderr, "eval: unsupported: %s: %s\n", msg, detail);
	else
		fprintf(stderr, "eval: unsupported: %s\n", msg);
	evalerrs++;
}

void
resetevalerrs(void)
{
	evalerrs = 0;
}

int
getevalerrs(void)
{
	return evalerrs;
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
		if (!(isalnum((unsigned char)s[i]) || s[i] == '_'))
			return 0;
	}
	if (i == 0 || i >= n)
		return 0;
	for (i = *colon + 1; i < n; i++) {
		if (s[i] == '=') {
			*eq = i;
			return i > *colon + 1;
		}
	}
	return 0;
}

static ptrdiff_t
findargcomma(const char *s, size_t n)
{
	size_t i, depth;

	depth = 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && i + 1 < n && (s[i + 1] == '(' || s[i + 1] == '{')) {
			depth++;
			i++;
			continue;
		}
		if ((s[i] == ')' || s[i] == '}') && depth > 0) {
			depth--;
			continue;
		}
		if (s[i] == ',' && depth == 0)
			return (ptrdiff_t)i;
	}
	return -1;
}

static size_t
findclose(const char *s, size_t i, size_t n, char close)
{
	size_t j, inner;

	j = i + 2;
	inner = 1;
	while (j < n && inner) {
		if (s[j] == '$' && j + 1 < n && (s[j + 1] == '(' || s[j + 1] == '{')) {
			inner++;
			j += 2;
			continue;
		}
		if (s[j] == close)
			inner--;
		j++;
	}
	return inner ? 0 : j;
}

static char *
expandvarref(struct Env *env, const char *s, size_t n)
{
	char *name, *val;
	struct Var *v;

	name = xstrndup(s, n);
	v = findvar(env, name);
	free(name);
	val = v ? expandstr(env, v->val) : xstrdup("");
	return val;
}

static char *
expandsubstref(struct Env *env, const char *s, size_t colon, size_t eq, size_t n)
{
	char *name, *from, *to, *val;
	struct Var *v;

	{
		char *toraw, *fromraw;

		name = xstrndup(s, colon);
		fromraw = xstrndup(s + colon + 1, eq - colon - 1);
		toraw = xstrndup(s + eq + 1, n - eq - 1);
		from = expandstr(env, fromraw);
		to = expandstr(env, toraw);
		free(fromraw);
		free(toraw);
		v = findvar(env, name);
		free(name);
	}
	if (v) {
		char *base;

		base = expandstr(env, v->val);
		val = substval(base, from, to);
		free(base);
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

struct func {
	const char *name;
	int arity;
	union {
		fn1_t f1;
		fn2_t f2;
		fn3_t f3;
	} fn;
};

static const struct func funcs[] = {
	{"wildcard",   1, {.f1 = fnwildcard}},
	{"shell",      1, {.f1 = fnshell}},
	{"sort",       1, {.f1 = fnsort}},
	{"info",       1, {.f1 = fninfo}},
	{"notdir",     1, {.f1 = fnnotdir}},
	{"dir",        1, {.f1 = fndir}},
	{"basename",   1, {.f1 = fnbasename}},
	{"filter-out", 2, {.f2 = fnfilterout}},
	{"filter",     2, {.f2 = fnfilter}},
	{"addprefix",  2, {.f2 = fnaddprefix}},
	{"addsuffix",  2, {.f2 = fnaddsuffix}},
	{"subst",      3, {.f3 = fnsubst}},
	{"patsubst",   3, {.f3 = fnpatsubst}},
	{"if",         3, {.f3 = fnif}},
	{"words",      1, {.f1 = fnwords}},
	{"word",       2, {.f2 = fnword}},
	{"wordlist",   3, {.f3 = fnwordlist}},
	{"firstword",  1, {.f1 = fnfirstword}},
	{"lastword",   1, {.f1 = fnlastword}},
	{0, 0, {.f1 = 0}},
};

static char *
funcref(struct Env *env, const char *s, size_t n)
{
	size_t i, namelen, start;
	const struct func *f;
	char *val;

	for (i = 0; funcs[i].name; i++) {
		f = &funcs[i];
		namelen = strlen(f->name);
		if (n < namelen || memcmp(s, f->name, namelen) != 0)
			continue;
		start = namelen;
		while (start < n && isspace((unsigned char)s[start]))
			start++;
		if (f->arity == 1) {
			char *raw, *exp;

			raw = xstrndup(s + start, n - start);
			exp = expandstr(env, raw);
			free(raw);
			val = f->fn.f1(exp);
			free(exp);
		} else if (f->arity == 2) {
			char *args, *lhs_raw, *rhs_raw, *lhs_exp, *rhs_exp, *detail;
			ptrdiff_t comma;

			args = xstrndup(s + start, n - start);
			comma = findargcomma(args, strlen(args));
			if (comma < 0) {
				detail = cat3("$(", f->name, ")");
				evalerr("malformed function arguments", detail);
				free(detail);
				free(args);
				return xstrdup("");
			}
			lhs_raw = xstrndup(args, (size_t)comma);
			rhs_raw = xstrdup(args + comma + 1);
			free(args);
			lhs_exp = expandstr(env, lhs_raw);
			rhs_exp = expandstr(env, rhs_raw);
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
				evalerr("malformed function arguments", detail);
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
			a1e = expandstr(env, a1r);
			a2e = expandstr(env, a2r);
			a3e = expandstr(env, a3r);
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

static char *
expandref(struct Env *env, const char *s, size_t n)
{
	size_t colon, eq;
	char *val, *unsup;

	if (isplainvar(s, n))
		return expandvarref(env, s, n);
	if (issubstref(s, n, &colon, &eq))
		return expandsubstref(env, s, colon, eq, n);
	val = funcref(env, s, n);
	if (val)
		return val;
	unsup = xstrndup(s - 2, n + 3);
	evalerr("variable reference or function", unsup);
	free(unsup);
	return xstrndup(s - 2, n + 3);
}

char *
expandstr(struct Env *env, const char *s)
{
	size_t i, j, n;
	char close;
	char *val;
	struct Buf out;

	n = strlen(s);
	bufinit(&out, n + 1);
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && i + 1 < n && s[i + 1] == '$') {
			bufappend(&out, "$$");
			i++;
			continue;
		}
		if (s[i] != '$' || i + 1 >= n) {
			bufappendc(&out, s[i]);
			continue;
		}
		if (s[i + 1] != '(' && s[i + 1] != '{') {
			/* leave automatic variables for expandauto and translateauto */
			if (s[i + 1] == '@' || s[i + 1] == '<' || s[i + 1] == '^' ||
			    s[i + 1] == '+' || s[i + 1] == '?' || s[i + 1] == '*' ||
			    s[i + 1] == '%') {
				bufappendc(&out, s[i]);
				continue;
			}
			/* some single char variable like $x */
			val = expandvarref(env, s + i + 1, 1);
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
		val = expandref(env, s + i + 2, j - i - 3);
		bufappend(&out, val);
		free(val);
		i = j - 1;
	}
	return bufdone(&out);
}
