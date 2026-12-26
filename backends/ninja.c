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
exportenv(const struct Env *env)
{
	size_t i, len, cap;
	char *out;

	cap = 16;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;
	for (i = 0; i < env->n; i++) {
		char *quoted;
		size_t need, nname, nquoted;

		/* a command line definition reaches the recipes and so the sub-makes they start, as in make */
		if (!env->v[i].exported && !(env->v[i].origin == ORIGIN_COMMAND && !env->v[i].unexported))
			continue;
		if (!isvarname(env->v[i].name))
			continue;
		quoted = shellquote(env->v[i].val);
		nname = strlen(env->v[i].name);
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
		memcpy(out + len, env->v[i].name, nname);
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

/* a variable named by unexport may still come from the process environment, which the
 * recipe shell inherits, so it is unset in the recipe */
static char *
unsetenv_cmds(const struct Env *env)
{
	size_t i;
	char *out, *piece, *next;

	out = xstrdup("");
	for (i = 0; i < env->n; i++) {
		if (!env->v[i].unexported || !isvarname(env->v[i].name))
			continue;
		piece = cat3("unset ", env->v[i].name, "; ");
		next = cat3(out, piece, "");
		free(out);
		free(piece);
		out = next;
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

/* the shell line of a recipe, as make runs it: SHELL, then .SHELLFLAGS, then the line as one argument */
static char *
shellspec(const struct Graph *graph)
{
	return cat3(graph->shell, " ", graph->shellflags);
}

/* a recipe line with its trailing blanks removed, its own text otherwise */
static char *
trimright(const char *s)
{
	size_t n;
	char *out;

	n = strlen(s);
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t'))
		n--;
	out = xmalloc(n + 1);
	memcpy(out, s, n);
	out[n] = 0;
	return out;
}

/* the text of a script passed to the shell as one argument. a backslash and a newline are written as escapes
 * that printf %b reads back, so the shell sees the script as it was written, with its lines and quoting */
static char *
shellscript(const struct Graph *graph, const char *script)
{
	size_t i, n;
	char *escaped, *quoted, *spec, *head, *out;

	escaped = xmalloc(2 * strlen(script) + 1);
	n = 0;
	for (i = 0; script[i]; i++) {
		if (script[i] == '\\') {
			escaped[n++] = '\\';
			escaped[n++] = '\\';
		} else if (script[i] == '\n') {
			escaped[n++] = '\\';
			escaped[n++] = 'n';
		} else {
			escaped[n++] = script[i];
		}
	}
	escaped[n] = 0;
	quoted = shellquote(escaped);
	free(escaped);
	spec = shellspec(graph);
	head = cat3(spec, " \"$(printf '%b' ", quoted);
	free(spec);
	free(quoted);
	out = cat3(head, ")\"", "");
	free(head);
	return out;
}

static char *
joinrecipes(const struct Graph *graph, const struct Target *t)
{
	size_t i;
	struct StrList bodies;
	char *s, *spec;
	int wrap;

	memset(&bodies, 0, sizeof(bodies));
	spec = shellspec(graph);
	wrap = t->recipes.n > 1 || strcmp(graph->shell, SHELL_DEFAULT) != 0 ||
	       strcmp(graph->shellflags, SHELLFLAGS_DEFAULT) != 0;
	for (i = 0; i < t->recipes.n; i++) {
		const char *raw = t->recipes.v[i].body;
		char *body;

		if (strchr(raw, '\n')) {
			char *line = trimright(raw);

			body = shellscript(graph, line);
			free(line);
		} else {
			char *normalized = normalizebody(raw);

			/* an ignored line gets its own shell: an exit, a comment or a trailing separator
			 * in it would otherwise reach the group around it */
			if (wrap || t->recipes.v[i].ignore) {
				char *quoted = shellquote(normalized);

				body = cat3(spec, " ", quoted);
				free(quoted);
				free(normalized);
			} else {
				body = normalized;
			}
		}
		if (t->recipes.v[i].ignore) {
			/* the status is dropped inside the group, so a failure of an earlier line still ends the chain */
			char *kept = cat3("{ ", body, " || true; }");

			free(body);
			body = kept;
		}
		bodies.v = xrealloc(bodies.v, (bodies.n + 1) * sizeof(bodies.v[0]));
		bodies.v[bodies.n++] = body;
	}
	free(spec);
	s = joinstrs(&bodies, " && ");
	for (i = 0; i < bodies.n; i++)
		free(bodies.v[i]);
	free(bodies.v);
	return s;
}

/* .ONESHELL: the whole recipe is one script for one shell, so a variable or a cd holds from one line to the
 * next and the flags of the shell, such as -e, decide how a failing line ends it */
static char *
joinscript(const struct Graph *graph, const struct Target *t)
{
	size_t i;
	struct StrList lines;
	char *joined, *script;

	memset(&lines, 0, sizeof(lines));
	for (i = 0; i < t->recipes.n; i++) {
		const struct Recipe *r = &t->recipes.v[i];
		char *text = trimright(r->body);
		char *line = text;

		/* the prefixes of a later line are script, they were only read off so the expansion would not */
		if (i > 0 && r->prefix && r->prefix[0]) {
			line = cat3(r->prefix, text, "");
			free(text);
		}
		if (line[0])
			addstr(&lines, line);
		free(line);
	}
	joined = joinstrs(&lines, "\n");
	freestrs(&lines);
	script = shellscript(graph, joined);
	free(joined);
	/* only the dash of the first line counts for the whole script, as the reference make has it: ninja
	 * has no per-edge ignore, so the status of the script is discarded here */
	if (t->recipes.n > 0 && t->recipes.v[0].ignore) {
		char *kept = cat3(script, " || true", "");

		free(script);
		script = kept;
	}
	return script;
}

/* a target with commands is up to date when nothing is run for it, while one with none has nothing to do.
 * the generated file names the targets with commands, as ninja keeps no such fact of its own. */
static int
hascommands(const struct Target *t)
{
	return t->recipes.n > 0 || t->commands;
}

static char *
rulecmd(const struct Graph *graph, const struct Target *t)
{
	char *cmd, *env, *unset, *full, *escaped;
	const struct Env *vars;
	struct Env merged;

	cmd = graph->oneshell ? joinscript(graph, t) : joinrecipes(graph, t);
	memset(&merged, 0, sizeof(merged));
	vars = graphtargetenv(graph, t, &merged);
	env = exportenv(vars);
	unset = unsetenv_cmds(vars);
	freeenv(&merged);
	full = cat3(unset, env, cmd);
	escaped = escapeninja(full, 0);
	free(full);
	free(unset);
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

/* a missing file made by nothing is not newer: a rule with commands does not make it newer unless
 * .SECONDARY says so, and an intermediate file of a pattern with no commands and no prerequisites never is */
static int
fileless(const struct Graph *graph, const char *prefix, const char *name)
{
	const struct Target *t;

	if (prefix && prefix[0])
		return 0;
	t = findctarget(graph, name);
	if (!t || t->phony || access(name, F_OK) == 0)
		return 0;
	if (t->recipes.n > 0)
		return graph->secondary;
	return t->implicit && t->norule && !t->prereqs.n && !t->impprereqs.n;
}

/* the top file emits its own recipes, with the recipes of a sub-make for the same target merged in, so a
 * sub-make skips that name: its copy would claim the name first and drop the recipes of the top */
static const struct Graph *topgraph;

static int
toprecipe(const char *name)
{
	const struct Target *t;

	t = topgraph ? findctarget(topgraph, name) : 0;
	return t && t->recipes.n > 0 && targetownedby(t, 0);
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
		if (prefix && prefix[0] && graph->v[i].recipes.n > 0 && toprecipe(graph->v[i].name))
			continue;
		if (!claimtarget(graph->v[i].name))
			continue;
		if (hascommands(&graph->v[i]))
			fprintf(fp, "# commands %s\n", graph->v[i].name);
		if (graph->v[i].recipes.n > 0) {
			char *cmd;
			int id;

			cmd = rulecmd(graph, &graph->v[i]);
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
			/* a target name can hold a $, which ninja reads as a variable */
			escaped = escapeninja(graph->v[i].name, 0);
			if (prefix && prefix[0])
				fprintf(fp, "  description = [%s] build %s\n\n", prefix, escaped);
			else
				fprintf(fp, "  description = build %s\n\n", escaped);
			free(escaped);
		} else if (graph->v[i].defined || graph->v[i].phony || graph->v[i].prereqs.n > 0 ||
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
	topgraph = graph;
	return genninjafile(graph, path, 0, 1);
}
