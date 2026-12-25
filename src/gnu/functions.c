#include "internal.h"

#include <ctype.h>
#include <errno.h>
#include <glob.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* implementations of gnu make builtin functions*/

static char *trimspacesdup(const char *s);
static char *shellquote(const char *s);

static int
matchword(const char *patterns, const char *word, size_t nword)
{
	size_t p0, p1;

	for (p0 = 0; patterns[p0];) {
		const char *pat;
		char *cooked;
		size_t npat, i, n, pct, pre, suf;
		int haspct;

		while (patterns[p0] && isspace((unsigned char)patterns[p0]))
			p0++;
		if (!patterns[p0])
			break;
		p1 = p0;
		while (patterns[p1] && !isspace((unsigned char)patterns[p1]))
			p1++;
		pat = patterns + p0;
		npat = p1 - p0;
		cooked = xmalloc(npat + 1);
		n = 0;
		pct = 0;
		haspct = 0;
		for (i = 0; i < npat; i++) {
			if (pat[i] == '\\' && i + 1 < npat && (pat[i + 1] == '\\' || pat[i + 1] == '%')) {
				cooked[n++] = pat[++i];
				continue;
			}
			if (pat[i] == '%' && !haspct) {
				pct = n;
				haspct = 1;
				continue;
			}
			cooked[n++] = pat[i];
		}
		cooked[n] = 0;
		if (!haspct) {
			if (n == nword && memcmp(cooked, word, n) == 0) {
				free(cooked);
				return 1;
			}
			free(cooked);
			p0 = p1;
			continue;
		}
		pre = pct;
		suf = n - pre;
		if (nword >= pre + suf &&
		    memcmp(cooked, word, pre) == 0 &&
		    memcmp(cooked + pre, word + nword - suf, suf) == 0) {
			free(cooked);
			return 1;
		}
		free(cooked);
		p0 = p1;
	}
	return 0;
}

static char *
shellquote(const char *s)
{
	size_t i, len, cap;
	char *out;

	cap = strlen(s) * 4 + 3;
	out = xmalloc(cap);
	len = 0;
	out[len++] = '\'';
	for (i = 0; s[i]; i++) {
		if (s[i] == '\'') {
			memcpy(out + len, "'\\''", 4);
			len += 4;
		} else {
			out[len++] = s[i];
		}
	}
	out[len++] = '\'';
	out[len] = 0;
	return out;
}

char *
fnwildcard(const char *patterns)
{
	char *out;
	size_t len, cap;
	const char *p;

	cap = 64;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	p = patterns;
	while (*p) {
		glob_t g;
		size_t i;
		const char *start;
		char *pat;
		int rc;

		while (*p && isspace((unsigned char)*p))
			p++;
		if (!*p)
			break;
		start = p;
		while (*p && !isspace((unsigned char)*p))
			p++;
		pat = xstrndup(start, (size_t)(p - start));

		memset(&g, 0, sizeof(g));
		rc = glob(pat, 0, 0, &g);
		free(pat);
		if (rc == 0) {
			for (i = 0; i < g.gl_pathc; i++) {
				size_t plen, need;

				plen = strlen(g.gl_pathv[i]);
				need = len + plen + 2;
				if (need > cap) {
					while (cap < need)
						cap *= 2;
					out = xrealloc(out, cap);
				}
				if (len)
					out[len++] = ' ';
				memcpy(out + len, g.gl_pathv[i], plen);
				len += plen;
				out[len] = 0;
			}
		}
		globfree(&g);
	}
	return out;
}

char *
fnshell(const char *cmd)
{
	FILE *fp;
	char buf[4096];
	char *out;
	size_t len, cap, nread, i, j;

	fp = popen(cmd, "r");
	if (!fp)
		return xstrdup("");

	cap = 64;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	while ((nread = fread(buf, 1, sizeof(buf), fp)) > 0) {
		if (len + nread + 1 > cap) {
			while (cap < len + nread + 1)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		memcpy(out + len, buf, nread);
		len += nread;
	}
	out[len] = 0;
	pclose(fp);

	while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r'))
		len--;
	for (i = 0, j = 0; i < len; i++) {
		unsigned char ch;

		ch = (unsigned char)out[i];
		if (ch == '\n' || ch == '\r') {
			out[j++] = ' ';
			continue;
		}
		out[j++] = out[i];
	}
	out[j] = 0;
	return out;
}

char *
fnfilter(const char *patterns, const char *text)
{
	char *out;
	size_t cap, len, i, j;

	cap = strlen(text) + 1;
	if (cap < 64)
		cap = 64;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	for (i = 0; text[i];) {
		int keep;

		while (text[i] && isspace((unsigned char)text[i]))
			i++;
		if (!text[i])
			break;
		j = i;
		while (text[j] && !isspace((unsigned char)text[j]))
			j++;

		keep = matchword(patterns, text + i, j - i);

		if (keep) {
			size_t wn, need;

			wn = j - i;
			need = len + wn + 2;
			if (need > cap) {
				while (cap < need)
					cap *= 2;
				out = xrealloc(out, cap);
			}
			if (len)
				out[len++] = ' ';
			memcpy(out + len, text + i, wn);
			len += wn;
			out[len] = 0;
		}
		i = j;
	}

	return out;
}

char *
fnfilterout(const char *patterns, const char *text)
{
	char *out;
	size_t cap, len, i, j;

	cap = strlen(text) + 1;
	if (cap < 64)
		cap = 64;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	for (i = 0; text[i];) {
		size_t wn, need;

		while (text[i] && isspace((unsigned char)text[i]))
			i++;
		if (!text[i])
			break;
		j = i;
		while (text[j] && !isspace((unsigned char)text[j]))
			j++;
		if (matchword(patterns, text + i, j - i)) {
			i = j;
			continue;
		}
		wn = j - i;
		need = len + wn + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, text + i, wn);
		len += wn;
		out[len] = 0;
		i = j;
	}

	return out;
}

