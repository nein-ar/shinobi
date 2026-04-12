#include "graphviz.h"
#include "internal.h"

#include <stdio.h>

/* graphviz backend */

static void
emitstr(FILE *fp, const char *s)
{
	size_t i;

	for (i = 0; s[i]; i++) {
		if (s[i] == '"' || s[i] == '\\')
			fputc('\\', fp);
		fputc(s[i], fp);
	}
}

static void
emitnode(FILE *fp, size_t i, const struct Target *t)
{
	fprintf(fp, "  n%zu [label=\"", i);
	emitstr(fp, t->name);
	fprintf(fp, "\"");
	if (t->recipes.n > 0) {
		fprintf(fp, ", shape=box");
	} else if (t->prereqs.n > 0 || t->order_only.n > 0) {
		fprintf(fp, ", style=dashed");
	}
	fprintf(fp, "];\n");
}

static void
emitedges(FILE *fp, const struct Graph *graph, size_t i, const struct Target *t)
{
	size_t j;
	const struct Target *dep;

	for (j = 0; j < t->prereqs.n; j++) {
		dep = findctarget(graph, t->prereqs.v[j]);
		if (!dep)
			continue;
		fprintf(fp, "  n%zu -> n%zu;\n", (size_t)(dep - graph->v), i);
	}
	for (j = 0; j < t->order_only.n; j++) {
		dep = findctarget(graph, t->order_only.v[j]);
		if (!dep)
			continue;
		fprintf(fp, "  n%zu -> n%zu [style=dashed];\n", (size_t)(dep - graph->v), i);
	}
}

int
gengraphviz(const struct Graph *graph, const char *path)
{
	FILE *fp;
	size_t i;

	fp = fopen(path, "w");
	if (!fp)
		return -1;

	fprintf(fp, "digraph shin {\n");
	fprintf(fp, "  rankdir=LR;\n");
	fprintf(fp, "  node [fontname=\"monospace\"];\n");
	for (i = 0; i < graph->n; i++)
		emitnode(fp, i, &graph->v[i]);
	fprintf(fp, "\n");
	for (i = 0; i < graph->n; i++)
		emitedges(fp, graph, i, &graph->v[i]);
	fprintf(fp, "}\n");

	fclose(fp);
	return 0;
}
