#include "shinobi.h"
#include "graphviz.h"
#include "ninja.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <unistd.h>

static void
usage(FILE *fp, const char *argv0)
{
	fprintf(fp, "usage: %s [-agd] [-C dir] [-f file]\n", argv0);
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

static const char *
condkindname(enum CondKind kind)
{
	switch (kind) {
	case COND_IFEQ:
		return "ifeq";
	case COND_IFNEQ:
		return "ifneq";
	case COND_IFDEF:
		return "ifdef";
	case COND_IFNDEF:
		return "ifndef";
	case COND_ELSE:
		return "else";
	case COND_ENDIF:
		return "endif";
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
dumprecipes(const struct RecipeList *list, int depth)
{
	size_t i;

	printindent(depth);
	printf("recipes (%zu):\n", list->n);
	for (i = 0; i < list->n; i++) {
		printindent(depth + 1);
		printf("%s\n", list->v[i]);
	}
}

static void dumpnodes(const struct Node *nodes, size_t n, int depth);

static void
dumpnode(const struct Node *node, int depth)
{
	printindent(depth);
	printf("%d-%d ", node->loc.line0, node->loc.line1);
	switch (node->kind) {
	case NODE_BLANK:
		printf("blank\n");
		break;
	case NODE_COMMENT:
		printf("comment %s\n", node->data.raw.text);
		break;
	case NODE_RAW:
		printf("raw %s\n", node->data.raw.text);
		break;
	case NODE_INCLUDE:
		printf("include%s %s\n",
		       node->data.include.optional ? " optional" : "",
		       node->data.include.path);
		break;
	case NODE_ASSIGN:
		printf("assign %s %s %s\n",
		       node->data.assign.lhs,
		       assignopname(node->data.assign.op),
		       node->data.assign.rhs);
		if (node->data.assign.tspec)
			dumpstrlist("targets", &node->data.assign.targets, depth + 1);
		break;
	case NODE_RULE:
		printf("rule\n");
		dumpstrlist("targets", &node->data.rule.targets, depth + 1);
		dumpstrlist("prereqs", &node->data.rule.prereqs, depth + 1);
		dumpstrlist("order-only", &node->data.rule.order_only, depth + 1);
		dumprecipes(&node->data.rule.recipes, depth + 1);
		break;
	case NODE_COND:
		printf("cond %s", condkindname(node->data.cond.kind));
		if (node->data.cond.arg1)
			printf(" arg1=%s", node->data.cond.arg1);
		if (node->data.cond.arg2)
			printf(" arg2=%s", node->data.cond.arg2);
		putchar('\n');
		printindent(depth + 1);
		printf("then:\n");
		dumpnodes(node->data.cond.thenpart.v, node->data.cond.thenpart.n, depth + 2);
		if (node->data.cond.elsepart.n) {
			printindent(depth + 1);
			printf("else:\n");
			dumpnodes(node->data.cond.elsepart.v, node->data.cond.elsepart.n, depth + 2);
		}
		break;
	}
}

static void
dumpnodes(const struct Node *nodes, size_t n, int depth)
{
	size_t i;

	for (i = 0; i < n; i++)
		dumpnode(&nodes[i], depth);
}

static void
dumpast(const struct Ast *ast)
{
	printf("ast (%zu nodes)\n", ast->n);
	dumpnodes(ast->v, ast->n, 1);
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
	const char *path;
	char *src;
	int dump_ast;
	int dump_dot;
	int dump_graph;
	int i;
	char **assigns;
	size_t nassigns;
	struct Ast ast;
	struct Ast out;
	struct Graph graph;

	path = "Makefile";
	dump_ast = 0;
	dump_dot = 0;
	dump_graph = 0;
	assigns = 0;
	nassigns = 0;
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-a") == 0) {
			dump_ast = 1;
		} else if (strcmp(argv[i], "-d") == 0) {
			dump_dot = 1;
		} else if (strcmp(argv[i], "-g") == 0) {
			dump_graph = 1;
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
	src = readfile(path);
	if (!src) {
	  /* iterate through possible makefile names */

	  char* mks[]={
	    "makefile",
	    "GNUmakefile",
	    NULL
	  };

	    for(size_t mk=0; mks[mk]!=NULL; ++mk)
	      {
		path=mks[mk];
		src=readfile(path);

		if(src) break;
		
		if(mks[mk+1]==NULL && !src)
		  {
		    fprintf(stderr, "could not find a makefile\n");
		    return 1;
		  }
	      }
	}
	src = appendassigns(src, assigns, nassigns);
	free(assigns);
	if (!src) {
	  fprintf(stderr, "out of memory\n");
	  return 1;
	}
	if (parse(path, src, &ast) < 0) {
		fprintf(stderr, "parse error in %s\n", path);
		free(src);
		return 1;
		
	}
	if (eval(&ast, &out) < 0) {
		fprintf(stderr, "eval error in %s\n", path);
		freeast(&ast);
		free(src);
		return 1;
	}
	if (dump_ast)
		dumpast(&out);
	if (buildgraph(&out, &graph) < 0) {
		fprintf(stderr, "graph error in %s\n", path);
		freeast(&out);
		freeast(&ast);
		free(src);
		return 1;
	}
	if (dump_graph)
		dumpgraph(&graph);
	if (dump_dot) {
		if (gengraphviz(&graph, "build.dot") < 0) {
			fprintf(stderr, "graphviz generation error\n");
			freegraph(&graph);
			freeast(&out);
			freeast(&ast);
			free(src);
			return 1;
		}
	}
	if (genninja(&graph, "build.ninja") < 0) {
		fprintf(stderr, "ninja generation error\n");
		freegraph(&graph);
		freeast(&out);
		freeast(&ast);
		free(src);
		return 1;
	}
	freegraph(&graph);
	freeast(&out);
	freeast(&ast);
	free(src);
	return 0;
}