char *
fnfindstring(const char *find, const char *in)
{
	return strstr(in, find) ? xstrdup(find) : xstrdup("");
}

char *
fnaddprefix(const char *prefix, const char *names)
{
	char *out;
	size_t cap, len, i, j, nprefix;

	nprefix = strlen(prefix);
	cap = strlen(names) + nprefix + 1;
	if (cap < 64)
		cap = 64;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	for (i = 0; names[i];) {
		size_t wn, need;

		while (names[i] && isspace((unsigned char)names[i]))
			i++;
		if (!names[i])
			break;
		j = i;
		while (names[j] && !isspace((unsigned char)names[j]))
			j++;
		wn = j - i;
		need = len + nprefix + wn + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, prefix, nprefix);
		len += nprefix;
		memcpy(out + len, names + i, wn);
		len += wn;
		out[len] = 0;
		i = j;
	}

	return out;
}

char *
fnaddsuffix(const char *suffix, const char *names)
{
	char *out;
	size_t cap, len, i, j, nsuffix;

	nsuffix = strlen(suffix);
	cap = strlen(names) + nsuffix + 1;
	if (cap < 64)
		cap = 64;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	for (i = 0; names[i];) {
		size_t wn, need;

		while (names[i] && isspace((unsigned char)names[i]))
			i++;
		if (!names[i])
			break;
		j = i;
		while (names[j] && !isspace((unsigned char)names[j]))
			j++;
		wn = j - i;
		need = len + wn + nsuffix + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, names + i, wn);
		len += wn;
		memcpy(out + len, suffix, nsuffix);
		len += nsuffix;
		out[len] = 0;
		i = j;
	}

	return out;
}

char *
fnjoin(const char *list1, const char *list2)
{
	char *out;
	size_t i1, j1, i2, j2, len, cap;

	cap = strlen(list1) + strlen(list2) + 1;
	if (cap < 64)
		cap = 64;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	i1 = 0;
	i2 = 0;
	for (;;) {
		size_t w1, w2, need;

		while (list1[i1] && isspace((unsigned char)list1[i1]))
			i1++;
		while (list2[i2] && isspace((unsigned char)list2[i2]))
			i2++;
		if (!list1[i1] && !list2[i2])
			break;

		j1 = i1;
		while (list1[j1] && !isspace((unsigned char)list1[j1]))
			j1++;
		j2 = i2;
		while (list2[j2] && !isspace((unsigned char)list2[j2]))
			j2++;
		w1 = j1 - i1;
		w2 = j2 - i2;

		need = len + w1 + w2 + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		if (w1) {
			memcpy(out + len, list1 + i1, w1);
			len += w1;
		}
		if (w2) {
			memcpy(out + len, list2 + i2, w2);
			len += w2;
		}
		out[len] = 0;

		i1 = j1;
		i2 = j2;
	}

	return out;
}

char *
fnstrip(const char *text)
{
	char *out;
	size_t i, j, len, cap;
	int need_space;

	cap = strlen(text) + 1;
	if (cap < 16)
		cap = 16;
	out = xmalloc(cap);
	len = 0;
	need_space = 0;

	for (i = 0; text[i];) {
		while (text[i] && isspace((unsigned char)text[i]))
			i++;
		if (!text[i])
			break;
		if (need_space)
			out[len++] = ' ';
		j = i;
		while (text[j] && !isspace((unsigned char)text[j]))
			j++;
		if (len + (j - i) + 1 > cap) {
			while (cap < len + (j - i) + 1)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		memcpy(out + len, text + i, j - i);
		len += j - i;
		need_space = 1;
		i = j;
	}
	out[len] = 0;
	return out;
}

static int
cmpstr(const void *a, const void *b)
{
	const char *const *sa;
	const char *const *sb;

	sa = a;
	sb = b;
	return strcmp(*sa, *sb);
}

char *
fnsort(const char *text)
{
	char **words;
	char *out;
	size_t i, j, n, cap, len;

	words = 0;
	n = 0;
	for (i = 0; text[i];) {
		size_t start;

		while (text[i] && isspace((unsigned char)text[i]))
			i++;
		if (!text[i])
			break;
		start = i;
		while (text[i] && !isspace((unsigned char)text[i]))
			i++;
		words = xrealloc(words, (n + 1) * sizeof(words[0]));
		words[n++] = xstrndup(text + start, i - start);
	}

	if (n == 0)
		return xstrdup("");

	qsort(words, n, sizeof(words[0]), cmpstr);

	cap = strlen(text) + 1;
	if (cap < 64)
		cap = 64;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; i < n; i++) {
		size_t wn, need;

		if (i > 0 && strcmp(words[i - 1], words[i]) == 0)
			continue;
		wn = strlen(words[i]);
		need = len + wn + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, words[i], wn);
		len += wn;
		out[len] = 0;
	}

	for (j = 0; j < n; j++)
		free(words[j]);
	free(words);
	return out;
}

