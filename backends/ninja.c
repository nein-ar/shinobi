#include "ninja.h"
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* check so we dont export special vars */
static int
isvarname(const char *s)
{
	size_t i;

	if (!s || !s[0])
		return 0;
	for (i = 0; s[i]; i++) {
		if (!(('a' <= s[i] && s[i] <= 'z') ||
		      ('A' <= s[i] && s[i] <= 'Z') ||
		      ('0' <= s[i] && s[i] <= '9') ||
		      s[i] == '_'))
			return 0;
	}
	return 1;
}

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

static char *
exportenv(const struct Target *t)
{
	size_t i, len, cap;
	char *out;

	cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; i < t->env.n; i++) {
		char *quoted;
		size_t need, nname, nquoted;

		if (!t->env.v[i].exported)
			continue;
		if (!isvarname(t->env.v[i].name))
			continue;
		quoted = shellquote(t->env.v[i].val);
		nname = strlen(t->env.v[i].name);
		nquoted = strlen(quoted);
		need = len + nname + nquoted + 10;
		if (need > cap) {
			while (cap < need)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		memcpy(out + len, "export ", 7);
		len += 7;
		memcpy(out + len, t->env.v[i].name, nname);
		len += nname;
		out[len++] = '=';
		memcpy(out + len, quoted, nquoted);
		len += nquoted;
		out[len++] = ';';
		out[len++] = ' ';
		out[len] = 0;
		free(quoted);
	}
	return out;
}

static char *
joinrecipes(const struct Target *t)
{
	size_t i;
	struct StrList bodies;
	char *s;

	memset(&bodies, 0, sizeof(bodies));
	for (i = 0; i < t->recipes.n; i++) {
		char *body;

		if (t->recipes.n > 1)
			body = cat3("( ", t->recipes.v[i].body, " )");
		else
			body = xstrdup(t->recipes.v[i].body);
		bodies.v = xrealloc(bodies.v, (bodies.n + 1) * sizeof(bodies.v[0]));
		bodies.v[bodies.n++] = body;
	}
	s = joinstrs(&bodies, " && ");
	for (i = 0; i < bodies.n; i++)
		free(bodies.v[i]);
	free(bodies.v);
	return s;
}

/*turn remaining automatic vars into ninja equivalents*/
static char *
localpath(const struct Target *t, const char *path)
{
	size_t n;

	if (!t->owner || !t->owner[0])
		return xstrdup(path);
	n = strlen(t->owner);
	if (strncmp(path, t->owner, n) != 0 || path[n] != '/')
		return xstrdup(path);
	return xstrdup(path + n + 1);
}

static char *
joinlocalprereqs(const struct Target *t)
{
	size_t i;
	struct StrList list;
	char *s;

	memset(&list, 0, sizeof(list));
	for (i = 0; i < t->impprereqs.n; i++) {
		char *name;

		name = localpath(t, t->impprereqs.v[i]);
		addstr(&list, name);
		free(name);
	}
	for (i = 0; i < t->prereqs.n; i++) {
		char *name;

		name = localpath(t, t->prereqs.v[i]);
		addstr(&list, name);
		free(name);
	}
	s = joinstrs(&list, " ");
	freestrs(&list);
	return s;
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
		int mustfree;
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
		mustfree = 0;
		if (s[i + 1] == '$') {
			val = "$$";
		} else if (s[i + 1] == '@') {
			val = localpath(t, t->name);
			mustfree = 1;
		} else if (s[i + 1] == '<') {
			const char *prereq;

			prereq = firstprereq(t);
			val = prereq ? localpath(t, prereq) : xstrdup("");
			mustfree = 1;
		} else if (s[i + 1] == '^' || s[i + 1] == '+' || s[i + 1] == '?') {
			val = joinlocalprereqs(t);
			mustfree = 1;
		}

		if (!val) {
			if (len + 3 > cap) {
				cap = len + (n - i) + 3;
				out = xrealloc(out, cap);
			}
			out[len++] = '$';
			out[len++] = '$';
			continue;
		}

		vlen = strlen(val);
		if (len + vlen + 1 > cap) {
			cap = len + vlen + (n - i) + 1;
			out = xrealloc(out, cap);
		}
		memcpy(out + len, val, vlen);
		len += vlen;
		if (mustfree)
			free((char *)val);
		i++;
	}
	out[len] = 0;
	return out;
}

static char *
rulecmd(const struct Target *t)
{
	char *cmd, *env, *full, *xlat;

	cmd = joinrecipes(t);
	env = exportenv(t);
	full = cat3(env, cmd, "");
	xlat = translateauto(full, t);
	free(full);
	free(env);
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
	fprintf(fp, "# this file was generated from a makefile by shinobi\n");
	if (root)
		fprintf(fp, "build __shin_always_build__: phony\n\n");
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
			if (graph->v[i].phony)
				fprintf(fp, " __shin_always_build__");
			for (j = 0; j < graph->v[i].impprereqs.n; j++)
				fprintf(fp, " %s", graph->v[i].impprereqs.v[j]);
			for (j = 0; j < graph->v[i].prereqs.n; j++)
				fprintf(fp, " %s", graph->v[i].prereqs.v[j]);
			if (graph->v[i].order_only.n) {
				fprintf(fp, " ||");
				for (j = 0; j < graph->v[i].order_only.n; j++)
					fprintf(fp, " %s", graph->v[i].order_only.v[j]);
			}
			fprintf(fp, "\n");
			if (prefix && prefix[0])
				fprintf(fp, "  description = [%s] build %s\n\n", prefix, graph->v[i].name);
			else
				fprintf(fp, "  description = build %s\n\n", graph->v[i].name);
		} else if (graph->v[i].defined || graph->v[i].prereqs.n > 0 ||
		           graph->v[i].impprereqs.n > 0 || graph->v[i].order_only.n > 0) {
			fprintf(fp, "build %s: phony", graph->v[i].name);
			if (graph->v[i].phony)
				fprintf(fp, " __shin_always_build__");
			for (j = 0; j < graph->v[i].impprereqs.n; j++)
				fprintf(fp, " %s", graph->v[i].impprereqs.v[j]);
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
