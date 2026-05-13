#include "compcmd.h"
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* compile_commands.json backend */

static void
emitjson(FILE *fp, const char *s)
{
	size_t i;

	for (i = 0; s[i]; i++) {
		switch (s[i]) {
		case '"':
		case '\\':
			fputc('\\', fp);
			fputc(s[i], fp);
			break;
		case '\n':
			fputs("\\n", fp);
			break;
		case '\r':
			fputs("\\r", fp);
			break;
		case '\t':
			fputs("\\t", fp);
			break;
		default:
			fputc(s[i], fp);
			break;
		}
	}
}

static int
hassuffix(const char *s, const char *suffix)
{
	size_t ns, nfx;

	ns = strlen(s);
	nfx = strlen(suffix);
	return ns >= nfx && strcmp(s + ns - nfx, suffix) == 0;
}

static int
issource(const char *path)
{
	static const char *const exts[] = {
	    ".c", ".cc", ".cpp", ".cxx", ".c++", ".m", ".mm", 0};
	size_t i;

	for (i = 0; exts[i]; i++) {
		if (hassuffix(path, exts[i]))
			return 1;
	}
	return 0;
}

static int
iscompile(const struct Target *t)
{
	const char *src;

	if (t->recipes.n != 1 || totalprereqs(t) != 1)
		return 0;
	src = firstprereq(t);
	if (!src || !issource(src))
		return 0;
	if (strstr(t->recipes.v[0].body, " -c ") || strstr(t->recipes.v[0].body, "\t-c ") ||
	    strstr(t->recipes.v[0].body, " -c\t") || hassuffix(t->recipes.v[0].body, " -c"))
		return 1;
	return strstr(t->recipes.v[0].body, "$<") != 0;
}

static char *
translateauto(const char *s, const struct Target *t)
{
	size_t i, n, cap, len;
	char *out;

	n = strlen(s);
	cap = n + 1;
	len = 0;
	out = xmalloc(cap);
	for (i = 0; i < n; i++) {
		const char *val;
		size_t vlen;

		if (s[i] != '$' || i + 1 >= n) {
			if (len + 2 > cap) {
				cap *= 2;
				out = xrealloc(out, cap);
			}
			out[len++] = s[i];
			continue;
		}

		val = 0;
		if (s[i + 1] == '$') {
			val = "$";
		} else if (s[i + 1] == '@') {
			val = t->name;
		} else if (s[i + 1] == '<') {
			val = firstprereq(t);
			if (!val)
				val = "";
		} else if (s[i + 1] == '^' || s[i + 1] == '+' || s[i + 1] == '?') {
			val = firstprereq(t);
			if (!val)
				val = "";
		}

		if (!val) {
			if (len + 2 > cap) {
				cap *= 2;
				out = xrealloc(out, cap);
			}
			out[len++] = s[i];
			continue;
		}

		vlen = strlen(val);
		if (len + vlen + 1 > cap) {
			cap = len + vlen + (n - i) + 1;
			out = xrealloc(out, cap);
		}
		memcpy(out + len, val, vlen);
		len += vlen;
		i++;
	}
	out[len] = 0;
	return out;
}

int
gencompcmd(const struct Graph *graph, const char *path)
{
	FILE *fp;
	size_t i;
	int first;
	char cwd[4096];

	fp = fopen(path, "w");
	if (!fp)
		return -1;
	if (!getcwd(cwd, sizeof(cwd))) {
		fclose(fp);
		return -1;
	}

	fprintf(fp, "[\n");
	first = 1;
	for (i = 0; i < graph->n; i++) {
		char *cmd;

		if (!iscompile(&graph->v[i]))
			continue;
		cmd = translateauto(graph->v[i].recipes.v[0].body, &graph->v[i]);
		if (!first)
			fprintf(fp, ",\n");
		first = 0;
		fprintf(fp, "  {\n");
		fprintf(fp, "    \"directory\": \"");
		emitjson(fp, cwd);
		fprintf(fp, "\",\n");
		fprintf(fp, "    \"command\": \"");
		emitjson(fp, cmd);
		fprintf(fp, "\",\n");
		fprintf(fp, "    \"file\": \"");
		emitjson(fp, firstprereq(&graph->v[i]));
		fprintf(fp, "\",\n");
		fprintf(fp, "    \"output\": \"");
		emitjson(fp, graph->v[i].name);
		fprintf(fp, "\"\n");
		fprintf(fp, "  }");
		free(cmd);
	}
	fprintf(fp, "\n]\n");
	fclose(fp);
	return 0;
}
