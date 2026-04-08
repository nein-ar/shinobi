#include "shinobi.h"
#include "ninja.h"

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
	if (fread(buf, 1, (size_t)n, fp) != (size_t)n) {
		fclose(fp);
		free(buf);
		return 0;
	}
	buf[n] = 0;
	fclose(fp);
	return buf;
}

int
main(int argc, char **argv)
{
	const char *path;
	char *src;
	struct Ast ast;
	struct Ast out;
	struct Graph graph;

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
	if (buildgraph(&out, &graph) < 0) {
		fprintf(stderr, "graph error in %s\n", path);
		freeast(&out);
		freeast(&ast);
		free(src);
		return 1;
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
