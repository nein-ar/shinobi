#ifndef POSIX_H
#define POSIX_H

#include "shinobi.h"
#include "internal.h"

/* https://pubs.opengroup.org/onlinepubs/9799919799/ */

/* single suffix rule like .sh */
struct SingleSufRule {
	char *from;
	struct RecipeList recipes;
};

/* normal suffix like .c.o */
struct SufRule {
	char *from;
	char *to;
	struct RecipeList recipes;
};

/*holds all stored suffix rules*/
struct SufRules {
	struct SingleSufRule *singlesuf;
	size_t nsinglesuf;
	struct SufRule *sufs;
	size_t nsufs;
};

void seedenv(struct Env *env);
int collectsufrule(struct SufRules *rules, const struct RuleNode *rule);
int instsufrule(const struct SufRules *rules,
                const struct Graph *graph,
                struct Target *t,
                struct Env *env);
void freesufrules(struct SufRules *rules);

#endif
