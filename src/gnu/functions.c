#include "internal.h"

#include <ctype.h>
#include <glob.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* implementations of gnu make builtin functions*/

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

	for (i = 0, j = 0; i < len; i++) {
		unsigned char ch;

		ch = (unsigned char)out[i];
		if (ch == '\n' || ch == '\r') {
			out[j++] = ' ';
			continue;
		}
		out[j++] = out[i];
	}
	while (j > 0 && isspace((unsigned char)out[j - 1]))
		j--;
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
fninfo(const char *text)
{
	fputs(text, stderr);
	fputc('\n', stderr);
	return xstrdup("");
}
