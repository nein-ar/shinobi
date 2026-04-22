#include "internal.h"

#include <ctype.h>
#include <string.h>

void
initspecialtargets(struct SpecialTargets *targets)
{
	targets->posix = 0;
	targets->recipeprefix = '\t';
}

void
updatespecialassign(struct SpecialTargets *targets, const char *lhs, const char *rhs)
{
	size_t i;

	if (strcmp(lhs, ".RECIPEPREFIX") != 0)
		return;
	for (i = 0; rhs[i] && isspace((unsigned char)rhs[i]); i++)
		;
	if (rhs[i])
		targets->recipeprefix = rhs[i];
}

int
handlespecialrule(struct SpecialTargets *targets, const struct RuleNode *rule)
{
	if (rule->targets.n == 1 && strcmp(rule->targets.v[0], ".POSIX") == 0) {
		targets->posix = 1;
		return 1;
	}
	return 0;
}
