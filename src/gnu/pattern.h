#ifndef GNU_PATTERN_H
#define GNU_PATTERN_H

#include "internal.h"

struct PatRule {
	char *target;
	struct StrList prereqs;
	struct StrList order_only;
	struct RecipeList recipes;
	int builtin;
	int empty; /* a ; with nothing after it: the match is a rule with no commands */
};

/* a vpath directive: names matching pattern are looked for in dirs when they are not here */
struct VPath {
	char *pattern;
	struct StrList dirs;
};

struct PatRules {
	struct PatRule *v;
	size_t n;
	struct VPath *vpath;
	size_t nvpath;
};

int ispat(const char *s);
int patmatches(const char *pat, const char *name);
char *patmatchstem(const char *pat, const char *name);
char *patapplystem(const char *s, const char *stem);
char *patexpandstem(const char *s, const char *stem);
void collectpat(struct PatRules *rules, const struct RuleNode *rule, int builtin);
void collectsufpat(struct PatRules *rules, const struct RuleNode *rule);
int instpatrule(const struct PatRules *rules, const struct Graph *graph, struct Target *t, struct EvalCtx *ctx, struct Env *global, int allow_builtin);
void freepatrule(struct PatRules *rules);
void addvpaths(struct PatRules *rules, const struct StrList *directives);
/* name as it is found through vpath, else name itself; the result is the caller's */
char *vpathfind(const struct PatRules *rules, const char *name);

#endif