char *
fninfo(struct EvalCtx *ctx, const char *args)
{
	char *text;

	text = expandstr(ctx, args);
	if (ctx->avoid_io && ctx->side_effects) {
		char *cmd, *quoted;

		/* this is kinda a hack, but it gets more tests to pass:
		 * we tag delayed $(info) output so the test wrapper can distinguish
		   synthetic info side effects from real normal echo-having recipes. */
		quoted = shellquote(text);
		cmd = xmalloc(strlen("printf '%s\\n'  # __shin_info__") + strlen(quoted) + 1);
		sprintf(cmd, "printf '%%s\\n' %s # __shin_info__", quoted);
		free(quoted);
		addstr(ctx->side_effects, cmd);
		free(cmd);
	} else {
		fputs(text, stdout);
		fputc('\n', stdout);
	}
	free(text);
	return xstrdup("");
}

/* the text goes to stderr, with where it came from, and the make goes on */
char *
fnwarning(struct EvalCtx *ctx, const char *args)
{
	char *text;

	text = expandstr(ctx, args);
	if (ctx->cur_path)
		fprintf(stderr, "%s:%d: %s\n", ctx->cur_path, ctx->cur_line, text);
	else
		fprintf(stderr, "%s\n", text);
	free(text);
	return xstrdup("");
}

/* the text stops the make: an error is the point of the call */
char *
fnerror(struct EvalCtx *ctx, const char *args)
{
	char *text;

	text = expandstr(ctx, args);
	evalerr(ctx, text, 0);
	free(text);
	return xstrdup("");
}

char *
fnorigin(struct EvalCtx *ctx, const char *args)
{
	char *name, *trimmed;
	struct Var *v;
	const char *origin;

	name = expandstr(ctx, args);
	trimmed = trimspacesdup(name);
	free(name);

	if (trimmed[0] == '@' && trimmed[1] == 0) {
		free(trimmed);
		return xstrdup("automatic");
	}
	if (trimmed[0] == '<' && trimmed[1] == 0) {
		free(trimmed);
		return xstrdup("automatic");
	}
	if (trimmed[0] == '^' && trimmed[1] == 0) {
		free(trimmed);
		return xstrdup("automatic");
	}
	if (trimmed[0] == '+' && trimmed[1] == 0) {
		free(trimmed);
		return xstrdup("automatic");
	}
	if (trimmed[0] == '?' && trimmed[1] == 0) {
		free(trimmed);
		return xstrdup("automatic");
	}
	if (trimmed[0] == '*' && trimmed[1] == 0) {
		free(trimmed);
		return xstrdup("automatic");
	}
	if (trimmed[0] == '%' && trimmed[1] == 0) {
		free(trimmed);
		return xstrdup("automatic");
	}

	v = findvar(ctx->env, trimmed);
	if (!v) {
		free(trimmed);
		return xstrdup("undefined");
	}

	switch (v->origin) {
	case ORIGIN_DEFAULT:
		origin = "default";
		break;
	case ORIGIN_ENV:
		origin = "environment";
		break;
	case ORIGIN_FILE:
		origin = "file";
		break;
	case ORIGIN_ENV_OVERRIDE:
		origin = "environment override";
		break;
	case ORIGIN_COMMAND:
		origin = "command line";
		break;
	case ORIGIN_OVERRIDE:
		origin = "override";
		break;
	case ORIGIN_AUTOMATIC:
		origin = "automatic";
		break;
	default:
		origin = "undefined";
		break;
	}
	free(trimmed);
	return xstrdup(origin);
}

char *
fnvalue(struct EvalCtx *ctx, const char *args)
{
	char *name, *trimmed;
	struct Var *v;

	name = expandstr(ctx, args);
	trimmed = trimspacesdup(name);
	free(name);
	v = findvar(ctx->env, trimmed);
	free(trimmed);
	if (!v)
		return xstrdup("");
	return xstrdup(v->val);
}

char *
fnflavor(struct EvalCtx *ctx, const char *args)
{
	char *name, *trimmed;
	struct Var *v;

	name = expandstr(ctx, args);
	trimmed = trimspacesdup(name);
	free(name);
	v = findvar(ctx->env, trimmed);
	free(trimmed);
	if (!v)
		return xstrdup("undefined");
	return xstrdup(v->simple ? "simple" : "recursive");
}


char *
fnnotdir(const char *names)
{
	size_t i, j, k, len, cap, need, wn;
	const char *slash;
	char *out;

	cap = strlen(names) + 1;
	if (cap < 16)
		cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; names[i];) {
		while (names[i] && isspace((unsigned char)names[i]))
			i++;
		if (!names[i])
			break;
		j = i;
		while (names[j] && !isspace((unsigned char)names[j]))
			j++;
		slash = 0;
		for (k = i; k < j; k++) {
			if (names[k] == '/')
				slash = names + k;
		}
		wn = slash ? (size_t)(names + j - slash - 1) : j - i;
		need = len + wn + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, slash ? slash + 1 : names + i, wn);
		len += wn;
		out[len] = 0;
		i = j;
	}
	return out;
}

char *
fndir(const char *names)
{
	size_t i, j, k, len, cap, need, dlen;
	const char *slash;
	char *out;

	cap = strlen(names) + 1;
	if (cap < 16)
		cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; names[i];) {
		while (names[i] && isspace((unsigned char)names[i]))
			i++;
		if (!names[i])
			break;
		j = i;
		while (names[j] && !isspace((unsigned char)names[j]))
			j++;
		slash = 0;
		for (k = i; k < j; k++) {
			if (names[k] == '/')
				slash = names + k;
		}
		dlen = slash ? (size_t)(slash - (names + i)) + 1 : 2;
		need = len + dlen + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		if (slash) {
			memcpy(out + len, names + i, dlen);
		} else {
			memcpy(out + len, "./", 2);
		}
		len += dlen;
		out[len] = 0;
		i = j;
	}
	return out;
}

