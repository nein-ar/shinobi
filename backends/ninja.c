#include "ninja.h"
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ninja backend */

struct Rule {
	char *cmd;
	int id;
};

static void
emitrule(FILE *fp, const char *cmd, int id)
{
	fprintf(fp, "rule r%d\n", id);
	fprintf(fp, "  command = %s\n\n", cmd);
}

static char *
joinrecipes(const struct Target *t)
{
	size_t i;
	struct StrList bodies;
	char *s;

	memset(&bodies, 0, sizeof(bodies));
	for (i = 0; i < t->recipes.n; i++) {
		bodies.v = xrealloc(bodies.v, (bodies.n + 1) * sizeof(bodies.v[0]));
		bodies.v[bodies.n++] = t->recipes.v[i].body;
	}
	s = joinstrs(&bodies, " && ");
	free(bodies.v);
	return s;
}

/*turn remaining automatic vars into ninja equivalents*/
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
			val = "$$";
		} else if (s[i + 1] == '@') {
			val = "$out";
		} else if (s[i + 1] == '<') {
			val = t->prereqs.n == 1 ? "$in" : (t->prereqs.n ? t->prereqs.v[0] : "");
		} else if (s[i + 1] == '^' || s[i + 1] == '+' || s[i + 1] == '?') {
			val = "$in";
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

static char *
rulecmd(const struct Target *t)
{
	char *cmd, *xlat;

	cmd = joinrecipes(t);
	xlat = translateauto(cmd, t);
	free(cmd);
	return xlat;
}

static int
findrule(struct Rule *rules, size_t n, const char *cmd)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (strcmp(rules[i].cmd, cmd) == 0)
			return rules[i].id;
	}
	return 0;
}

static int
genninjafile(const struct Graph *graph, const char *path, const char *prefix, int root)
{
	FILE *fp;
	size_t i, j;
	int ruleid;
	struct Rule *rules;
	size_t nrules;

	for (i = 0; i < graph->nsubs; i++) {
		char *childpath;

		childpath = joinpath(graph->subs[i].cwd, "build.ninja");
		if (genninjafile(&graph->subs[i].graph, childpath, graph->subs[i].prefix, 0) < 0) {
			free(childpath);
			return -1;
		}
		free(childpath);
	}

	fp = fopen(path, "w");
	if (!fp)
		return -1;

	ruleid = 0;
	rules = 0;
	nrules = 0;
	for (i = 0; i < graph->nsubs; i++)
		fprintf(fp, "subninja %s/build.ninja\n", graph->subs[i].prefix);
	if (graph->nsubs)
		fputc('\n', fp);
	for (i = 0; i < graph->n; i++) {
		if (!targetownedby(&graph->v[i], prefix))
			continue;
		if (graph->v[i].recipes.n > 0) {
			char *cmd;
			int id;

			cmd = rulecmd(&graph->v[i]);
			id = findrule(rules, nrules, cmd);
			if (!id) {
				id = ++ruleid;
				emitrule(fp, cmd, id);
				rules = xrealloc(rules, (nrules + 1) * sizeof(rules[0]));
				rules[nrules].cmd = cmd;
				rules[nrules].id = id;
				nrules++;
			} else {
				free(cmd);
			}
			fprintf(fp, "build %s: r%d", graph->v[i].name, id);
			for (j = 0; j < graph->v[i].prereqs.n; j++)
				fprintf(fp, " %s", graph->v[i].prereqs.v[j]);
			if (graph->v[i].order_only.n) {
				fprintf(fp, " ||");
				for (j = 0; j < graph->v[i].order_only.n; j++)
					fprintf(fp, " %s", graph->v[i].order_only.v[j]);
			}
			fprintf(fp, "\n\n");
		} else if (graph->v[i].defined || graph->v[i].prereqs.n > 0 || graph->v[i].order_only.n > 0) {
			fprintf(fp, "build %s: phony", graph->v[i].name);
			for (j = 0; j < graph->v[i].prereqs.n; j++)
				fprintf(fp, " %s", graph->v[i].prereqs.v[j]);
			if (graph->v[i].order_only.n) {
				fprintf(fp, " ||");
				for (j = 0; j < graph->v[i].order_only.n; j++)
					fprintf(fp, " %s", graph->v[i].order_only.v[j]);
			}
			fprintf(fp, "\n\n");
		}
	}
	if (root && defaulttarget(graph, prefix))
		fprintf(fp, "default %s\n", defaulttarget(graph, prefix)->name);

	fclose(fp);
	for (i = 0; i < nrules; i++)
		free(rules[i].cmd);
	free(rules);
	return 0;
}

int
genninja(const struct Graph *graph, const char *path)
{
	return genninjafile(graph, path, 0, 1);
}
