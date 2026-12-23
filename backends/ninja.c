#include "ninja.h"
#include "internal.h"

#include <stdio.h>
#include <unistd.h>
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
	fprintf(fp, "  command = %s\n", cmd);
	fprintf(fp, "  generator = 1\n\n");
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
escapeninja(const char *s, int path)
{
	size_t i, n, nescc, j;
	char *out, *norm;

	/* a/../b and b are the same file to ninja */
	norm = path ? normpath(s) : 0;
	if (norm)
		s = norm;
	n = strlen(s);
	nescc = 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '$' || (path && (s[i] == ' ' || s[i] == ':')))
			nescc++;
	}
	out = xmalloc(n + nescc + 1);
	j = 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '$' || (path && (s[i] == ' ' || s[i] == ':')))
			out[j++] = '$';
		out[j++] = s[i];
	}
	out[j] = 0;
	free(norm);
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
		/* "export " + name + '=' + value + "; " + nul. */
		need = len + 7 + nname + 1 + nquoted + 2 + 1;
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
normalizebody(const char *s)
{
	size_t i, n, j, cap;
	char *out;

	n = strlen(s);
	cap = n * 2 + 1;
	out = xmalloc(cap);
	j = 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '\\' && i + 1 < n && s[i + 1] == '\n') {
			i++;
		} else if (s[i] == '\n') {
			while (j > 0 && out[j - 1] == ' ')
				j--;
			if (j > 0)
				out[j++] = ';';
			out[j++] = ' ';
		} else {
			out[j++] = s[i];
		}
	}
	while (j > 0 && (out[j - 1] == ' ' || out[j - 1] == ';'))
		j--;
	out[j] = 0;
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
		char *normalized, *body;

		normalized = normalizebody(t->recipes.v[i].body);
		if (t->recipes.n > 1) {
			char *quoted = shellquote(normalized);
			body = cat3("sh -c ", quoted, "");
			free(quoted);
			free(normalized);
		} else {
			body = normalized;
		}
		bodies.v = xrealloc(bodies.v, (bodies.n + 1) * sizeof(bodies.v[0]));
		bodies.v[bodies.n++] = body;
	}
	s = joinstrs(&bodies, " && ");
	for (i = 0; i < bodies.n; i++)
		free(bodies.v[i]);
	free(bodies.v);
	return s;
}

