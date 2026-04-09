#include "shinobi.h"
#include "internal.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * eval does the second pass over the built ast
 *   seed builtins like CC and so on
 *   apply assignment semantics
 *   expand plain var refs and simple substitution refs
 *   execute conditionals and flatten the chosen branch
 *
 * right now only a small subset of gmake syntax is handled.
 */

static int evalerrs;

static void
evalerr(const char *msg, const char *detail)
{
	if (detail)
		fprintf(stderr, "eval: unsupported: %s: %s\n", msg, detail);
	else
		fprintf(stderr, "eval: unsupported: %s\n", msg);
	evalerrs++;
}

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

static int
isplainvar(const char *s, size_t n)
{
	size_t i;

	if (!n)
		return 0;
	for (i = 0; i < n; i++) {
		if (!(isalnum((unsigned char)s[i]) || s[i] == '_'))
			return 0;
	}
	return 1;
}

static char *
substword(const char *word, size_t n, const char *from, const char *to)
{
	size_t nfrom, nto;
	const char *pct;
	char *out;

	nfrom = strlen(from);
	nto = strlen(to);
	pct = strchr(from, '%');
	if (!pct) {
		if (n < nfrom || memcmp(word + n - nfrom, from, nfrom) != 0)
			return xstrndup(word, n);
		out = xmalloc(n - nfrom + nto + 1);
		memcpy(out, word, n - nfrom);
		memcpy(out + n - nfrom, to, nto);
		out[n - nfrom + nto] = 0;
		return out;
	}
	{
		size_t pre, suf, stem;
		const char *tpct;

		pre = (size_t)(pct - from);
		suf = nfrom - pre - 1;
		if (n < pre + suf)
			return xstrndup(word, n);
		if (memcmp(word, from, pre) != 0 || memcmp(word + n - suf, pct + 1, suf) != 0)
			return xstrndup(word, n);
		stem = n - pre - suf;
		tpct = strchr(to, '%');
		if (!tpct) {
			out = xstrdup(to);
			return out;
		}
		{
			size_t tpre, tsuf;

			tpre = (size_t)(tpct - to);
			tsuf = nto - tpre - 1;
			out = xmalloc(tpre + stem + tsuf + 1);
			memcpy(out, to, tpre);
			memcpy(out + tpre, word + pre, stem);
			memcpy(out + tpre + stem, tpct + 1, tsuf);
			out[tpre + stem + tsuf] = 0;
			return out;
		}
	}
}

static char *
substval(const char *val, const char *from, const char *to)
{
	size_t i, j, n, cap, len, wn;
	char *out, *part;

	n = strlen(val);
	cap = n + 1;
	len = 0;
	out = xmalloc(cap);
	for (i = 0; i < n;) {
		if (isspace((unsigned char)val[i])) {
			if (len + 2 > cap) {
				cap *= 2;
				out = xrealloc(out, cap);
			}
			out[len++] = val[i++];
			continue;
		}
		j = i;
		while (j < n && !isspace((unsigned char)val[j]))
			j++;
		part = substword(val + i, j - i, from, to);
		wn = strlen(part);
		if (len + wn + 1 > cap) {
			cap = len + wn + 1;
			out = xrealloc(out, cap);
		}
		memcpy(out + len, part, wn);
		len += wn;
		free(part);
		i = j;
	}
	out[len] = 0;
	return out;
}

static int
issubstref(const char *s, size_t n, size_t *colon, size_t *eq)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (s[i] == ':') {
			*colon = i;
			break;
		}
		if (!(isalnum((unsigned char)s[i]) || s[i] == '_'))
			return 0;
	}
	if (i == 0 || i >= n)
		return 0;
	for (i = *colon + 1; i < n; i++) {
		if (s[i] == '=') {
			*eq = i;
			return i > *colon + 1;
		}
	}
	return 0;
}

static ptrdiff_t
findargcomma(const char *s, size_t n)
{
	size_t i, depth;

	depth = 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && i + 1 < n && (s[i + 1] == '(' || s[i + 1] == '{')) {
			depth++;
			i++;
			continue;
		}
		if ((s[i] == ')' || s[i] == '}') && depth > 0) {
			depth--;
			continue;
		}
		if (s[i] == ',' && depth == 0)
			return (ptrdiff_t)i;
	}
	return -1;
}

