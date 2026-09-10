#include "compdb.h"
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
	    ".c", ".cc", ".C", ".cpp", ".cxx", ".c++", ".m", ".mm", 0};
	size_t i;

	for (i = 0; exts[i]; i++) {
		if (hassuffix(path, exts[i]))
			return 1;
	}
	return 0;
}

static int
argboundary(char c)
{
	return c == 0 || c == ' ' || c == '\t' || c == '\n' || c == ';' || c == '&' || c == '|' ||
	       c == '(' || c == ')' || c == '\'' || c == '"';
}

static int
hasarg(const char *command, const char *arg)
{
	size_t n;
	const char *p;

	n = strlen(arg);
	for (p = command; (p = strstr(p, arg)) != 0; p++) {
		if ((p == command || argboundary(p[-1])) && argboundary(p[n]))
			return 1;
	}
	return 0;
}

static int
findcompile(const struct Target *t, const char **source, const char **command)
{
	size_t i, j, nowner, nprereqs;

	for (i = 0; i < t->recipes.n; i++) {
		const char *body, *fallback;

		body = t->recipes.v[i].body;
		if (!hasarg(body, "-c"))
			continue;
		fallback = 0;
		nowner = t->owner ? strlen(t->owner) : 0;
		nprereqs = t->impprereqs.n + t->prereqs.n;
		for (j = 0; j < nprereqs; j++) {
			const char *p, *local;

			p = j < t->impprereqs.n ? t->impprereqs.v[j] :
			                                 t->prereqs.v[j - t->impprereqs.n];
			if (!issource(p))
				continue;
			if (!fallback)
				fallback = p;
			local = nowner && strncmp(p, t->owner, nowner) == 0 && p[nowner] == '/'
			            ? p + nowner + 1 : p;
			if (hasarg(body, local)) {
				fallback = p;
				break;
			}
		}
		if (fallback) {
			*source = fallback;
			*command = body;
			return 1;
		}
	}
	return 0;
}

static char *
fullpath(const char *cwd, const char *path)
{
	char *joined, *normalized;

	joined = joinpath(cwd, path);
	normalized = normpath(joined);
	free(joined);
	return normalized;
}

static void
emitgraph(FILE *fp, const struct Graph *graph, const char *prefix, const char *cwd, int *first)
{
	size_t i;

	for (i = 0; i < graph->n; i++) {
		const struct Target *t;
		const char *command, *source;
		char *directory, *file, *output;
		size_t nowner;

		t = &graph->v[i];
		if (!targetownedby(t, prefix))
			continue;
		if (!findcompile(t, &source, &command))
			continue;
		directory = fullpath(cwd, t->owner ? t->owner : "");
		file = fullpath(cwd, source);
		output = fullpath(cwd, t->name);
		nowner = t->owner ? strlen(t->owner) : 0;
		if (nowner && strncmp(command, "cd ", 3) == 0 &&
		    strncmp(command + 3, t->owner, nowner) == 0 &&
		    strncmp(command + 3 + nowner, " && ", 4) == 0)
			command += 3 + nowner + 4;
		if (!*first)
			fprintf(fp, ",\n");
		*first = 0;
		fprintf(fp, "  {\n");
		fprintf(fp, "    \"directory\": \"");
		emitjson(fp, directory);
		fprintf(fp, "\",\n");
		fprintf(fp, "    \"command\": \"");
		emitjson(fp, command);
		fprintf(fp, "\",\n");
		fprintf(fp, "    \"file\": \"");
		emitjson(fp, file);
		fprintf(fp, "\",\n");
		fprintf(fp, "    \"output\": \"");
		emitjson(fp, output);
		fprintf(fp, "\"\n");
		fprintf(fp, "  }");
		free(directory);
		free(file);
		free(output);
	}
	for (i = 0; i < graph->nsubs; i++) {
		if (usesub(graph, i))
			emitgraph(fp, &graph->subs[i].graph, graph->subs[i].prefix, cwd, first);
	}
}

int
gencompdb(const struct Graph *graph, const char *path)
{
	FILE *fp;
	int first, failed;
	char *cwd;

	fp = fopen(path, "w");
	if (!fp)
		return -1;
	cwd = getcwddup();
	if (!cwd) {
		fclose(fp);
		return -1;
	}

	fprintf(fp, "[\n");
	first = 1;
	emitgraph(fp, graph, 0, cwd, &first);
	fprintf(fp, "\n]\n");
	failed = ferror(fp);
	free(cwd);
	if (fclose(fp) != 0)
		failed = 1;
	return failed ? -1 : 0;
}
