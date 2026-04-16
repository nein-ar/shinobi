#include "shinobi.h"
#include "internal.h"

#include <stdlib.h>
#include <string.h>

/*
 * eval does the second pass over the built ast
 *   seed builtins like CC and so on
 *   apply assignment semantics
 *   execute conditionals and flatten the chosen branch
 */

struct Var *
findvar(struct Env *env, const char *name)
{
	size_t i;

	for (i = 0; i < env->n; i++) {
		if (strcmp(env->v[i].name, name) == 0)
			return &env->v[i];
	}
	return 0;
}

void
freeenv(struct Env *env)
{
	size_t i;

	for (i = 0; i < env->n; i++) {
		free(env->v[i].name);
		free(env->v[i].val);
	}
	free(env->v);
	env->v = 0;
	env->n = 0;
}

void
copyenv(struct Env *dst, const struct Env *src)
{
	size_t i;

	memset(dst, 0, sizeof(*dst));
	if (src->n)
		dst->v = xrealloc(0, src->n * sizeof(dst->v[0]));
	for (i = 0; i < src->n; i++) {
		dst->v[i].name = xstrdup(src->v[i].name);
		dst->v[i].val = xstrdup(src->v[i].val);
		dst->v[i].simple = src->v[i].simple;
	}
	dst->n = src->n;
}

void
evalassign(struct EvalCtx *ctx, const struct AssignNode *in)
{
	struct Env *env;
	struct Var *v;
	char *rhs, *joined;

	env = ctx->env;
	switch (in->op) {
	case ASSIGN_EQ:
		envsetvar(env, in->lhs, xstrdup(in->rhs), 0);
		break;
	case ASSIGN_COLON_EQ:
		envsetvar(env, in->lhs, expandstr(ctx, in->rhs), 1);
		break;
	case ASSIGN_QMARK_EQ:
		if (!findvar(env, in->lhs))
			envsetvar(env, in->lhs, xstrdup(in->rhs), 0);
		break;
	case ASSIGN_PLUS_EQ:
		v = findvar(env, in->lhs);
		if (!v) {
			envsetvar(env, in->lhs, xstrdup(in->rhs), 0);
			break;
		}
		rhs = v->simple ? expandstr(ctx, in->rhs) : xstrdup(in->rhs);
		joined = cat3(v->val, " ", rhs);
		free(rhs);
		free(v->val);
		v->val = joined;
		break;
	case ASSIGN_BANG_EQ:
		envsetvar(env, in->lhs, expandstr(ctx, in->rhs), 1);
		break;
	}
}

static int
testcond(struct EvalCtx *ctx, const struct CondNode *cond)
{
	char *a, *b, *name;
	struct Var *v;
	int ok;

	if (cond->kind == COND_IFDEF || cond->kind == COND_IFNDEF) {
		name = expandstr(ctx, cond->arg1);
		v = findvar(ctx->env, name);
		ok = v != 0;
		free(name);
		if (cond->kind == COND_IFNDEF)
			ok = !ok;
		return ok;
	}

	a = cond->arg1 ? expandstr(ctx, cond->arg1) : xstrdup("");
	b = cond->arg2 ? expandstr(ctx, cond->arg2) : xstrdup("");
	ok = strcmp(a, b) == 0;
	free(a);
	free(b);
	if (cond->kind == COND_IFNEQ)
		ok = !ok;
	return ok;
}

static void
copywords(struct StrList *out, const struct StrList *in, struct EvalCtx *ctx)
{
	size_t i;

	memset(out, 0, sizeof(*out));
	for (i = 0; i < in->n; i++) {
		char *s;

		s = expandstr(ctx, in->v[i]);
		splitwords(out, s, strlen(s));
		free(s);
	}
}

static void
copyrecipes(struct RecipeList *out, const struct RecipeList *in)
{
	size_t i;

	memset(out, 0, sizeof(*out));
	for (i = 0; i < in->n; i++) {
		out->v = xrealloc(out->v, (out->n + 1) * sizeof(out->v[0]));
		out->v[out->n++] = xstrdup(in->v[i]);
	}
}