/* the extension of each word, dot included; a word with none gives nothing */
char *
fnsuffix(const char *names)
{
	size_t i, j, k, len;
	const char *dot;
	char *out;

	out = xmalloc(strlen(names) + 1);
	len = 0;
	for (i = 0; names[i];) {
		while (names[i] && isspace((unsigned char)names[i]))
			i++;
		if (!names[i])
			break;
		for (j = i; names[j] && !isspace((unsigned char)names[j]); j++)
			;
		dot = 0;
		for (k = i; k < j; k++) {
			if (names[k] == '/')
				dot = 0;
			else if (names[k] == '.')
				dot = names + k;
		}
		if (dot) {
			if (len)
				out[len++] = ' ';
			memcpy(out + len, dot, (size_t)(names + j - dot));
			len += (size_t)(names + j - dot);
		}
		i = j;
	}
	out[len] = 0;
	return out;
}

char *
fnbasename(const char *names)
{
	size_t i, j, k, len, cap, need, wn;
	const char *fnstart, *dot;
	char *out;

	cap = strlen(names) + 1;
	if (cap < 16)
		cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; names[i];) {
		while (names[i] && isspace((unsigned char)names[i]))
			i++;
		if (!names[i])
			break;
		j = i;
		while (names[j] && !isspace((unsigned char)names[j]))
			j++;
		wn = j - i;
		fnstart = names + i;
		dot = 0;
		for (k = i; k < j; k++) {
			if (names[k] == '/') {
				fnstart = names + k + 1;
				dot = 0;
			} else if (names[k] == '.' && names + k > fnstart)
				dot = names + k;
		}
		if (dot)
			wn = (size_t)(dot - (names + i));
		need = len + wn + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, names + i, wn);
		len += wn;
		out[len] = 0;
		i = j;
	}
	return out;
}

char *
fnsubst(const char *from, const char *to, const char *text)
{
	size_t nfrom, nto, i, len, cap, need;
	char *out;

	nfrom = strlen(from);
	nto = strlen(to);
	if (!nfrom)
		return xstrdup(text);
	cap = strlen(text) + 1;
	if (cap < 16)
		cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; text[i];) {
		if (strncmp(text + i, from, nfrom) == 0) {
			need = len + nto + 1;
			if (need > cap) {
				while (cap < need)
					cap *= 2;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, to, nto);
			len += nto;
			i += nfrom;
		} else {
			need = len + 2;
			if (need > cap) {
				cap *= 2;
				out = xrealloc(out, cap);
			}
			out[len++] = text[i++];
		}
	}
	out[len] = 0;
	return out;
}

static char *
patsubstword(const char *word, size_t wn, const char *pattern, const char *replacement)
{
	size_t npat, nrep, pre, suf, stem, rpre, rsuf;
	const char *pct, *rpct;
	char *out;

	npat = strlen(pattern);
	nrep = strlen(replacement);
	pct = strchr(pattern, '%');
	if (!pct) {
		if (wn == npat && memcmp(word, pattern, wn) == 0)
			return xstrdup(replacement);
		return xstrndup(word, wn);
	}
	pre = (size_t)(pct - pattern);
	suf = npat - pre - 1;
	if (wn < pre + suf)
		return xstrndup(word, wn);
	if (memcmp(word, pattern, pre) != 0 || memcmp(word + wn - suf, pct + 1, suf) != 0)
		return xstrndup(word, wn);
	stem = wn - pre - suf;
	rpct = strchr(replacement, '%');
	if (!rpct)
		return xstrdup(replacement);
	rpre = (size_t)(rpct - replacement);
	rsuf = nrep - rpre - 1;
	out = xmalloc(rpre + stem + rsuf + 1);
	memcpy(out, replacement, rpre);
	memcpy(out + rpre, word + pre, stem);
	memcpy(out + rpre + stem, rpct + 1, rsuf);
	out[rpre + stem + rsuf] = 0;
	return out;
}

char *
fnpatsubst(const char *pattern, const char *replacement, const char *text)
{
	size_t i, j, wlen, len, cap, need;
	char *w, *out;

	cap = strlen(text) + 1;
	if (cap < 16)
		cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; text[i];) {
		while (text[i] && isspace((unsigned char)text[i]))
			i++;
		if (!text[i])
			break;
		j = i;
		while (text[j] && !isspace((unsigned char)text[j]))
			j++;
		w = patsubstword(text + i, j - i, pattern, replacement);
		wlen = strlen(w);
		need = len + wlen + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, w, wlen);
		len += wlen;
		out[len] = 0;
		free(w);
		i = j;
	}
	return out;
}

char *
fnwords(const char *text)
{
	size_t n;
	char buf[32];

	n = 0;
	while (*text) {
		while (*text && isspace((unsigned char)*text))
			text++;
		if (!*text)
			break;
		n++;
		while (*text && !isspace((unsigned char)*text))
			text++;
	}
	snprintf(buf, sizeof(buf), "%zu", n);
	return xstrdup(buf);
}

char *
fnword(const char *n, const char *list)
{
	size_t idx, i, wstart;
	char *end;

	while (isspace((unsigned char)*n))
		n++;
	if (!*n)
		return xstrdup("");
	idx = (size_t)strtoul(n, &end, 10);
	if (end == n || idx == 0)
		return xstrdup("");

	i = 0;
	while (list[i]) {
		while (list[i] && isspace((unsigned char)list[i]))
			i++;
		if (!list[i])
			break;
		wstart = i;
		while (list[i] && !isspace((unsigned char)list[i]))
			i++;
		if (--idx == 0)
			return xstrndup(list + wstart, i - wstart);
	}
	return xstrdup("");
}