char *
expandstr(struct Env *env, const char *s)
{
	size_t i, j, k, n, cap, len, inner, start, colon, eq;
	char close;
	char *out, *name, *val, *from, *to;
	struct Var *v;

	n = strlen(s);
	cap = n + 1;
	len = 0;
	out = xmalloc(cap);
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && i + 1 < n && s[i + 1] == '$') {
			if (len + 3 > cap) {
				cap *= 2;
				out = xrealloc(out, cap);
			}
			out[len++] = '$';
			out[len++] = '$';
			i++;
			continue;
		}
		if (s[i] != '$' || i + 1 >= n || (s[i + 1] != '(' && s[i + 1] != '{')) {
			if (len + 2 > cap) {
				cap *= 2;
				out = xrealloc(out, cap);
			}
			out[len++] = s[i];
			continue;
		}
		close = s[i + 1] == '(' ? ')' : '}';
		start = i;
		j = i + 2;
		inner = 1;
		while (j < n && inner) {
			if (s[j] == '$' && j + 1 < n && (s[j + 1] == '(' || s[j + 1] == '{')) {
				inner++;
				j += 2;
				continue;
			}
			if (s[j] == close)
				inner--;
			j++;
		}
		if (inner) {
			if (len + (n - start) + 1 > cap) {
				cap = len + (n - start) + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, s + start, n - start);
			len += n - start;
			break;
		}
		if (isplainvar(s + i + 2, j - i - 3)) {
			name = xstrndup(s + i + 2, j - i - 3);
			v = findvar(env, name);
			free(name);
			val = v ? expandstr(env, v->val) : xstrdup("");
			k = strlen(val);
			if (len + k + 1 > cap) {
				cap = len + k + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, val, k);
			len += k;
			free(val);
		} else if (issubstref(s + i + 2, j - i - 3, &colon, &eq)) {
			name = xstrndup(s + i + 2, colon);
			from = xstrndup(s + i + 2 + colon + 1, eq - colon - 1);
			to = xstrndup(s + i + 2 + eq + 1, j - i - 4 - eq);
			v = findvar(env, name);
			free(name);
			if (v) {
				char *base;

				base = expandstr(env, v->val);
				val = substval(base, from, to);
				free(base);
			} else {
				val = xstrdup("");
			}
			free(from);
			free(to);
			k = strlen(val);
			if (len + k + 1 > cap) {
				cap = len + k + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, val, k);
			len += k;
			free(val);
		} else if (j - i - 3 >= 10 &&
		           memcmp(s + i + 2, "wildcard", 8) == 0 &&
		           isspace((unsigned char)s[i + 10])) {
			char *pat_raw, *pat_exp, *val;
			size_t pstart;

			pstart = i + 11;
			pat_raw = xstrndup(s + pstart, j - 1 - pstart);
			pat_exp = expandstr(env, pat_raw);
			free(pat_raw);
			val = fnwildcard(pat_exp);
			free(pat_exp);
			k = strlen(val);
			if (len + k + 1 > cap) {
				cap = len + k + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, val, k);
			len += k;
			free(val);
		} else if (j - i - 3 >= 7 &&
		           memcmp(s + i + 2, "shell", 5) == 0 &&
		           isspace((unsigned char)s[i + 7])) {
			char *cmd_raw, *cmd_exp, *val;
			size_t cstart;

			cstart = i + 8;
			cmd_raw = xstrndup(s + cstart, j - 1 - cstart);
			cmd_exp = expandstr(env, cmd_raw);
			free(cmd_raw);
			val = fnshell(cmd_exp);
			free(cmd_exp);
			k = strlen(val);
			if (len + k + 1 > cap) {
				cap = len + k + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, val, k);
			len += k;
			free(val);
		} else if (j - i - 3 >= 6 &&
		           memcmp(s + i + 2, "filter", 6) == 0) {
			char *args_raw, *pat_raw, *text_raw;
			char *pat_exp, *text_exp, *val;
			size_t astart;
			ptrdiff_t comma;

			astart = i + 8;
			while (astart < j - 1 && isspace((unsigned char)s[astart]))
				astart++;
			args_raw = xstrndup(s + astart, j - 1 - astart);
			comma = findargcomma(args_raw, strlen(args_raw));
			if (comma < 0) {
				evalerr("malformed function arguments", "$(filter)");
				free(args_raw);
				val = xstrdup("");
			} else {
				pat_raw = xstrndup(args_raw, (size_t)comma);
				text_raw = xstrdup(args_raw + comma + 1);
				free(args_raw);
				pat_exp = expandstr(env, pat_raw);
				text_exp = expandstr(env, text_raw);
				free(pat_raw);
				free(text_raw);
				val = fnfilter(pat_exp, text_exp);
				free(pat_exp);
				free(text_exp);
			}
			k = strlen(val);
			if (len + k + 1 > cap) {
				cap = len + k + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, val, k);
			len += k;
			free(val);
		} else if (j - i - 3 >= 10 &&
		           memcmp(s + i + 2, "filter-out", 10) == 0) {
			char *args_raw, *pat_raw, *text_raw;
			char *pat_exp, *text_exp, *val;
			size_t astart;
			ptrdiff_t comma;

			astart = i + 12;
			while (astart < j - 1 && isspace((unsigned char)s[astart]))
				astart++;
			args_raw = xstrndup(s + astart, j - 1 - astart);
			comma = findargcomma(args_raw, strlen(args_raw));
			if (comma < 0) {
				evalerr("malformed function arguments", "$(filter-out)");
				free(args_raw);
				val = xstrdup("");
			} else {
				pat_raw = xstrndup(args_raw, (size_t)comma);
				text_raw = xstrdup(args_raw + comma + 1);
				free(args_raw);
				pat_exp = expandstr(env, pat_raw);
				text_exp = expandstr(env, text_raw);
				free(pat_raw);
				free(text_raw);
				val = fnfilterout(pat_exp, text_exp);
				free(pat_exp);
				free(text_exp);
			}
			k = strlen(val);
			if (len + k + 1 > cap) {
				cap = len + k + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, val, k);
			len += k;
			free(val);
		} else if (j - i - 3 >= 9 &&
		           memcmp(s + i + 2, "addprefix", 9) == 0) {
			char *args_raw, *pre_raw, *names_raw;
			char *pre_exp, *names_exp, *val;
			size_t astart;
			ptrdiff_t comma;

			astart = i + 11;
			while (astart < j - 1 && isspace((unsigned char)s[astart]))
				astart++;
			args_raw = xstrndup(s + astart, j - 1 - astart);
			comma = findargcomma(args_raw, strlen(args_raw));
			if (comma < 0) {
				evalerr("malformed function arguments", "$(addprefix)");
				free(args_raw);
				val = xstrdup("");
			} else {
				pre_raw = xstrndup(args_raw, (size_t)comma);
				names_raw = xstrdup(args_raw + comma + 1);
				free(args_raw);
				pre_exp = expandstr(env, pre_raw);
				names_exp = expandstr(env, names_raw);
				free(pre_raw);
				free(names_raw);
				val = fnaddprefix(pre_exp, names_exp);
				free(pre_exp);
				free(names_exp);
			}
			k = strlen(val);
			if (len + k + 1 > cap) {
				cap = len + k + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, val, k);
			len += k;
			free(val);
		} else if (j - i - 3 >= 4 &&
		           memcmp(s + i + 2, "info", 4) == 0) {
			char *text_raw, *text_exp, *val;
			size_t tstart;

			tstart = i + 6;
			while (tstart < j - 1 && isspace((unsigned char)s[tstart]))
				tstart++;
			text_raw = xstrndup(s + tstart, j - 1 - tstart);
			text_exp = expandstr(env, text_raw);
			free(text_raw);
			val = fninfo(text_exp);
			free(text_exp);
			k = strlen(val);
			if (len + k + 1 > cap) {
				cap = len + k + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, val, k);
			len += k;
			free(val);
		} else {
			char *unsup;

			unsup = xstrndup(s + start, j - start);
			evalerr("variable reference or function", unsup);
			free(unsup);
			k = j - start;
			if (len + k + 1 > cap) {
				cap = len + k + 1;
				out = xrealloc(out, cap);
			}
			memcpy(out + len, s + start, k);
			len += k;
		}
		i = j - 1;
	}
	out[len] = 0;
	return out;
}