static int
evalnodes(const struct NodeList *in, struct NodeList *out, struct EvalCtx *ctx)
{
	size_t i;

	for (i = 0; i < in->n; i++) {
		const struct Node *src;
		struct Node node;

		src = &in->v[i];
		memset(&node, 0, sizeof(node));
		node.kind = src->kind;
		node.loc = src->loc;
		switch (src->kind) {
		case NODE_BLANK:
			break;
		case NODE_COMMENT:
			node.data.raw.text = xstrdup(src->data.raw.text);
			break;
		case NODE_RAW: {
			char *exp;

			exp = expandstr(ctx, src->data.raw.text);
			free(exp);
			node.kind = NODE_BLANK;
			break;
		}
		case NODE_INCLUDE:
			node.data.include.optional = src->data.include.optional;
			node.data.include.path = expandstr(ctx, src->data.include.path);
			break;
		case NODE_COND:
			if (testcond(ctx, &src->data.cond)) {
				if (evalnodes(&src->data.cond.thenpart, out, ctx) < 0)
					return -1;
			} else {
				if (evalnodes(&src->data.cond.elsepart, out, ctx) < 0)
					return -1;
			}
			continue;
		case NODE_ASSIGN:
			node.data.assign.lhs = xstrdup(src->data.assign.lhs);
			node.data.assign.op = src->data.assign.op;
			node.data.assign.tspec = src->data.assign.tspec;
			if (src->data.assign.op == ASSIGN_COLON_EQ || src->data.assign.op == ASSIGN_BANG_EQ)
				node.data.assign.rhs = expandstr(ctx, src->data.assign.rhs);
			else
				node.data.assign.rhs = xstrdup(src->data.assign.rhs);
			copywords(&node.data.assign.targets, &src->data.assign.targets, ctx);
			if (!src->data.assign.tspec)
				evalassign(ctx, &src->data.assign);
			break;
		case NODE_RULE:
			node.data.rule.dcolon = src->data.rule.dcolon;
			copywords(&node.data.rule.targets, &src->data.rule.targets, ctx);
			copywords(&node.data.rule.prereqs, &src->data.rule.prereqs, ctx);
			copywords(&node.data.rule.order_only, &src->data.rule.order_only, ctx);
			copyrecipes(&node.data.rule.recipes, &src->data.rule.recipes);
			break;
		}
		addnode(out, node);
	}
	return 0;
}

int
eval(const struct Ast *ast, struct Ast *out)
{
	struct Env env;
	struct EvalCtx ctx;
	int rc;

	memset(out, 0, sizeof(*out));
	memset(&env, 0, sizeof(env));
	memset(&ctx, 0, sizeof(ctx));
	seedenv(&env);
	ctx.env = &env;
	rc = evalnodes((const struct NodeList *)ast, (struct NodeList *)out, &ctx);
	freeenv(&env);
	if (rc == 0 && ctx.errors)
		return -1;
	return rc;
}

static void
freenodes(struct NodeList *list)
{
	size_t i;

	for (i = 0; i < list->n; i++) {
		switch (list->v[i].kind) {
		case NODE_COMMENT:
		case NODE_RAW:
			free(list->v[i].data.raw.text);
			break;
		case NODE_ASSIGN:
			free(list->v[i].data.assign.lhs);
			free(list->v[i].data.assign.rhs);
			freestrs(&list->v[i].data.assign.targets);
			break;
		case NODE_RULE:
			freestrs(&list->v[i].data.rule.targets);
			freestrs(&list->v[i].data.rule.prereqs);
			freestrs(&list->v[i].data.rule.order_only);
			freerecipes(&list->v[i].data.rule.recipes);
			break;
		case NODE_INCLUDE:
			free(list->v[i].data.include.path);
			break;
		case NODE_COND:
			free(list->v[i].data.cond.arg1);
			free(list->v[i].data.cond.arg2);
			free(list->v[i].data.cond.raw);
			freenodes(&list->v[i].data.cond.thenpart);
			freenodes(&list->v[i].data.cond.elsepart);
			break;
		case NODE_BLANK:
			break;
		}
	}
	free(list->v);
	list->v = 0;
	list->n = 0;
}

void
freeast(struct Ast *ast)
{
	freenodes((struct NodeList *)ast);
}