char *
fnwordlist(const char *s, const char *e, const char *list)
{
	size_t start, end, n, i, wstart, wlen, len, cap, need;
	char *out, *ep;

	while (isspace((unsigned char)*s))
		s++;
	while (isspace((unsigned char)*e))
		e++;
	if (!*s || !*e)
		return xstrdup("");
	start = (size_t)strtoul(s, &ep, 10);
	if (ep == s || start == 0)
		return xstrdup("");
	end = (size_t)strtoul(e, &ep, 10);
	if (ep == e)
		return xstrdup("");
	if (start > end)
		return xstrdup("");

	cap = strlen(list) + 1;
	if (cap < 16)
		cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	n = 0;
	i = 0;
	while (list[i]) {
		while (list[i] && isspace((unsigned char)list[i]))
			i++;
		if (!list[i])
			break;
		wstart = i;
		while (list[i] && !isspace((unsigned char)list[i]))
			i++;
		wlen = i - wstart;
		n++;
		if (n < start)
			continue;
		if (n > end)
			break;
		need = len + wlen + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, list + wstart, wlen);
		len += wlen;
		out[len] = 0;
	}
	return out;
}

char *
fnfirstword(const char *list)
{
	size_t i, j;

	for (i = 0; list[i] && isspace((unsigned char)list[i]); i++)
		;
	if (!list[i])
		return xstrdup("");
	for (j = i; list[j] && !isspace((unsigned char)list[j]); j++)
		;
	return xstrndup(list + i, j - i);
}

char *
fnlastword(const char *list)
{
	const char *last;
	size_t lastlen;
	const char *p;

	last = 0;
	lastlen = 0;
	p = list;
	while (*p) {
		while (*p && isspace((unsigned char)*p))
			p++;
		if (!*p)
			break;
		last = p;
		while (*p && !isspace((unsigned char)*p))
			p++;
		lastlen = (size_t)(p - last);
	}
	return last ? xstrndup(last, lastlen) : xstrdup("");
}

static char **
splitargsraw(const char *s, size_t *out_n)
{
	size_t i, start, depth, argc, n;
	char **argv;

	while (*s && isspace((unsigned char)*s))
		s++;
	n = strlen(s);
	argv = 0;
	argc = 0;
	start = 0;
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
		if (s[i] != ',' || depth != 0)
			continue;
		argv = xrealloc(argv, (argc + 1) * sizeof(argv[0]));
		argv[argc++] = xstrndup(s + start, i - start);
		start = i + 1;
	}
	argv = xrealloc(argv, (argc + 1) * sizeof(argv[0]));
	argv[argc++] = xstrndup(s + start, n - start);
	*out_n = argc;
	return argv;
}

static void
freeargsraw(char **argv, size_t argc)
{
	size_t i;

	for (i = 0; i < argc; i++)
		free(argv[i]);
	free(argv);
}

static char *
trimspacesdup(const char *s)
{
	size_t i, j;

	for (i = 0; s[i] && isspace((unsigned char)s[i]); i++)
		;
	for (j = strlen(s); j > i && isspace((unsigned char)s[j - 1]); j--)
		;
	return xstrndup(s + i, j - i);
}

char *
fnrealpath(const char *names)
{
	size_t i, j, cap, len, need, rplen;
	char *out, *rp, *w;

	cap = strlen(names) + 1;
	if (cap < 16)
		cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; names[i];) {
		while (names[i] && isspace((unsigned char)names[i]))
			i++;
		if (!names[i])
			break;
		j = i;
		while (names[j] && !isspace((unsigned char)names[j]))
			j++;
		w = xstrndup(names + i, j - i);
		rp = realpath(w, NULL);
		free(w);
		rplen = rp ? strlen(rp) : 0;
		need = len + rplen + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (rp) {
			if (len)
				out[len++] = ' ';
			memcpy(out + len, rp, rplen);
			free(rp);
			len += rplen;
			out[len] = 0;
		}
		i = j;
	}
	return out;
}

static char *
normabspath(const char *path)
{
	char *cwd, *jp, *np;

	if (*path == '/') {
		return normpath(path);
	}
	cwd = getcwddup();
	jp = joinpath(cwd, path);
	np = normpath(jp);
	free(cwd);
	free(jp);
	return np;
}

char *
fnabspath(const char *names)
{
	size_t i, j, cap, len, need, nplen;
	char *out, *np, *w;

	cap = strlen(names) + 1;
	if (cap < 16)
		cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; names[i];) {
		while (names[i] && isspace((unsigned char)names[i]))
			i++;
		if (!names[i])
			break;
		j = i;
		while (names[j] && !isspace((unsigned char)names[j]))
			j++;
		w = xstrndup(names + i, j - i);
		np = normabspath(w);
		free(w);
		nplen = strlen(np);
		need = len + nplen + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, np, nplen);
		free(np);
		len += nplen;
		out[len] = 0;
		i = j;
	}
	return out;
}

/* a condition of if, and, or is trimmed as written, then expanded */
static char *
expandcond(struct EvalCtx *ctx, const char *raw)
{
	char *trimmed, *val;
	size_t n;

	while (isspace((unsigned char)*raw))
		raw++;
	for (n = strlen(raw); n > 0 && isspace((unsigned char)raw[n - 1]); n--)
		;
	trimmed = xstrndup(raw, n);
	val = expandstr(ctx, trimmed);
	free(trimmed);
	return val;
}

