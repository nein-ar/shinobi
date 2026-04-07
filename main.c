#include "shinobi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
	if (!buf) {
		fclose(fp);
		return 0;
	}
	if (fread(buf, 1, (size_t)n, fp) != (size_t)n) {
		fclose(fp);
		free(buf);
		return 0;
	}
	buf[n] = 0;
	fclose(fp);
	return buf;
}

static const char *
assignname(enum AssignOp op)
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
condname(enum CondKind kind)
{
	switch (kind) {
	case COND_IFEQ:
		return "ifeq";
	case COND_IFNEQ:
		return "ifneq";
	case COND_ELSE:
		return "else";
	case COND_ENDIF:
		return "endif";
	}
	return "?";
}

static void
printwords(const char *name, const struct StrList *list)
{
	size_t i;

	printf("  %s:", name);
	for (i = 0; i < list->n; i++)
		printf(" [%s]", list->v[i]);
	printf("\n");
}

static void
indent(size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		printf("  ");
}

static void
dumpnodes(const struct Node *v, size_t n, size_t depth)
{
	size_t i, j;

	for (i = 0; i < n; i++) {
		const struct Node *s = &v[i];
		indent(depth);
		printf("%d-%d ", s->loc.line0, s->loc.line1);
		switch (s->kind) {
		case NODE_BLANK:
			puts("blank");
			break;
		case NODE_COMMENT:
			printf("comment %s\n", s->data.raw.text);
			break;
		case NODE_INCLUDE:
			printf("include optional=%d path=%s\n", s->data.include.optional, s->data.include.path);
			break;
		case NODE_COND:
			printf("cond %s", condname(s->data.cond.kind));
			if (s->data.cond.arg1)
				printf(" arg1=%s", s->data.cond.arg1);
			if (s->data.cond.arg2)
				printf(" arg2=%s", s->data.cond.arg2);
			printf("\n");
			if (s->data.cond.thenpart.n) {
				indent(depth);
				puts("then");
				dumpnodes(s->data.cond.thenpart.v, s->data.cond.thenpart.n, depth + 1);
			}
			if (s->data.cond.elsepart.n) {
				indent(depth);
				puts("else");
				dumpnodes(s->data.cond.elsepart.v, s->data.cond.elsepart.n, depth + 1);
			}
			break;
		case NODE_ASSIGN:
			printf("assign%s lhs=%s op=%s rhs=%s\n",
			       s->data.assign.tspec ? " target" : "",
			       s->data.assign.lhs,
			       assignname(s->data.assign.op),
			       s->data.assign.rhs);
			if (s->data.assign.tspec)
				printwords("targets", &s->data.assign.targets);
			break;
		case NODE_RULE:
			puts("rule");
			printwords("targets", &s->data.rule.targets);
			printwords("prereqs", &s->data.rule.prereqs);
			printwords("order_only", &s->data.rule.order_only);
			for (j = 0; j < s->data.rule.recipes.n; j++)
				printf("  recipe: %s\n", s->data.rule.recipes.v[j]);
			break;
		case NODE_RAW:
			printf("raw %s\n", s->data.raw.text);
			break;
		}
	}
}

static void
dump(const struct Ast *ast)
{
	dumpnodes(ast->v, ast->n, 0);
}

int
main(int argc, char **argv)
{
	const char *path;
	char *src;
	struct Ast ast;
	struct Ast out;

	path = argc > 1 ? argv[1] : "Makefile";
	src = readfile(path);
	if (!src) {
		fprintf(stderr, "could not read %s\n", path);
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
	dump(&out);
	freeast(&out);
	freeast(&ast);
	free(src);
	return 0;
}
