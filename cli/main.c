#include "shinobi.h"
#include "internal.h"
#include "compdb.h"
#include "graphviz.h"
#include "ninja.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the environment variable whose words are options read before the command line */
#define ENV_OPTIONS "GNUMAKEFLAGS"

#ifndef SHIN_VERSION
#error "the build sets SHIN_VERSION: see the version line of build.ninja"
#endif

#include <unistd.h>

static void
usage(FILE *fp, const char *argv0)
{
	fprintf(fp, "usage: %s [-age] [-E string] [-G ninja|dot|compdb] [-I dir] [-M posix2024|posix2008|gnu] [-C dir] [-f file] [target ...]\n", argv0);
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

static const char *
assignopname(enum AssignOp op)
{
	switch (op) {
	case ASSIGN_EQ:
		return "=";
	case ASSIGN_PLUS_EQ:
		return "+=";
	case ASSIGN_DCOLON_EQ:
		return "::=";
	case ASSIGN_COLON_EQ:
		return ":=";
	case ASSIGN_COLON3_EQ:
		return ":::=";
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
	printf("assign%s %s %s %s\n",
	       assign->exported ? " [exported]" : "",
	       assign->lhs, assignopname(assign->op), assign->rhs);
	if (assign->tspec)
		dumpstrlist("targets", &assign->targets, depth + 1);
}

static void
dumprule(const struct RuleNode *rule, int depth)
{
	printindent(depth);
	printf("rule\n");
	dumpstrlist("targets", &rule->targets, depth + 1);
	if (rule->target_pattern) {
		printindent(depth + 1);
		printf("target-pattern: %s\n", rule->target_pattern);
	}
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
	printindent(1);
	printf("export_all=%d posix=%d\n", ruleset->export_all, ruleset->posix);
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
		printf("target %s", t->name);
		if (t->owner)
			printf(" [owner=%s]", t->owner);
		putchar('\n');
		dumpstrlist("prereqs", &t->prereqs, 2);
		dumpstrlist("implicit-prereqs", &t->impprereqs, 2);
		dumpstrlist("order-only", &t->order_only, 2);
		dumprecipes(&t->recipes, 2);
	}
	if (graph->nsubs) {
		printindent(1);
		printf("subgraphs (%zu):\n", graph->nsubs);
		for (i = 0; i < graph->nsubs; i++) {
			size_t j;

			printindent(2);
			printf("%s", graph->subs[i].prefix ? graph->subs[i].prefix : ".");
			if (graph->subs[i].parents.n) {
				printf(" parents=");
				for (j = 0; j < graph->subs[i].parents.n; j++) {
					if (j)
						putchar(',');
					fputs(graph->subs[i].parents.v[j], stdout);
				}
			}
			if (graph->subs[i].goals.n) {
				printf(" goals=");
				for (j = 0; j < graph->subs[i].goals.n; j++) {
					if (j)
						putchar(',');
					fputs(graph->subs[i].goals.v[j], stdout);
				}
			}
			putchar('\n');
		}
	}
}

/* a long option with an optional =value: the name, alone or followed by =, is the match */
static int
longcount(const char *a, const char *name)
{
	size_t n;

	n = strlen(name);
	return strncmp(a, name, n) == 0 && (a[n] == 0 || a[n] == '=');
}

/* the options of make that shin takes. shin writes the graph and the runner runs it, so an option
 * that changes only the run is kept in sg->flags and reaches the runner through MAKEFLAGS. -t, -q
 * and -B need the runner's walk of the graph and are refused rather than ignored. returns 1 when
 * argv[*i] was taken (a count as the next word is consumed too), 0 when it is not an option of
 * this kind, -1 when it is refused. */
/* the argument of an option that takes one: attached to it, as -fFILE, or the next word, as -f FILE */
static const char *
takearg(int argc, char **argv, int *i)
{
	if (argv[*i][2])
		return argv[*i] + 2;
	if (*i + 1 >= argc)
		return 0;
	++*i;
	return argv[*i];
}

/* the words of the environment's options come before the command line, as make reads them, and a
 * bare word such as k is the option -k. shinmake gives shin the variable only for its own runs, so
 * the recipes and the sub-makes take the options from MAKEFLAGS and do not apply them twice. */
static char **
envoptions(int argc, char **argv, int *outargc)
{
	const char *val;
	char **out;
	char *words;
	char *w;
	int n, k;

	val = getenv(ENV_OPTIONS);
	if (!val || !*val) {
		*outargc = argc;
		return argv;
	}
	words = xstrdup(val);
	n = 0;
	out = xmalloc(sizeof(char *) * (size_t)(argc + strlen(val) / 2 + 2));
	out[n++] = argv[0];
	for (w = strtok(words, " \t"); w; w = strtok(0, " \t")) {
		if (w[0] != '-') {
			char *opt = cat3("-", w, "");

			out[n++] = opt;
		} else {
			out[n++] = xstrdup(w);
		}
	}
	for (k = 1; k < argc; k++)
		out[n++] = argv[k];
	out[n] = 0;
	free(words);
	*outargc = n;
	return out;
}

static int
stdoption(struct SubGraph *sg, int argc, char **argv, int *i)
{
	static const struct StdLong {
		const char *name;
		const char *flag;
	} longs[] = {
	    {"--silent", "-s"},
	    {"--quiet", "-s"},
	    {"--keep-going", "-k"},
	    {"--ignore-errors", "-i"},
	    {"--dry-run", "-n"},
	    {"--just-print", "-n"},
	    {"--recon", "-n"},
	    {"--no-builtin-rules", "-r"},
	    {"--no-builtin-variables", "-R"},
	    {"--no-print-directory", "--no-print-directory"},
	    {"--print-directory", "--print-directory"},
	    {"--warn-undefined-variables", "--warn-undefined-variables"},
	    {0, 0},
	};
	const char *a;
	const char *val;
	char *flag;
	size_t k;

	a = argv[*i];
	for (k = 0; longs[k].name; k++) {
		if (strcmp(a, longs[k].name) == 0) {
			addstr(&sg->flags, longs[k].flag);
			return 1;
		}
	}
	if ((a[0] == '-' && (a[1] == 'j' || a[1] == 'l') && a[2] != '-') || longcount(a, "--jobs") ||
	    longcount(a, "--load-average")) {
		char letter[3];

		if (a[1] == '-') {
			letter[1] = a[2] == 'j' ? 'j' : 'l';
			val = strchr(a, '=');
			val = val ? val + 1 : "";
		} else {
			letter[1] = a[1];
			val = a + 2;
		}
		letter[0] = '-';
		letter[2] = 0;
		if (!val[0] && *i + 1 < argc) {
			const char *nx = argv[*i + 1];
			size_t d;

			for (d = 0; nx[d] >= '0' && nx[d] <= '9'; d++)
				;
			if (d > 0 && !nx[d]) {
				val = nx;
				(*i)++;
			}
		}
		flag = cat3(letter, val, "");
		addstr(&sg->flags, flag);
		free(flag);
		return 1;
	}
	if (a[0] == '-' && a[1] && a[1] != '-' && strspn(a + 1, "bikrRnsSwtqB") == strlen(a + 1)) {
		if (strpbrk(a + 1, "tB")) {
			char *msg;

			msg = cat3("option ", a, " is not taken by shin: the runner walks the graph");
			dielikemake(0, 0, msg, 0);
			free(msg);
			return -1;
		}
		for (k = 1; a[k]; k++) {
			char letter[3];

			letter[0] = '-';
			letter[1] = a[k];
			letter[2] = 0;
			addstr(&sg->flags, letter);
		}
		return 1;
	}
	return 0;
}

int
main(int argc, char **argv)
{
	enum Generator {
		GEN_NINJA,
		GEN_DOT,
		GEN_COMPDB,
	};
	const char *path;
	const char *pname;
	const char *base;
	char *pathbuf;
	char *src;
	int dump_ast;
	int dump_graph;
	int print_makeflags;
	int print_goals;
	int env_override;
	char **goals;
	int i;
	char **assigns;
	size_t nassigns;
	size_t ngoals;
	enum Generator gen;
	enum ShinMode mode;
	struct Ast ast;
	struct RuleSet rs;
	struct SubGraph sg;
	int got;

	/* shinmake and the test wrapper name the make they stand for in SHIN_PROGNAME. it is
	 * taken off the environment, so it is not read as a make variable. */
	pname = getenv("SHIN_PROGNAME");
	if (pname)
		unsetenv("SHIN_PROGNAME");
	else
		pname = argv[0];
	base = strrchr(pname, '/');
	set_progname(base ? base + 1 : pname);
	set_makename(absolutename(pname));
	path = 0;
	pathbuf = 0;
	dump_ast = 0;
	dump_graph = 0;
	print_makeflags = 0;
	print_goals = 0;
	env_override = 0;
	gen = GEN_NINJA;
	mode = MODE_GNU;
	assigns = 0;
	nassigns = 0;
	goals = 0;
	ngoals = 0;
	memset(&sg, 0, sizeof(sg));
	memset(&ast, 0, sizeof(ast));
	memset(&rs, 0, sizeof(rs));
	src = 0;
	argv = envoptions(argc, argv, &argc);
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-a") == 0) {
			dump_ast = 1;
		} else if (strcmp(argv[i], "-g") == 0) {
			dump_graph = 1;
		} else if (strcmp(argv[i], "-G") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "specify a generator\n\n");
				usage(stderr, argv[0]);
				free(assigns);
				return 2;
			}
			++i;
			if (strcmp(argv[i], "ninja") == 0) {
				gen = GEN_NINJA;
			} else if (strcmp(argv[i], "dot") == 0) {
				gen = GEN_DOT;
			} else if (strcmp(argv[i], "compdb") == 0) {
				gen = GEN_COMPDB;
			} else {
				fprintf(stderr, "unknown generator: %s\n\n", argv[i]);
				usage(stderr, argv[0]);
				free(assigns);
				free(goals);
				return 2;
			}
		} else if (strcmp(argv[i], "-M") == 0) {
			if (i + 1 >= argc) {
				fprintf(stderr, "specify a mode\n\n");
				usage(stderr, argv[0]);
				free(assigns);
				free(goals);
				return 2;
			}
			++i;
			if (shinmode_parse(argv[i], &mode) < 0) {
				fprintf(stderr, "unknown mode: %s\n\n", argv[i]);
				usage(stderr, argv[0]);
				free(assigns);
				free(goals);
				return 2;
			}
		} else if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-v") == 0) {
			/* the second line is what make's version line looks like to a script that asks for it */
			printf("shin %s\nMake %s compatible\n", SHIN_VERSION, SHIN_MAKE_VERSION);
			free(assigns);
			free(goals);
			return 0;
		} else if (strcmp(argv[i], "--print-makeflags") == 0) {
			print_makeflags = 1;
		} else if (strcmp(argv[i], "--print-goals") == 0) {
			print_goals = 1;
		} else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			usage(stdout, argv[0]);
			free(assigns);
			free(goals);
			return 0;
		} else if (strcmp(argv[i], "-E") == 0 || longcount(argv[i], "--eval")) {
			const char *text = 0;

			if (argv[i][1] == '-') {
				const char *eq = strchr(argv[i], '=');

				if (eq) {
					text = eq + 1;
				} else if (i + 1 < argc) {
					text = argv[++i];
				}
			} else {
				text = takearg(argc, argv, &i);
			}
			if (!text) {
				fprintf(stderr, "specify a string\n\n");
				usage(stderr, argv[0]);
				free(assigns);
				free(goals);
				return 2;
			}
			addstr(&sg.evals, text);
		} else if (argv[i][0] == '-' && argv[i][1] == 'I') {
			const char *dir = takearg(argc, argv, &i);
			char *flag;

			if (!dir) {
				fprintf(stderr, "specify a directory\n\n");
				usage(stderr, argv[0]);
				free(assigns);
				free(goals);
				return 2;
			}
			flag = cat3("-I", dir, "");
			addstr(&sg.flags, flag);
			free(flag);
		} else if (argv[i][0] == '-' && argv[i][1] == 'C') {
			const char *dir = takearg(argc, argv, &i);

			if (!dir) {
				fprintf(stderr, "specify a directory\n\n");
				usage(stderr, argv[0]);
				free(assigns);
				free(goals);
				return 2;
			}
			if (chdir(dir) != 0) {
				fprintf(stderr, "failed to chdir to %s", dir);
				free(assigns);
				free(goals);
				return 2;
			}
		} else if (argv[i][0] == '-' && argv[i][1] == 'f') {
			path = takearg(argc, argv, &i);
			if (!path) {
				fprintf(stderr, "specify a file\n\n");
				usage(stderr, argv[0]);
				free(assigns);
				free(goals);
				return 2;
			}
		} else if (strcmp(argv[i], "-e") == 0) {
			env_override = 1;
			addstr(&sg.flags, "-e");
		} else if (argv[i][0] == '-' && (got = stdoption(&sg, argc, argv, &i)) != 0) {
			if (got < 0) {
				free(assigns);
				free(goals);
				return 2;
			}
		} else if (isvarassign(argv[i])) {
			char **tmp;

			tmp = realloc(assigns, (nassigns + 1) * sizeof(assigns[0]));
			if (!tmp) {
				fprintf(stderr, "out of memory\n");
				free(assigns);
				free(goals);
				return 2;
			}
			assigns = tmp;
			assigns[nassigns++] = argv[i];
		} else if (argv[i][0] == '-') {
			usage(stderr, argv[0]);
			free(assigns);
			free(goals);
			return 2;
		} else {
			char **tmp;

			tmp = realloc(goals, (ngoals + 1) * sizeof(goals[0]));
			if (!tmp) {
				fprintf(stderr, "out of memory\n");
				free(assigns);
				free(goals);
				return 2;
			}
			goals = tmp;
			goals[ngoals++] = argv[i];
		}
	}
	{
		/* MAKEFILES names makefiles read before the one that is made, after the -E texts, as make reads them */
		const char *mf = getenv("MAKEFILES");

		if (mf && mf[0]) {
			char *line = cat3("-include ", mf, "");

			addstr(&sg.evals, line);
			free(line);
		}
	}
	for (i = 0; i < (int)nassigns; i++)
		addstr(&sg.assigns, assigns[i]);
	for (i = 0; i < (int)ngoals; i++)
		addstr(&sg.goals, goals[i]);
	if (print_makeflags) {
		free(assigns);
		free(goals);
		return printmakeflags(&sg) < 0 ? 2 : 0;
	}
	if (print_goals) {
		size_t g;

		for (g = 0; g < sg.goals.n; g++)
			printf("%s\n", sg.goals.v[g]);
		free(assigns);
		free(goals);
		return 0;
	}
	if (dump_ast) {
		char *mkpath;
		struct StrList incdirs;

		mkpath = 0;
		if (loadmakefile(path, &mkpath, &src) < 0) {
			if (path)
				fprintf(stderr, "could not read %s\n", path);
			else
				fprintf(stderr, "could not find a makefile\n");
			free(assigns);
			free(goals);
			freesubgraph(&sg);
			return 2;
		}
		path = mkpath;
		pathbuf = mkpath;
		src = appendassigns(src, &sg.assigns);
		{
			int rc;

			subgraphincdirs(&sg, &incdirs);
			rc = parse(path, src, &ast, mode, &incdirs);
			if (rc < 0) {
				freestrs(&incdirs);
				free(assigns);
				free(goals);
				free(pathbuf);
				free(src);
				freesubgraph(&sg);
				return rc == -2 ? 2 : 1;
			}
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
		if (eval(path, &ast, 0, env_override, 0, 0, mode, &incdirs, &rs) < 0) {
			freestrs(&incdirs);
			free(assigns);
			free(goals);
			freeast(&ast);
			free(pathbuf);
			free(src);
			freesubgraph(&sg);
			return 2;
		}
		freestrs(&incdirs);
		dumpruleset(&rs);
		freeruleset(&rs);
		freeast(&ast);
		free(src);
	}
	if (path)
		sg.makefile = xstrdup(path);
	sg.mode = mode;
	sg.wanted = 1;
	free(assigns);
	free(goals);
	assigns = 0;
	goals = 0;
	{
		int rc;

		rc = buildsubgraph(&sg);
		if (rc < 0) {
			free(pathbuf);
			freesubgraph(&sg);
			return rc == -2 ? 2 : 1;
		}
	}
	if (dump_graph)
		dumpgraph(&sg.graph);
	if (gen == GEN_DOT) {
		if (gengraphviz(&sg.graph, "build.dot") < 0) {
			fprintf(stderr, "graphviz generation error\n");
			free(pathbuf);
			freesubgraph(&sg);
			return 2;
		}
	}
	if (gen == GEN_COMPDB) {
		if (gencompdb(&sg.graph, "compile_commands.json") < 0) {
			fprintf(stderr, "compile_commands generation error\n");
			free(pathbuf);
			freesubgraph(&sg);
			return 2;
		}
	}
	if (gen == GEN_NINJA && genninja(&sg.graph, "build.ninja") < 0) {
		fprintf(stderr, "ninja generation error\n");
		free(pathbuf);
		freesubgraph(&sg);
		return 2;
	}
	if (sg.pending.n) {
		FILE *fp;
		size_t p;
		int ok;

		/* 3 tells the runner to make the files listed in build.pending and run shin again, which reads them.
		 * the list goes to a file, since $(info) writes to stdout */
		fp = fopen("build.pending", "w");
		if (!fp) {
			fprintf(stderr, "cannot write build.pending\n");
			free(pathbuf);
			freesubgraph(&sg);
			return 2;
		}
		for (p = 0; p < sg.pending.n; p++) {
			const char *err = sg.pendingerr.v[p];

			fprintf(fp, "%s %s %s\n", err[0] ? "required" : "optional", sg.pending.v[p], err[0] ? err + 1 : "");
		}
		ok = fclose(fp) == 0;
		free(pathbuf);
		freesubgraph(&sg);
		if (!ok) {
			fprintf(stderr, "cannot write build.pending\n");
			return 2;
		}
		return 3;
	}
	free(pathbuf);
	freesubgraph(&sg);
	return 0;
}