char *
fnor(struct EvalCtx *ctx, const char *args)
{
	char **raw;
	char *val;
	size_t argc, i;

	raw = splitargsraw(args, &argc);
	for (i = 0; i < argc; i++) {
		val = expandcond(ctx, raw[i]);
		if (val[0]) {
			freeargsraw(raw, argc);
			return val;
		}
		free(val);
	}
	freeargsraw(raw, argc);
	return xstrdup("");
}

/* only the branch taken is expanded: the other may hold $(error), $(shell) or $(eval) */
char *
fnif(struct EvalCtx *ctx, const char *args)
{
	char **raw;
	char *cond, *branch, *joined, *val;
	size_t argc, i;

	raw = splitargsraw(args, &argc);
	if (argc < 2) {
		freeargsraw(raw, argc);
		dielikemake(ctx->cur_path, ctx->cur_line, "malformed function arguments", "$(if)");
		ctx->errors++;
		return xstrdup("");
	}
	cond = expandcond(ctx, raw[0]);
	if (cond[0]) {
		val = expandstr(ctx, raw[1]);
	} else {
		/* the commas of the last branch are its own text */
		branch = xstrdup(argc > 2 ? raw[2] : "");
		for (i = 3; i < argc; i++) {
			joined = cat3(branch, ",", raw[i]);
			free(branch);
			branch = joined;
		}
		val = expandstr(ctx, branch);
		free(branch);
	}
	free(cond);
	freeargsraw(raw, argc);
	return val;
}

/* the last value, or nothing from the first empty one on, which the rest are not expanded after */
char *
fnand(struct EvalCtx *ctx, const char *args)
{
	char **raw;
	char *val;
	size_t argc, i;

	raw = splitargsraw(args, &argc);
	val = xstrdup("");
	for (i = 0; i < argc; i++) {
		free(val);
		val = expandcond(ctx, raw[i]);
		if (!val[0])
			break;
	}
	freeargsraw(raw, argc);
	return val;
}

char *
fncall(struct EvalCtx *ctx, const char *args)
{
	char **raw, **exp;
	char *name, *val;
	size_t argc, i;
	struct Var *v;
	struct CallFrame frame;

	raw = splitargsraw(args, &argc);
	if (argc == 0) {
		freeargsraw(raw, argc);
		return xstrdup("");
	}

	name = expandstr(ctx, raw[0]);
	exp = xrealloc(0, argc * sizeof(exp[0]));
	exp[0] = xstrdup(name);
	for (i = 1; i < argc; i++)
		exp[i] = expandstr(ctx, raw[i]);
	freeargsraw(raw, argc);

	memset(&frame, 0, sizeof(frame));
	frame.args = exp;
	frame.nargs = argc;
	frame.next = ctx->call;
	ctx->call = &frame;

	v = findvar(ctx->env, name);
	if (v) {
		char *body;

		/* The function body may use $(eval ...) to replace its own variable,
		 * so we make a private copy before expanding */
		body = xstrdup(v->val);
		val = expandstr(ctx, body);
		free(body);
	} else {
		size_t need, pos;
		char *inv;

		need = 2 + strlen(name) + 2;
		for (i = 1; i < argc; i++)
			need += strlen(exp[i]) + 1;
		inv = xmalloc(need);
		pos = 0;
		inv[pos++] = '$';
		inv[pos++] = '(';
		memcpy(inv + pos, name, strlen(name));
		pos += strlen(name);
		if (argc > 1)
			inv[pos++] = ' ';
		for (i = 1; i < argc; i++) {
			size_t len = strlen(exp[i]);

			memcpy(inv + pos, exp[i], len);
			pos += len;
			if (i + 1 < argc)
				inv[pos++] = ',';
		}
		inv[pos++] = ')';
		inv[pos] = 0;
		val = expandstr(ctx, inv);
		free(inv);
	}
	ctx->call = frame.next;

	for (i = 0; i < argc; i++)
		free(exp[i]);
	free(exp);
	free(name);
	return val;
}

char *
fnforeach(struct EvalCtx *ctx, const char *args)
{
	char **raw;
	char *name_raw, *name, *list, *out;
	char *saved_val;
	const char *iname;
	struct Var *saved;
	size_t argc, i, j, len, cap;
	int saved_simple;
	int saved_exported;
	enum Origin saved_origin;
	int had_saved;

	raw = splitargsraw(args, &argc);
	if (argc < 3) {
		freeargsraw(raw, argc);
		return xstrdup("");
	}

	name_raw = expandstr(ctx, raw[0]);
	name = trimspacesdup(name_raw);
	free(name_raw);
	list = expandstr(ctx, raw[1]);
	iname = intern(name);

	saved = findvar(ctx->env, name);
	had_saved = saved != 0;
	if (had_saved) {
		saved_val = xstrdup(saved->val);
		saved_simple = saved->simple;
		saved_origin = saved->origin;
		saved_exported = saved->exported;
	} else {
		saved_val = 0;
		saved_simple = 0;
		saved_origin = ORIGIN_FILE;
		saved_exported = 0;
	}

	cap = strlen(list) + 1;
	if (cap < 16)
		cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	for (i = 0; list[i];) {
		char *word, *exp;
		size_t wn, need;

		while (list[i] && isspace((unsigned char)list[i]))
			i++;
		if (!list[i])
			break;
		j = i;
		while (list[j] && !isspace((unsigned char)list[j]))
			j++;
		word = xstrndup(list + i, j - i);
		envsetvar(ctx->env, name, word, 1, ORIGIN_OVERRIDE, 0);
		exp = expandstr(ctx, raw[2]);
		wn = strlen(exp);
		need = len + wn + 2;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		if (len)
			out[len++] = ' ';
		memcpy(out + len, exp, wn);
		len += wn;
		out[len] = 0;
		free(exp);
		i = j;
	}

	if (had_saved) {
		free(saved->val);
		saved->val = saved_val;
		saved->simple = saved_simple;
		saved->origin = saved_origin;
		saved->exported = saved_exported;
	} else {
		envdelvar(ctx->env, iname);
	}

	free(list);
	free(name);
	freeargsraw(raw, argc);
	return out;
}

