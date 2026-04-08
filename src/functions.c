#include "internal.h"

#include <ctype.h>
#include <glob.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* implementations of gnu make builtin functions*/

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
