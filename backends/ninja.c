#include "ninja.h"
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ninja backend */

static void
emitrule(FILE *fp, const struct Target *t, int id)
{
	size_t i;

	fprintf(fp, "rule r%d\n", id);
	fprintf(fp, "  command =");
	for (i = 0; i < t->recipes.n; i++) {
		fprintf(fp, "%s %s", i == 0 ? "" : " &&", t->recipes.v[i]);
	}
	fprintf(fp, "\n\n");
}

int
genninja(const struct Graph *graph, const char *path)
{
	FILE *fp;
	size_t i, j;
	int ruleid;

	fp = fopen(path, "w");
	if (!fp)
		return -1;

	ruleid = 0;
	for (i = 0; i < graph->n; i++) {
		if (graph->v[i].recipes.n > 0) {
			emitrule(fp, &graph->v[i], ++ruleid);
			fprintf(fp, "build %s: r%d", graph->v[i].name, ruleid);
			for (j = 0; j < graph->v[i].prereqs.n; j++)
				fprintf(fp, " %s", graph->v[i].prereqs.v[j]);
			if (graph->v[i].order_only.n) {
				fprintf(fp, " ||");
				for (j = 0; j < graph->v[i].order_only.n; j++)
					fprintf(fp, " %s", graph->v[i].order_only.v[j]);
			}
			fprintf(fp, "\n\n");
		}
	}

	fclose(fp);
	return 0;
}