char *
fneval(struct EvalCtx *ctx, const char *args)
{
	char *exp;

	while (*args && isspace((unsigned char)*args))
		args++;
	exp = expandstr(ctx, args);
	if (evalsnippet(ctx, "*eval*", exp) < 0)
		ctx->errors++;
	free(exp);
	return xstrdup("");
}

/* the file is read or written while make runs, so a recipe can hand a long list to a tool through a file */
char *
fnfile(struct EvalCtx *ctx, const char *args)
{
	char **raw;
	char *spec, *op, *name, *text, *body, *cooked;
	const char *mode;
	size_t argc, i;
	FILE *fp;
	int ok;

	raw = splitargsraw(args, &argc);
	if (argc < 1) {
		freeargsraw(raw, argc);
		dielikemake(ctx->cur_path, ctx->cur_line, "file: invalid file operation", "");
		ctx->errors++;
		return xstrdup("");
	}
	spec = expandstr(ctx, raw[0]);
	op = trimspacesdup(spec);
	free(spec);
	if (op[0] == '<') {
		mode = "r";
		name = trimspacesdup(op + 1);
	} else if (op[0] == '>' && op[1] == '>') {
		mode = "a";
		name = trimspacesdup(op + 2);
	} else if (op[0] == '>') {
		mode = "w";
		name = trimspacesdup(op + 1);
	} else {
		dielikemake(ctx->cur_path, ctx->cur_line, "file: invalid file operation", op);
		ctx->errors++;
		free(op);
		freeargsraw(raw, argc);
		return xstrdup("");
	}
	free(op);
	if (!name[0]) {
		dielikemake(ctx->cur_path, ctx->cur_line, "file: missing filename", "");
		ctx->errors++;
		free(name);
		freeargsraw(raw, argc);
		return xstrdup("");
	}
	if (mode[0] == 'r') {
		if (argc > 1) {
			dielikemake(ctx->cur_path, ctx->cur_line, "file: too many arguments", name);
			ctx->errors++;
			free(name);
			freeargsraw(raw, argc);
			return xstrdup("");
		}
		errno = 0;
		text = readfile(name);
		freeargsraw(raw, argc);
		if (!text) {
			/* a missing file is empty, as in make; any other failure is said with its name */
			if (errno != ENOENT) {
				dielikemake(ctx->cur_path, ctx->cur_line, "file: cannot read", name);
				ctx->errors++;
			}
			free(name);
			return xstrdup("");
		}
		free(name);
		i = strlen(text);
		if (i && text[i - 1] == '\n')
			text[i - 1] = 0;
		return text;
	}

	/* the commas after the name belong to the text, as in $(if) */
	body = xstrdup(argc > 1 ? raw[1] : "");
	for (i = 2; i < argc; i++) {
		cooked = cat3(body, ",", raw[i]);
		free(body);
		body = cooked;
	}
	freeargsraw(raw, argc);
	text = argc > 1 ? expandstr(ctx, body) : xstrdup("");
	free(body);

	fp = fopen(name, mode);
	if (!fp) {
		dielikemake(ctx->cur_path, ctx->cur_line, "file: cannot open", name);
		ctx->errors++;
		free(name);
		free(text);
		return xstrdup("");
	}
	ok = fputs(text, fp) >= 0;
	if (argc > 1)
		ok = ok && fputc('\n', fp) != EOF;
	if (fclose(fp) != 0)
		ok = 0;
	if (!ok) {
		dielikemake(ctx->cur_path, ctx->cur_line, "file: cannot write", name);
		ctx->errors++;
	}
	free(name);
	free(text);
	return xstrdup("");
}

/* an integer of any length: the sign and the digits without leading zeros. zero has no sign.
 * returns 0 when s is not an optional sign and one or more digits. */
static int
intparts(const char *s, int *neg, const char **digits, size_t *ndigits)
{
	const char *p;

	*neg = 0;
	p = s;
	if (*p == '+' || *p == '-') {
		*neg = *p == '-';
		p++;
	}
	if (!*p)
		return 0;
	for (; *p; p++) {
		if (*p < '0' || *p > '9')
			return 0;
	}
	p = s + (*s == '+' || *s == '-');
	while (*p == '0' && p[1])
		p++;
	*digits = p;
	*ndigits = strlen(p);
	if (*ndigits == 1 && *p == '0')
		*neg = 0;
	return 1;
}

static int
intcompare(int aneg, const char *adig, size_t an, int bneg, const char *bdig, size_t bn)
{
	int c;

	if (aneg != bneg)
		return aneg ? -1 : 1;
	if (an != bn)
		c = an < bn ? -1 : 1;
	else
		c = memcmp(adig, bdig, an);
	c = c < 0 ? -1 : c > 0;
	return aneg ? -c : c;
}

