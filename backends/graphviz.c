#include "graphviz.h"
#include "internal.h"

#include <stdio.h>
#include <string.h>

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
emitownerlabel(FILE *fp, const char *owner)
{
	const char *label;

	label = owner && owner[0] ? owner : "(root)";
	emitstr(fp, label);
}

static int
hasdependents(const struct Graph *graph, size_t idx)
{
	size_t i, j;
	const char *name;

	name = graph->v[idx].name;
	for (i = 0; i < graph->n; i++) {
		if (i == idx)
			continue;
		for (j = 0; j < graph->v[i].prereqs.n; j++) {
			if (strcmp(graph->v[i].prereqs.v[j], name) == 0)
				return 1;
		}
		for (j = 0; j < graph->v[i].impprereqs.n; j++) {
			if (strcmp(graph->v[i].impprereqs.v[j], name) == 0)
				return 1;
		}
		for (j = 0; j < graph->v[i].order_only.n; j++) {
			if (strcmp(graph->v[i].order_only.v[j], name) == 0)
				return 1;
		}
	}
	return 0;
}

static void
emitnode(FILE *fp, const struct Graph *graph, size_t i, const struct Target *t, int is_default)
{
	int dashed;

	dashed = t->phony ||
	         (t->recipes.n == 0 &&
	          (t->prereqs.n > 0 || t->impprereqs.n > 0 || t->order_only.n > 0)) ||
	         !hasdependents(graph, i);
	fprintf(fp, "  n%zu [label=\"", i);
	emitstr(fp, t->name);
	fprintf(fp, "\"");
	fprintf(fp, ", shape=box");
	if (dashed || is_default) {
		fprintf(fp, ", style=");
		if (dashed && is_default)
			fprintf(fp, "\"dashed,bold\"");
		else if (dashed)
			fprintf(fp, "dashed");
		else
			fprintf(fp, "bold");
	}
	fprintf(fp, "];\n");
}

static void
emitowners(FILE *fp, const struct Graph *graph, const char *owner)
{
	size_t i;
	const struct Target *def;

	def = defaulttarget(graph, owner);
	for (i = 0; i < graph->n; i++) {
		if (!targetownedby(&graph->v[i], owner))
			continue;
		emitnode(fp, graph, i, &graph->v[i], def == &graph->v[i]);
	}
}

static void
emitcluster(FILE *fp, const struct Graph *root, const struct SubGraph *sg, size_t *nextid)
{
	size_t i;
	size_t id;

	id = (*nextid)++;
	fprintf(fp, "  subgraph cluster_%zu {\n", id);
	fprintf(fp, "    label=\"");
	emitownerlabel(fp, sg->prefix);
	fprintf(fp, "\";\n");
	fprintf(fp, "    labelloc=t;\n");
	fprintf(fp, "    margin=12;\n");
	fprintf(fp, "    style=dashed;\n");
	fprintf(fp, "    color=\"#999999\";\n");
	emitowners(fp, root, sg->prefix);
	for (i = 0; i < sg->graph.nsubs; i++)
		emitcluster(fp, root, &sg->graph.subs[i], nextid);
	fprintf(fp, "  }\n");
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
	for (j = 0; j < t->impprereqs.n; j++) {
		dep = findctarget(graph, t->impprereqs.v[j]);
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
	size_t i, clusterid;

	fp = fopen(path, "w");
	if (!fp)
		return -1;

	fprintf(fp, "digraph shin {\n");
	fprintf(fp, "  rankdir=\"LR\";\n");
	fprintf(fp, "  graph [fontname=\"serif\"];\n");
	fprintf(fp, "  node [fontsize=10, fontname=\"serif\", shape=box, height=0.25];\n");
	fprintf(fp, "  edge [fontsize=10, fontname=\"serif\"];\n");
	emitowners(fp, graph, 0);
	clusterid = 0;
	for (i = 0; i < graph->nsubs; i++)
		emitcluster(fp, graph, &graph->subs[i], &clusterid);
	fprintf(fp, "\n");
	for (i = 0; i < graph->n; i++)
		emitedges(fp, graph, i, &graph->v[i]);
	fprintf(fp, "}\n");

	fclose(fp);
	return 0;
}
