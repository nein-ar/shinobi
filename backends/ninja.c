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
joinprereqs(const struct Target *t)
{
	size_t i;
	char *s;

	s = xstrdup("");
	for (i = 0; i < t->prereqs.n; i++) {
		char *next;

		next = s[0] ? cat3(s, " ", t->prereqs.v[i]) : xstrdup(t->prereqs.v[i]);
		free(s);
		s = next;
	}
	return s;
}

static char *
joinrecipes(const struct Target *t)
{
	size_t i;
	char *s;

	s = xstrdup("");
	for (i = 0; i < t->recipes.n; i++) {
		char *next;

		next = s[0] ? cat3(s, " && ", t->recipes.v[i]) : xstrdup(t->recipes.v[i]);
		free(s);
		s = next;
	}
	return s;
}

static char *
replaceall(const char *s, const char *from, const char *to)
{
	size_t nfrom, nto, ns, count, i, j;
	char *out;
	const char *p;

	if (!from || !from[0])
		return xstrdup(s);
	nfrom = strlen(from);
	nto = strlen(to);
	ns = strlen(s);
	count = 0;
	for (p = s; (p = strstr(p, from)) != 0; p += nfrom)
		count++;
	out = xmalloc(ns + count * (nto - nfrom) + 1);
	for (i = 0, j = 0; i < ns;) {
		if (i + nfrom <= ns && memcmp(s + i, from, nfrom) == 0) {
			memcpy(out + j, to, nto);
			j += nto;
			i += nfrom;
			continue;
		}
		out[j++] = s[i++];
	}
	out[j] = 0;
	return out;
}

static char *
rulecmd(const struct Target *t)
{
	char *cmd, *deps, *tmp;

	cmd = joinrecipes(t);
	if (!cmd[0])
		return cmd;
	tmp = replaceall(cmd, t->name, "$out");
	free(cmd);
	cmd = tmp;
	deps = joinprereqs(t);
	if (deps[0]) {
		tmp = replaceall(cmd, deps, "$in");
		free(cmd);
		cmd = tmp;
		if (t->prereqs.n == 1) {
			tmp = replaceall(cmd, t->prereqs.v[0], "$in");
			free(cmd);
			cmd = tmp;
		}
	}
	free(deps);
	return cmd;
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

static const struct Target *
findtarget(const struct Graph *graph, const char *name)
{
	size_t i;

	for (i = 0; i < graph->n; i++) {
		if (strcmp(graph->v[i].name, name) == 0)
			return &graph->v[i];
	}
	return 0;
}

static const char *
defaulttarget(const struct Graph *graph)
{
	size_t i;

	if (findtarget(graph, "all"))
		return "all";
	for (i = 0; i < graph->n; i++) {
		if (strcmp(graph->v[i].name, "clean") == 0 || strcmp(graph->v[i].name, "fmt") == 0)
			continue;
		if (graph->v[i].recipes.n > 0 || graph->v[i].prereqs.n > 0 || graph->v[i].order_only.n > 0)
			return graph->v[i].name;
	}
	return 0;
}

int
genninja(const struct Graph *graph, const char *path)
{
	FILE *fp;
	size_t i, j;
	int ruleid;
	struct Rule *rules;
	size_t nrules;

	fp = fopen(path, "w");
	if (!fp)
		return -1;

	ruleid = 0;
	rules = 0;
	nrules = 0;
	for (i = 0; i < graph->n; i++) {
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
		} else if (graph->v[i].prereqs.n > 0 || graph->v[i].order_only.n > 0) {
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
	if (defaulttarget(graph))
		fprintf(fp, "default %s\n", defaulttarget(graph));

	fclose(fp);
	for (i = 0; i < nrules; i++)
		free(rules[i].cmd);
	free(rules);
	return 0;
}