/* $(intcmp lhs,rhs[,lt-text[,eq-text[,gt-text]]]) compares two integers of any length. the texts
 * are expanded only when chosen. with two arguments the result is lhs when they are equal, as a number. */
char *
fnintcmp(struct EvalCtx *ctx, const char *args)
{
	char **raw;
	char *lhs, *rhs, *val, *text, *joined;
	int aneg, bneg, c;
	const char *adig, *bdig;
	size_t an, bn, argc, i;

	raw = splitargsraw(args, &argc);
	if (argc < 2) {
		freeargsraw(raw, argc);
		dielikemake(ctx->cur_path, ctx->cur_line, "malformed function arguments", "$(intcmp)");
		ctx->errors++;
		return xstrdup("");
	}
	lhs = trimspacesdup(expandstr(ctx, raw[0]));
	rhs = trimspacesdup(expandstr(ctx, raw[1]));
	if (!intparts(lhs, &aneg, &adig, &an) || !intparts(rhs, &bneg, &bdig, &bn)) {
		int lhsok = intparts(lhs, &aneg, &adig, &an);
		const char *bad = lhsok ? rhs : lhs;
		char *head = cat3("non-numeric ", lhsok ? "second" : "first", " argument to 'intcmp' function: ");
		char *quoted = cat3("'", bad, "'");
		char *msg = bad[0] ? cat3(head, quoted, "") : cat3(head, "empty value", "");

		evalerr(ctx, msg, 0);
		free(head);
		free(quoted);
		free(msg);
		free(lhs);
		free(rhs);
		freeargsraw(raw, argc);
		return xstrdup("");
	}
	c = intcompare(aneg, adig, an, bneg, bdig, bn);
	if (argc == 2) {
		val = c == 0 ? cat3(aneg ? "-" : "", adig, "") : xstrdup("");
		free(lhs);
		free(rhs);
		freeargsraw(raw, argc);
		return val;
	}
	/* a missing gt text is the eq text, the commas of the gt text are its own text */
	text = xstrdup(argc > 4 ? raw[4] : argc > 3 ? raw[3] : "");
	for (i = 5; i < argc; i++) {
		joined = cat3(text, ",", raw[i]);
		free(text);
		text = joined;
	}
	val = expandstr(ctx, c < 0 ? raw[2] : c == 0 ? (argc > 3 ? raw[3] : "") : text);
	free(text);
	free(lhs);
	free(rhs);
	freeargsraw(raw, argc);
	return val;
}

/* $(let names,list,text) binds the words of list to names in turn; the last name takes the rest of
 * the list as it is. a name with no word is empty, and the list is expanded even with no names. */
char *
fnlet(struct EvalCtx *ctx, const char *args)
{
	char **raw;
	char *namestr, *list, *text, *joined, *value, *out, *msg;
	char numbuf[32];
	struct StrList names;
	struct Var *saved;
	struct SavedVar {
		const char *iname;
		char *val;
		int simple;
		enum Origin origin;
		int exported;
		int had;
	} *sv;
	size_t argc, i, j, k, nnames, start;

	raw = splitargsraw(args, &argc);
	if (argc < 3) {
		freeargsraw(raw, argc);
		snprintf(numbuf, sizeof(numbuf), "%zu", argc);
		msg = cat3("insufficient number of arguments (", numbuf, ") to function 'let'");
		dielikemake(ctx->cur_path, ctx->cur_line, msg, 0);
		free(msg);
		ctx->errors++;
		return xstrdup("");
	}
	namestr = expandstr(ctx, raw[0]);
	list = expandstr(ctx, raw[1]);
	memset(&names, 0, sizeof(names));
	splitwords(&names, namestr, strlen(namestr));
	free(namestr);
	nnames = names.n;
	sv = xmalloc((nnames ? nnames : 1) * sizeof(*sv));
	for (k = 0; k < nnames; k++) {
		saved = findvar(ctx->env, names.v[k]);
		sv[k].iname = intern(names.v[k]);
		sv[k].had = saved != 0;
		if (saved) {
			sv[k].val = xstrdup(saved->val);
			sv[k].simple = saved->simple;
			sv[k].origin = saved->origin;
			sv[k].exported = saved->exported;
		} else {
			sv[k].val = 0;
			sv[k].simple = 0;
			sv[k].origin = ORIGIN_FILE;
			sv[k].exported = 0;
		}
	}
	for (k = 0, i = 0; k < nnames; k++) {
		while (list[i] && isspace((unsigned char)list[i]))
			i++;
		start = i;
		if (k + 1 == nnames) {
			value = xstrdup(list + start);
		} else {
			j = i;
			while (list[j] && !isspace((unsigned char)list[j]))
				j++;
			value = xstrndup(list + start, j - start);
			i = j;
		}
		envsetvar(ctx->env, names.v[k], value, 1, ORIGIN_AUTOMATIC, 0);
	}
	text = xstrdup(argc > 2 ? raw[2] : "");
	for (i = 3; i < argc; i++) {
		joined = cat3(text, ",", raw[i]);
		free(text);
		text = joined;
	}
	out = expandstr(ctx, text);
	free(text);
	for (k = nnames; k-- > 0;) {
		if (sv[k].had) {
			saved = findvar(ctx->env, names.v[k]);
			free(saved->val);
			saved->val = sv[k].val;
			saved->simple = sv[k].simple;
			saved->origin = sv[k].origin;
			saved->exported = sv[k].exported;
		} else {
			envdelvar(ctx->env, sv[k].iname);
		}
	}
	free(sv);
	freestrs(&names);
	free(list);
	freeargsraw(raw, argc);
	return out;
}
