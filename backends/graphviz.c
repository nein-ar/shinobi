#include "graphviz.h"
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* graphviz backend */

struct Style {
	const char *stroke;
	const char *fill;
	const char *cluster;
};

static const struct Style styles[] = {
    {"#0F766E", "#CCFBF1", "#F0FDFA"},
    {"#2563EB", "#DBEAFE", "#EFF6FF"},
    {"#CA8A04", "#FEF3C7", "#FFFBEB"},
    {"#C2410C", "#FED7AA", "#FFF7ED"},
    {"#9333EA", "#E9D5FF", "#FAF5FF"},
    {"#BE185D", "#FBCFE8", "#FDF2F8"},
    {"#4F46E5", "#C7D2FE", "#EEF2FF"},
    {"#059669", "#D1FAE5", "#ECFDF5"},
};

static size_t styleorder[sizeof(styles) / sizeof(styles[0])];
static size_t nextstyle;

static void
shufflestyles(void)
{
	size_t i;

	for (i = 0; i < sizeof(styles) / sizeof(styles[0]); i++)
		styleorder[i] = i;
	for (i = sizeof(styles) / sizeof(styles[0]); i > 1; i--) {
		size_t j, t;

		j = (size_t)(rand() % (int)i);
		t = styleorder[i - 1];
		styleorder[i - 1] = styleorder[j];
		styleorder[j] = t;
	}
	nextstyle = 0;
}

static const struct Style *
pickstyle(void)
{
	if (nextstyle >= sizeof(styles) / sizeof(styles[0]))
		shufflestyles();
	return &styles[styleorder[nextstyle++]];
}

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

static void
emitnode(FILE *fp, size_t i, const struct Target *t)
{
	fprintf(fp, "  n%zu [label=\"", i);
	emitstr(fp, t->name);
	fprintf(fp, "\", penwidth=1.2, color=\"#000000\", fillcolor=\"#FFFFFF\"");
	if (t->recipes.n > 0) {
		fprintf(fp, ", shape=box, style=\"filled,rounded\"");
	} else if (t->prereqs.n > 0 || t->order_only.n > 0) {
		fprintf(fp, ", shape=box, style=\"filled,dashed,rounded\"");
	} else {
		fprintf(fp, ", style=filled");
	}
	fprintf(fp, "];\n");
}

static void
emitowners(FILE *fp, const struct Graph *graph, const char *owner)
{
	size_t i;

	for (i = 0; i < graph->n; i++) {
		if (!targetownedby(&graph->v[i], owner))
			continue;
		emitnode(fp, i, &graph->v[i]);
	}
}

static void
emitcluster(FILE *fp, const struct Graph *root, const struct SubGraph *sg, size_t *nextid)
{
	size_t i;
	const struct Style *st;
	size_t id;

	id = (*nextid)++;
	st = pickstyle();
	fprintf(fp, "  subgraph cluster_%zu {\n", id);
	fprintf(fp, "    label=\"");
	emitownerlabel(fp, sg->prefix);
	fprintf(fp, "\";\n");
	fprintf(fp, "    labelloc=t;\n");
	fprintf(fp, "    margin=18;\n");
	fprintf(fp, "    style=\"rounded,filled\";\n");
	fprintf(fp, "    color=\"%s\";\n    fillcolor=\"%s\";\n", st->stroke, st->cluster);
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
		fprintf(fp, "  n%zu -> n%zu [color=\"#475569\", penwidth=1.2];\n",
		        (size_t)(dep - graph->v), i);
	}
	for (j = 0; j < t->order_only.n; j++) {
		dep = findctarget(graph, t->order_only.v[j]);
		if (!dep)
			continue;
		fprintf(fp, "  n%zu -> n%zu [style=dashed, color=\"#F59E0B\", penwidth=1.2];\n",
		        (size_t)(dep - graph->v), i);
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
	srand((unsigned)time(0));
	shufflestyles();

	fprintf(fp, "digraph shin {\n");
	fprintf(fp, "  rankdir=LR;\n");
	fprintf(fp, "  graph [bgcolor=\"#FFFFFF\", pad=0.3, nodesep=0.4, ranksep=0.7, splines=true];\n");
	fprintf(fp, "  node [fontname=\"monospace\", fontsize=10];\n");
	fprintf(fp, "  edge [arrowsize=0.7];\n");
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
