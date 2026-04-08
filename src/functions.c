#include "internal.h"

#include <ctype.h>
#include <glob.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* implementations of gnu make builtin functions*/

static int
matchword(const char *pat, size_t npat, const char *word, size_t nword)
{
	const char *pct;
	size_t pre, suf;

	pct = memchr(pat, '%', npat);
	if (!pct)
		return npat == nword && memcmp(pat, word, npat) == 0;
	pre = (size_t)(pct - pat);
	suf = npat - pre - 1;
	if (nword < pre + suf)
		return 0;
	if (memcmp(pat, word, pre) != 0)
		return 0;
	if (memcmp(pct + 1, word + nword - suf, suf) != 0)
		return 0;
	return 1;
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
	size_t cap, len, i, j, p0, p1;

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

		keep = 0;
		for (p0 = 0; patterns[p0] && !keep;) {
			while (patterns[p0] && isspace((unsigned char)patterns[p0]))
				p0++;
			if (!patterns[p0])
				break;
			p1 = p0;
			while (patterns[p1] && !isspace((unsigned char)patterns[p1]))
				p1++;
			if (matchword(patterns + p0, p1 - p0, text + i, j - i))
				keep = 1;
			p0 = p1;
		}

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