static void
setvar(struct Env *env, const char *name, char *val, int simple)
{
	struct Var *v;

	v = findvar(env, name);
	if (v) {
		free(v->val);
		v->val = val;
		v->simple = simple;
		return;
	}
	env->v = xrealloc(env->v, (env->n + 1) * sizeof(env->v[0]));
	env->v[env->n].name = xstrdup(name);
	env->v[env->n].val = val;
	env->v[env->n].simple = simple;
	env->n++;
}

void
seedenv(struct Env *env)
{
	setvar(env, "CC", xstrdup("cc"), 1);
	setvar(env, "CXX", xstrdup("c++"), 1);
	setvar(env, "CPP", xstrdup("$(CC) -E"), 0);
	setvar(env, "AR", xstrdup("ar"), 1);
	setvar(env, "ARFLAGS", xstrdup("-rv"), 1);
	setvar(env, "AS", xstrdup("as"), 1);
	setvar(env, "LD", xstrdup("ld"), 1);
	setvar(env, "LEX", xstrdup("lex"), 1);
	setvar(env, "YACC", xstrdup("yacc"), 1);
	setvar(env, "SHELL", xstrdup("/bin/sh"), 1);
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
evalassign(struct Env *env, const struct AssignNode *in)
{
	struct Var *v;
	char *rhs, *joined;

	switch (in->op) {
	case ASSIGN_EQ:
		setvar(env, in->lhs, xstrdup(in->rhs), 0);
		break;
	case ASSIGN_COLON_EQ:
		setvar(env, in->lhs, expandstr(env, in->rhs), 1);
		break;
	case ASSIGN_QMARK_EQ:
		if (!findvar(env, in->lhs))
			setvar(env, in->lhs, xstrdup(in->rhs), 0);
		break;
	case ASSIGN_PLUS_EQ:
		v = findvar(env, in->lhs);
		if (!v) {
			setvar(env, in->lhs, xstrdup(in->rhs), 0);
			break;
		}
		rhs = v->simple ? expandstr(env, in->rhs) : xstrdup(in->rhs);
		joined = cat3(v->val, " ", rhs);
		free(rhs);
		free(v->val);
		v->val = joined;
		break;
	case ASSIGN_BANG_EQ:
		setvar(env, in->lhs, expandstr(env, in->rhs), 1);
		break;
	}
}

static int
testcond(struct Env *env, const struct CondNode *cond)
{
	char *a, *b, *name;
	struct Var *v;
	int ok;

	if (cond->kind == COND_IFDEF || cond->kind == COND_IFNDEF) {
		name = expandstr(env, cond->arg1);
		v = findvar(env, name);
		ok = v != 0;
		free(name);
		if (cond->kind == COND_IFNDEF)
			ok = !ok;
		return ok;
	}

	a = cond->arg1 ? expandstr(env, cond->arg1) : xstrdup("");
	b = cond->arg2 ? expandstr(env, cond->arg2) : xstrdup("");
	ok = strcmp(a, b) == 0;
	free(a);
	free(b);
	if (cond->kind == COND_IFNEQ)
		ok = !ok;
	return ok;
}

static void
copywords(struct StrList *out, const struct StrList *in, struct Env *env)
{
	size_t i;

	memset(out, 0, sizeof(*out));
	for (i = 0; i < in->n; i++) {
		char *s = expandstr(env, in->v[i]);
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
evalnodes(const struct NodeList *in, struct NodeList *out, struct Env *env)
{
	size_t i;

	memset(out, 0, sizeof(*out));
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

			exp = expandstr(env, src->data.raw.text);
			free(exp);
			node.kind = NODE_BLANK;
			break;
		}
		case NODE_INCLUDE:
			node.data.include.optional = src->data.include.optional;
			node.data.include.path = expandstr(env, src->data.include.path);
			break;
		case NODE_COND:
			if (testcond(env, &src->data.cond)) {
				if (evalnodes(&src->data.cond.thenpart, out, env) < 0)
					return -1;
			} else {
				if (evalnodes(&src->data.cond.elsepart, out, env) < 0)
					return -1;
			}
			continue;
		case NODE_ASSIGN:
			node.data.assign.lhs = xstrdup(src->data.assign.lhs);
			node.data.assign.op = src->data.assign.op;
			node.data.assign.tspec = src->data.assign.tspec;
			if (src->data.assign.op == ASSIGN_COLON_EQ || src->data.assign.op == ASSIGN_BANG_EQ)
				node.data.assign.rhs = expandstr(env, src->data.assign.rhs);
			else
				node.data.assign.rhs = xstrdup(src->data.assign.rhs);
			copywords(&node.data.assign.targets, &src->data.assign.targets, env);
			if (!src->data.assign.tspec)
				evalassign(env, &src->data.assign);
			break;
		case NODE_RULE:
			copywords(&node.data.rule.targets, &src->data.rule.targets, env);
			copywords(&node.data.rule.prereqs, &src->data.rule.prereqs, env);
			copywords(&node.data.rule.order_only, &src->data.rule.order_only, env);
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
	int rc;

	memset(&env, 0, sizeof(env));
	seedenv(&env);
	evalerrs = 0;
	rc = evalnodes((const struct NodeList *)ast, (struct NodeList *)out, &env);
	freeenv(&env);
	if (rc == 0 && evalerrs)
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
