#include "shinobi.h"
#include "compcmd.h"
#include "graphviz.h"
#include "ninja.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <unistd.h>

static void
usage(FILE *fp, const char *argv0)
{
	fprintf(fp, "usage: %s [-ag] [-G ninja|dot|compcmd] [-C dir] [-f file]\n", argv0);
}

static char *
readfile(const char *path)
{
	FILE *fp;
	long n;
	char *buf;

	fp = fopen(path, "rb");
	if (!fp)
		return 0;
	if (fseek(fp, 0, SEEK_END) < 0) {
		fclose(fp);
		return 0;
	}
	n = ftell(fp);
	if (n < 0) {
		fclose(fp);
		return 0;
	}
	if (fseek(fp, 0, SEEK_SET) < 0) {
		fclose(fp);
		return 0;
	}
	buf = malloc((size_t)n + 1);
	if (fread(buf, 1, (size_t)n, fp) != (size_t)n) {
		fclose(fp);
		free(buf);
		return 0;
	}
	buf[n] = 0;
	fclose(fp);
	return buf;
}

static int
isvarassign(const char *s)
{
	const char *eq;

	eq = strchr(s, '=');
	if (!eq || eq == s)
		return 0;
	return 1;
}

static char *
appendassigns(char *src, char **assigns, size_t nassigns)
{
	size_t i, len, extra;
	char *out;

	if (nassigns == 0)
		return src;
	len = strlen(src);
	extra = len > 0 && src[len - 1] != '\n' ? 1 : 0;
	for (i = 0; i < nassigns; i++)
		extra += strlen(assigns[i]) + 1;
	out = malloc(len + extra + 1);
	if (!out) {
		free(src);
		return 0;
	}
	memcpy(out, src, len);
	extra = len;
	if (extra > 0 && out[extra - 1] != '\n')
		out[extra++] = '\n';
	for (i = 0; i < nassigns; i++) {
		size_t n;

		n = strlen(assigns[i]);
		memcpy(out + extra, assigns[i], n);
		extra += n;
		out[extra++] = '\n';
	}
	out[extra] = 0;
	free(src);
	return out;
}

static const char *
assignopname(enum AssignOp op)
{
	switch (op) {
	case ASSIGN_EQ:
		return "=";
	case ASSIGN_PLUS_EQ:
		return "+=";
	case ASSIGN_COLON_EQ:
		return ":=";
	case ASSIGN_QMARK_EQ:
		return "?=";
	case ASSIGN_BANG_EQ:
		return "!=";
	}
	return "?";
}

static void
printindent(int depth)
{
	int i;

	for (i = 0; i < depth; i++)
		fputs("  ", stdout);
}

static void
dumpstrlist(const char *label, const struct StrList *list, int depth)
{
	size_t i;

	printindent(depth);
	printf("%s (%zu):", label, list->n);
	for (i = 0; i < list->n; i++)
		printf(" %s", list->v[i]);
	putchar('\n');
}

static void
dumpinlinewords(const char *label, const struct StrList *list)
{
	size_t i;

	if (!list->n)
		return;
	printf(" %s=", label);
	for (i = 0; i < list->n; i++) {
		if (i)
			putchar(',');
		fputs(list->v[i], stdout);
	}
}

static void
dumprecipesubmake(const struct Recipe *r)
{
	if (!r->submake)
		return;
	printf("  [submake");
	if (r->sm.makeprog)
		printf(" make=%s", r->sm.makeprog);
	if (r->sm.dir)
		printf(" dir=%s", r->sm.dir);
	if (r->sm.makefile)
		printf(" makefile=%s", r->sm.makefile);
	dumpinlinewords("assigns", &r->sm.assigns);
	dumpinlinewords("flags", &r->sm.flags);
	dumpinlinewords("goals", &r->sm.goals);
	putchar(']');
}

static void
dumprecipes(const struct RecipeList *list, int depth)
{
	size_t i;

	printindent(depth);
	printf("recipes (%zu):\n", list->n);
	for (i = 0; i < list->n; i++) {
		printindent(depth + 1);
		if (list->v[i].silent)
			putchar('@');
		if (list->v[i].ignore)
			putchar('-');
		if (list->v[i].recursive)
			putchar('+');
		printf("%s", list->v[i].body);
		dumprecipesubmake(&list->v[i]);
		putchar('\n');
	}
}

static void
dumpassign(const struct AssignNode *assign, int depth)
{
	printindent(depth);
	printf("assign %s %s %s\n", assign->lhs, assignopname(assign->op), assign->rhs);
	if (assign->tspec)
		dumpstrlist("targets", &assign->targets, depth + 1);
}

static void
dumprule(const struct RuleNode *rule, int depth)
{
	printindent(depth);
	printf("rule\n");
	dumpstrlist("targets", &rule->targets, depth + 1);
	dumpstrlist("prereqs", &rule->prereqs, depth + 1);
	dumpstrlist("order-only", &rule->order_only, depth + 1);
	dumprecipes(&rule->recipes, depth + 1);
}

static void
dumpruleset(const struct RuleSet *ruleset)
{
	size_t i;

	printf("ruleset (%zu vars, %zu target vars, %zu rules)\n",
	       ruleset->nvars, ruleset->ntvars, ruleset->nrules);
	for (i = 0; i < ruleset->nvars; i++)
		dumpassign(&ruleset->vars[i], 1);
	for (i = 0; i < ruleset->ntvars; i++)
		dumpassign(&ruleset->tvars[i], 1);
	for (i = 0; i < ruleset->nrules; i++)
		dumprule(&ruleset->rules[i], 1);
}