static char *
rulecmd(const struct Target *t)
{
	char *cmd, *env, *full, *escaped;

	cmd = joinrecipes(t);
	env = exportenv(t);
	full = cat3(env, cmd, "");
	escaped = escapeninja(full, 0);
	free(full);
	free(env);
	free(cmd);
	return escaped;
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
wanteddefault(const struct Graph *graph, const char *prefix)
{
	const struct Target *t;
	size_t i;

	t = defaulttarget(graph, prefix);
	if (t && t->wanted)
		return t;
	for (i = 0; i < graph->n; i++) {
		if (!targetownedby(&graph->v[i], prefix))
			continue;
		if (graph->v[i].wanted)
			return &graph->v[i];
	}
	return 0;
}

/* a sub-makefile may name its parent or a sibling again, as libiconv does,
 * and samu rejects the same file read twice. emit each one once, root first */
static char **emitted;
static size_t nemitted;

static int
claimsub(const char *prefix)
{
	char *norm;
	size_t i;

	norm = normpath(prefix);
	for (i = 0; i < nemitted; i++) {
		if (strcmp(emitted[i], norm) == 0) {
			free(norm);
			return 0;
		}
	}
	emitted = xrealloc(emitted, (nemitted + 1) * sizeof(emitted[0]));
	emitted[nemitted++] = norm;
	return 1;
}

/* -lname as a prerequisite is a link flag for the recipe, not a file to build first */
static int
isliblink(const char *name)
{
	const char *base = strrchr(name, '/');

	base = base ? base + 1 : name;
	return base[0] == '-' && base[1] == 'l' && base[2];
}

/* a target is declared once across every build.ninja: the file written first (a sub make) wins */
static char **declared;
static size_t ndeclared;

static int
claimtarget(const char *name)
{
	size_t i;
	char *norm;

	norm = normpath(name);
	for (i = 0; i < ndeclared; i++) {
		if (strcmp(declared[i], norm) == 0) {
			free(norm);
			return 0;
		}
	}
	declared = xrealloc(declared, (ndeclared + 1) * sizeof(declared[0]));
	declared[ndeclared++] = norm;
	return 1;
}

/* .SECONDARY: a missing file made by nothing is not newer */
static int
fileless(const struct Graph *graph, const char *prefix, const char *name)
{
	const struct Target *t;

	if (!graph->secondary || (prefix && prefix[0]))
		return 0;
	t = findctarget(graph, name);
	return t && !t->phony && t->recipes.n > 0 && access(name, F_OK) != 0;
}

static int
genninjafile(const struct Graph *graph, const char *path, const char *prefix, int root)
{
	FILE *fp;
	size_t i, j;
	int ruleid, pass;
	size_t nlate;
	struct Rule *rules;
	size_t nrules;
	char *escaped;
	char *skip;

	if (root)
		claimsub(prefix ? prefix : ".");
	skip = xmalloc(graph->nsubs + 1);
	memset(skip, 0, graph->nsubs + 1);
	for (i = 0; i < graph->nsubs; i++) {
		if (usesub(graph, i) && !claimsub(graph->subs[i].prefix))
			skip[i] = 1;
	}
	for (i = 0; i < graph->nsubs; i++) {
		if (!usesub(graph, i) || skip[i])
			continue;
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
	for (i = 0; i < graph->nsubs; i++) {
		if (!usesub(graph, i) || skip[i])
			continue;
		fprintf(fp, "subninja %s/build.ninja\n", graph->subs[i].prefix);
	}
	for (i = 0; i < graph->nsubs; i++) {
		if (usesub(graph, i) && !skip[i]) {
			fputc('\n', fp);
			break;
		}
	}
	/* targets with recipes first */
	for (pass = 0; pass < 2; pass++)
	for (i = 0; i < graph->n; i++) {
		if ((graph->v[i].recipes.n > 0) != (pass == 0))
			continue;
		if (!targetownedby(&graph->v[i], prefix))
			continue;
		if (!claimtarget(graph->v[i].name))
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
			escaped = escapeninja(graph->v[i].name, 1);
			fputs("build ", fp);
			fputs(escaped, fp);
			fprintf(fp, ": r%d", id);
			free(escaped);
			if (graph->v[i].phony)
				fprintf(fp, " __shin_always_build__");
			nlate = 0;
			for (j = 0; j < graph->v[i].impprereqs.n; j++) {
				if (isliblink(graph->v[i].impprereqs.v[j]))
					continue;
				if (fileless(graph, prefix, graph->v[i].impprereqs.v[j])) {
					nlate++;
					continue;
				}
				escaped = escapeninja(graph->v[i].impprereqs.v[j], 1);
				fprintf(fp, " %s", escaped);
				free(escaped);
			}
			for (j = 0; j < graph->v[i].prereqs.n; j++) {
				if (isliblink(graph->v[i].prereqs.v[j]))
					continue;
				if (fileless(graph, prefix, graph->v[i].prereqs.v[j])) {
					nlate++;
					continue;
				}
				escaped = escapeninja(graph->v[i].prereqs.v[j], 1);
				fprintf(fp, " %s", escaped);
				free(escaped);
			}
			if (graph->v[i].order_only.n || nlate) {
				fprintf(fp, " ||");
				for (j = 0; j < graph->v[i].order_only.n; j++) {
					escaped = escapeninja(graph->v[i].order_only.v[j], 1);
					fprintf(fp, " %s", escaped);
					free(escaped);
				}
				for (j = 0; nlate && j < graph->v[i].impprereqs.n; j++) {
					if (isliblink(graph->v[i].impprereqs.v[j]) ||
					    !fileless(graph, prefix, graph->v[i].impprereqs.v[j]))
						continue;
					escaped = escapeninja(graph->v[i].impprereqs.v[j], 1);
					fprintf(fp, " %s", escaped);
					free(escaped);
				}
				for (j = 0; nlate && j < graph->v[i].prereqs.n; j++) {
					if (isliblink(graph->v[i].prereqs.v[j]) ||
					    !fileless(graph, prefix, graph->v[i].prereqs.v[j]))
						continue;
					escaped = escapeninja(graph->v[i].prereqs.v[j], 1);
					fprintf(fp, " %s", escaped);
					free(escaped);
				}
			}
			fprintf(fp, "\n");
			if (prefix && prefix[0])
				fprintf(fp, "  description = [%s] build %s\n\n", prefix, graph->v[i].name);
			else
				fprintf(fp, "  description = build %s\n\n", graph->v[i].name);
		} else if (graph->v[i].defined || graph->v[i].prereqs.n > 0 ||
		           graph->v[i].impprereqs.n > 0 || graph->v[i].order_only.n > 0) {
			escaped = escapeninja(graph->v[i].name, 1);
			fputs("build ", fp);
			fputs(escaped, fp);
			fputs(": phony", fp);
			free(escaped);
			if (graph->v[i].phony)
				fprintf(fp, " __shin_always_build__");
			for (j = 0; j < graph->v[i].impprereqs.n; j++) {
				if (isliblink(graph->v[i].impprereqs.v[j]))
					continue;
				escaped = escapeninja(graph->v[i].impprereqs.v[j], 1);
				fprintf(fp, " %s", escaped);
				free(escaped);
			}
			for (j = 0; j < graph->v[i].prereqs.n; j++) {
				if (isliblink(graph->v[i].prereqs.v[j]))
					continue;
				escaped = escapeninja(graph->v[i].prereqs.v[j], 1);
				fprintf(fp, " %s", escaped);
				free(escaped);
			}
			if (graph->v[i].order_only.n) {
				fprintf(fp, " ||");
				for (j = 0; j < graph->v[i].order_only.n; j++) {
					escaped = escapeninja(graph->v[i].order_only.v[j], 1);
					fprintf(fp, " %s", escaped);
					free(escaped);
				}
			}
			fprintf(fp, "\n\n");
		}
	}
	if (root && wanteddefault(graph, prefix)) {
		escaped = escapeninja(wanteddefault(graph, prefix)->name, 1);
		fprintf(fp, "default %s\n", escaped);
		free(escaped);
	}

	fclose(fp);
	for (i = 0; i < nrules; i++)
		free(rules[i].cmd);
	free(rules);
	free(skip);
	return 0;
}

int
genninja(const struct Graph *graph, const char *path)
{
	return genninjafile(graph, path, 0, 1);
}
