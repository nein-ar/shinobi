#include "internal.h"

#include <ctype.h>
#include <string.h>

void
initspecialtargets(struct SpecialTargets *targets)
{
	targets->posix = 0;
	memset(&targets->phony, 0, sizeof(targets->phony));
	targets->recipeprefix = '\t';
	targets->export_all = 0;
	targets->secondary = 0;
	targets->oneshell = 0;
	targets->secondexp = 0;
	targets->silent = 0;
	memset(&targets->silenttargets, 0, sizeof(targets->silenttargets));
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
	size_t i;

	if (rule->targets.n == 1 && strcmp(rule->targets.v[0], ".POSIX") == 0) {
		targets->posix = 1;
		return 1;
	}
	if (rule->targets.n == 1 && strcmp(rule->targets.v[0], ".PHONY") == 0) {
		for (i = 0; i < rule->prereqs.n; i++) {
			if (!hasword(&targets->phony, rule->prereqs.v[i]))
				addstr(&targets->phony, rule->prereqs.v[i]);
		}
		return 1;
	}
	if (rule->targets.n == 1 && strcmp(rule->targets.v[0], ".SECONDARY") == 0 && rule->prereqs.n == 0) {
		targets->secondary = 1;
		return 1;
	}
	if (rule->targets.n == 1 && strcmp(rule->targets.v[0], ".SECONDEXPANSION") == 0 && rule->prereqs.n == 0) {
		targets->secondexp = 1;
		return 1;
	}
	if (rule->targets.n == 1 && strcmp(rule->targets.v[0], ".ONESHELL") == 0 && rule->prereqs.n == 0) {
		targets->oneshell = 1;
		return 1;
	}
	if (rule->targets.n == 1 && strcmp(rule->targets.v[0], ".SILENT") == 0) {
		if (rule->prereqs.n == 0)
			targets->silent = 1;
		for (i = 0; i < rule->prereqs.n; i++) {
			if (!hasword(&targets->silenttargets, rule->prereqs.v[i]))
				addstr(&targets->silenttargets, rule->prereqs.v[i]);
		}
		return 1;
	}
	if (rule->targets.n == 1 && strcmp(rule->targets.v[0], ".EXPORT_ALL_VARIABLES") == 0) {
		targets->export_all = 1;
		return 1;
	}
	return 0;
}