static void
dumpgraph(const struct Graph *graph)
{
	size_t i;

	printf("graph (%zu targets)\n", graph->n);
	for (i = 0; i < graph->n; i++) {
		const struct Target *t = &graph->v[i];

		printindent(1);
		printf("target %s\n", t->name);
		dumpstrlist("prereqs", &t->prereqs, 2);
		dumpstrlist("order-only", &t->order_only, 2);
		dumprecipes(&t->recipes, 2);
	}
}

int
main(int argc, char **argv)
{
	enum Generator {
		GEN_NINJA,
		GEN_DOT,
		GEN_COMPCMD,
	};
	const char *path;
	char *src;
	int dump_ast;
	int dump_graph;
	int i;
	char **assigns;
	size_t nassigns;
	enum Generator gen;
	struct Ast ast;
	struct RuleSet rs;
	struct Graph graph;

	path = 0;
	dump_ast = 0;
	dump_graph = 0;
	gen = GEN_NINJA;
	assigns = 0;
	nassigns = 0;
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-a") == 0) {
			dump_ast = 1;
		} else if (strcmp(argv[i], "-g") == 0) {
			dump_graph = 1;
		} else if (strcmp(argv[i], "-G") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "specify a generator\n\n");
				usage(stderr, argv[0]);
				return 1;
			}
			++i;
			if (strcmp(argv[i], "ninja") == 0) {
				gen = GEN_NINJA;
			} else if (strcmp(argv[i], "dot") == 0) {
				gen = GEN_DOT;
			} else if (strcmp(argv[i], "compcmd") == 0) {
				gen = GEN_COMPCMD;
			} else {
				fprintf(stderr, "unknown generator: %s\n\n", argv[i]);
				usage(stderr, argv[0]);
				return 1;
			}
		} else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			usage(stdout, argv[0]);
			return 0;
		} else if (strcmp(argv[i], "-C") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "specify a directory\n\n");
				usage(stderr, argv[0]);
				return 1;
			}
			++i;

			if (chdir(argv[i]) != 0) {
				fprintf(stderr, "failed to chdir to %s", argv[i]);
				return 1;
			}
		} else if (strcmp(argv[i], "-f") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "specify a file\n\n");
				usage(stderr, argv[0]);
				return 1;
			}
			++i;
			path = argv[i];
		} else if (isvarassign(argv[i])) {
			assigns = realloc(assigns, (nassigns + 1) * sizeof(assigns[0]));
			if (!assigns) {
				fprintf(stderr, "out of memory\n");
				return 1;
			}
			assigns[nassigns++] = argv[i];
		} else if (argv[i][0] == '-') {
			usage(stderr, argv[0]);
			return 1;
		} else {
			usage(stderr, argv[0]);
			return 1;
		}
	}
	if (path) {
		src = readfile(path);
		if (!src) {
			fprintf(stderr, "could not read %s\n", path);
			return 1;
		}
	} else {
		static const char *const defaults[] = {
		    "GNUmakefile",
		    "makefile",
		    "Makefile",
		    0,
		};
		size_t mk;

		src = 0;
		for (mk = 0; defaults[mk]; mk++) {
			path = defaults[mk];
			src = readfile(path);
			if (src)
				break;
		}
		if (!src) {
			fprintf(stderr, "could not find a makefile\n");
			return 1;
		}
	}
	src = appendassigns(src, assigns, nassigns);
	if (!src) {
		free(assigns);
		fprintf(stderr, "out of memory\n");
		return 1;
	}
	if (parse(path, src, &ast) < 0) {
		fprintf(stderr, "parse error in %s\n", path);
		free(assigns);
		free(src);
		return 1;
	}
	{
		size_t marked = 0;
		size_t k = ast.n;
		while (k > 0 && marked < nassigns) {
			k--;
			if (ast.v[k].kind == NODE_ASSIGN) {
				ast.v[k].data.assign.origin = ORIGIN_COMMAND;
				marked++;
			}
		}
	}
	free(assigns);
	if (eval(&ast, &rs) < 0) {
		fprintf(stderr, "eval error in %s\n", path);
		freeast(&ast);
		free(src);
		return 1;
	}
	if (dump_ast)
		dumpruleset(&rs);
	if (buildgraph(&rs, &graph) < 0) {
		fprintf(stderr, "graph error in %s\n", path);
		freeruleset(&rs);
		freeast(&ast);
		free(src);
		return 1;
	}
	if (dump_graph)
		dumpgraph(&graph);
	if (gen == GEN_DOT) {
		if (gengraphviz(&graph, "build.dot") < 0) {
			fprintf(stderr, "graphviz generation error\n");
			freegraph(&graph);
			freeruleset(&rs);
			freeast(&ast);
			free(src);
			return 1;
		}
	}
	if (gen == GEN_COMPCMD) {
		if (gencompcmd(&graph, "compile_commands.json") < 0) {
			fprintf(stderr, "compile_commands generation error\n");
			freegraph(&graph);
			freeruleset(&rs);
			freeast(&ast);
			free(src);
			return 1;
		}
	}
	if (gen == GEN_NINJA && genninja(&graph, "build.ninja") < 0) {
		fprintf(stderr, "ninja generation error\n");
		freegraph(&graph);
		freeruleset(&rs);
		freeast(&ast);
		free(src);
		return 1;
	}
	freegraph(&graph);
	freeruleset(&rs);
	freeast(&ast);
	free(src);
	return 0;
}
