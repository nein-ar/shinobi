#ifndef GNU_PATTERN_H
#define GNU_PATTERN_H

#include "internal.h"

struct PatRule {
	char *target;
	struct StrList prereqs;
	struct StrList order_only;
	struct RecipeList recipes;
	int builtin;
};

struct PatRules {
	struct PatRule *v;
	size_t n;
};

int ispat(const char *s);
int patmatches(const char *pat, const char *name);
char *patmatchstem(const char *pat, const char *name);
char *patapplystem(const char *s, const char *stem);
char *patexpandstem(const char *s, const char *stem);
void collectpat(struct PatRules *rules, const struct RuleNode *rule, int builtin);
int instpatrule(const struct PatRules *rules, const struct Graph *graph, struct Target *t, struct EvalCtx *ctx, int allow_builtin);
void freepatrule(struct PatRules *rules);

#endif
