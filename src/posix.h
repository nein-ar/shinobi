#ifndef POSIX_H
#define POSIX_H

#include "shinobi.h"
#include "internal.h"

/* https://pubs.opengroup.org/onlinepubs/9799919799/ */

/* single suffix rule like .sh */
struct SingleSufRule {
	char *from;
	struct RecipeList recipes;
	int builtin;
};

struct SuffixList {
	char **v;
	size_t n;
};

/* normal suffix like .c.o */
struct SufRule {
	char *from;
	char *to;
	struct RecipeList recipes;
	int builtin;
};

/*holds all stored suffix rules*/
struct SufRules {
	struct SingleSufRule *singlesuf;
	size_t nsinglesuf;
	struct SufRule *sufs;
	size_t nsufs;
	struct SuffixList active;
};

struct PatRules;

int issinglesuf(const char *s, char **from);
int issuf(const struct SuffixList *list, const char *s, char **from, char **to);
void seedenv(struct Env *env, int posix, int envoverride, int nobuiltinvars, enum ShinMode mode);
void imprules(struct SufRules *rules, enum ShinMode mode);
int imppatrules(struct PatRules *rules, enum ShinMode mode);
int collectsufrule(struct SufRules *rules, const struct RuleNode *rule, int builtin);
int instsufrule(const struct SufRules *rules,
                const struct Graph *graph,
                struct Target *t,
                struct EvalCtx *ctx,
                struct Env *global,
                int allow_builtin);
int issufrule(const struct RuleNode *rule);
char *explicitstem(const struct SuffixList *list, const char *name);
void addsufs(struct SuffixList *list, const struct StrList *sufs);
void clearsufs(struct SuffixList *list);
void freesufrules(struct SufRules *rules);

#endif
