#include "shinobi.h"
#include "internal.h"
#include "gnu/pattern.h"
#include "posix.h"

#include <errno.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
 * eval does the second pass over the built ast
 *   seed builtins like CC and so on
 *   apply assignment semantics
 *   execute conditionals and flatten the chosen branch
 */

static char *
runshellassign(const char *cmd)
{
	FILE *fp;
	char buf[4096];
	char *out;
	size_t len, cap, nread, i;

	fp = popen(cmd, "r");
	if (!fp)
		return xstrdup("");

	cap = 64;
	len = 0;
	out = xmalloc(cap);
	out[0] = 0;

	while ((nread = fread(buf, 1, sizeof(buf), fp)) > 0) {
		if (len + nread + 1 > cap) {
			while (cap < len + nread + 1)
				cap *= 2;
			out = xrealloc(out, cap);
		}
		memcpy(out + len, buf, nread);
		len += nread;
	}
	out[len] = 0;
	pclose(fp);
	if (len > 0 && out[len - 1] == '\n') {
		len--;
		if (len > 0 && out[len - 1] == '\r')
			len--;
		out[len] = 0;
	} else if (len > 0 && out[len - 1] == '\r') {
		len--;
		out[len] = 0;
	}

	for (i = 0; i < len; i++) {
		if (out[i] == '\n' || out[i] == '\r')
			out[i] = ' ';
	}
	return out;
}

static char *
escapedollars(const char *s)
{
	size_t i, n, ndollar;
	char *out;
	size_t j;

	n = strlen(s);
	ndollar = 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '$')
			ndollar++;
	}
	out = xmalloc(n + ndollar + 1);
	j = 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '$')
			out[j++] = '$';
		out[j++] = s[i];
	}
	out[j] = 0;
	return out;
}

static void
removeexportname(struct StrList *list, const char *name)
{
	size_t i;

	for (i = 0; i < list->n; i++) {
		if (strcmp(list->v[i], name) != 0)
			continue;
		free(list->v[i]);
		memmove(&list->v[i], &list->v[i + 1], (list->n - i - 1) * sizeof(list->v[0]));
		list->n--;
		return;
	}
}

static int
assignexported(const struct EvalCtx *ctx, const struct AssignNode *in)
{
	if (in->exported > 0)
		return 1;
	if (in->exported < 0)
		return 0;
	if (hasword(&ctx->unexports, in->lhs))
		return 0;
	if (hasword(&ctx->exports, in->lhs))
		return 1;
	return ctx->export_all;
}

static void assignvar(struct EvalCtx *ctx, const struct AssignNode *in);

/* a MAKEFLAGS that holds R drops the builtin variables from its assignment on, as make does. */
void
evalassign(struct EvalCtx *ctx, const struct AssignNode *in)
{
	assignvar(ctx, in);
	if (strcmp(in->lhs, "MAKEFLAGS") == 0 && makeflagsset(ctx->env, "R"))
		dropbuiltinvars(ctx->env);
}

static void
assignvar(struct EvalCtx *ctx, const struct AssignNode *in)
{
	struct Env *env;
	struct Var *v;
	char *lhs, *rhs, *joined;
	enum Origin o;
	int exported;

	env = ctx->env;
	o = in->origin ? in->origin : ORIGIN_FILE;
	exported = assignexported(ctx, in);
	lhs = expandstr(ctx, in->lhs);
	switch (in->op) {
	case ASSIGN_EQ:
		envsetvar(env, lhs, xstrdup(in->rhs), 0, o, exported);
		break;
	case ASSIGN_DCOLON_EQ:
		if (ctx->mode == MODE_POSIX_2008) {
			dielikemake(ctx->cur_path, ctx->cur_line, "'::=' is not valid in POSIX 2008", 0);
			ctx->errors++;
			break;
		}
		envsetvar(env, lhs, expandstr(ctx, in->rhs), 1, o, exported);
		break;
	case ASSIGN_COLON_EQ:
		/* := is a gnu extension. posix uses ::= for simple expansion.
		 * bsd := is different again, equivalent to posix :::= */
		if (ctx->mode == MODE_POSIX_2024) {
			dielikemake(ctx->cur_path, ctx->cur_line, "':=' is not valid in POSIX 2024, use '::='", 0);
			ctx->errors++;
			break;
		}
		if (ctx->mode == MODE_POSIX_2008) {
			dielikemake(ctx->cur_path, ctx->cur_line, "':=' is not valid in POSIX 2008", 0);
			ctx->errors++;
			break;
		}
		envsetvar(env, lhs, expandstr(ctx, in->rhs), 1, o, exported);
		break;
	case ASSIGN_COLON3_EQ:
		if (ctx->mode == MODE_POSIX_2008) {
			dielikemake(ctx->cur_path, ctx->cur_line, "':::=' is not valid in POSIX 2008", 0);
			ctx->errors++;
			break;
		}
		/* expand now, escape the result so re-expansion on use gives back the same value */
		rhs = expandstr(ctx, in->rhs);
		joined = escapedollars(rhs);
		free(rhs);
		envsetvar(env, lhs, joined, 0, o, exported);
		break;
	case ASSIGN_QMARK_EQ:
		if (ctx->mode == MODE_POSIX_2008) {
			dielikemake(ctx->cur_path, ctx->cur_line, "'?=' is not valid in POSIX 2008", 0);
			ctx->errors++;
			break;
		}
		if (!findvar(env, lhs))
			envsetvar(env, lhs, xstrdup(in->rhs), 0, o, exported);
		break;
	case ASSIGN_PLUS_EQ:
		if (ctx->mode == MODE_POSIX_2008) {
			dielikemake(ctx->cur_path, ctx->cur_line, "'+=' is not valid in POSIX 2008", 0);
			ctx->errors++;
			break;
		}
		v = findvar(env, lhs);
		if (!v) {
			envsetvar(env, lhs, xstrdup(in->rhs), 0, o, in->exported);
			break;
		}
		if ((int)o < (int)v->origin)
			break;
		rhs = v->simple ? expandstr(ctx, in->rhs) : xstrdup(in->rhs);
		joined = v->val[0] ? cat3(v->val, " ", rhs) : xstrdup(rhs);
		free(rhs);
		free(v->val);
		v->val = joined;
		v->origin = o;
		if (exported)
			v->exported = 1;
		break;
	case ASSIGN_BANG_EQ:
		if (ctx->mode == MODE_POSIX_2008) {
			dielikemake(ctx->cur_path, ctx->cur_line, "'!=' is not valid in POSIX 2008", 0);
			ctx->errors++;
			break;
		}
		rhs = expandstr(ctx, in->rhs);
		joined = runshellassign(rhs);
		free(rhs);
		envsetvar(env, lhs, joined, 1, o, exported);
		break;
	}
	free(lhs);
}

/* a dropped variable is gone: ifdef, $(flavor), $(origin) and $(value) all read it as not there */
static void
evalundefine(struct EvalCtx *ctx, const struct ExportNode *exp)
{
	size_t i, j;

	for (i = 0; i < exp->names.n; i++) {
		struct StrList names;
		char *s;

		memset(&names, 0, sizeof(names));
		s = expandstr(ctx, exp->names.v[i]);
		splitwords(&names, s, strlen(s));
		if (!names.n) {
			dielikemake(ctx->cur_path, ctx->cur_line, "empty variable name", 0);
			ctx->errors++;
		}
		free(s);
		for (j = 0; j < names.n; j++)
			envdelvar(ctx->env, names.v[j]);
		freestrs(&names);
	}
}

static void
evalexport(struct EvalCtx *ctx, const struct ExportNode *exp)
{
	struct StrList names;
	struct Var *v;
	size_t i, j;

	if (exp->all) {
		size_t j;

		ctx->export_all = exp->exported;
		for (i = 0; i < ctx->env->n; i++) {
			ctx->env->v[i].exported = exp->exported;
			if (exp->exported)
				ctx->env->v[i].unexported = 0;
		}
		for (j = 0; j < ctx->out->nvars; j++)
			ctx->out->vars[j].exported = exp->exported;
		for (j = 0; j < ctx->out->ntvars; j++)
			ctx->out->tvars[j].exported = exp->exported;
		return;
	}
	memset(&names, 0, sizeof(names));
	for (i = 0; i < exp->names.n; i++) {
		char *s;

		s = expandstr(ctx, exp->names.v[i]);
		splitwords(&names, s, strlen(s));
		free(s);
	}
	for (i = 0; i < names.n; i++) {
		if (exp->exported) {
			removeexportname(&ctx->unexports, names.v[i]);
			if (!hasword(&ctx->exports, names.v[i]))
				addstr(&ctx->exports, names.v[i]);
		} else {
			removeexportname(&ctx->exports, names.v[i]);
			if (!hasword(&ctx->unexports, names.v[i]))
				addstr(&ctx->unexports, names.v[i]);
		}
		v = findvar(ctx->env, names.v[i]);
		if (v) {
			v->exported = exp->exported;
			v->unexported = !exp->exported;
		}
	}
	for (j = 0; j < ctx->out->nvars; j++) {
		if (hasword(&ctx->exports, ctx->out->vars[j].lhs))
			ctx->out->vars[j].exported = 1;
		if (hasword(&ctx->unexports, ctx->out->vars[j].lhs))
			ctx->out->vars[j].exported = 0;
	}
	for (j = 0; j < ctx->out->ntvars; j++) {
		if (hasword(&ctx->exports, ctx->out->tvars[j].lhs))
			ctx->out->tvars[j].exported = 1;
		if (hasword(&ctx->unexports, ctx->out->tvars[j].lhs))
			ctx->out->tvars[j].exported = 0;
	}
	freestrs(&names);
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
		/* defined means a value that is not empty, as it stands: nothing is expanded */
		ok = v && v->val && *v->val;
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

/* with .SECONDEXPANSION the words are expanded once here and split only after the second expansion,
 * so a call such as $(info a b) keeps the blank it was written with */
static void
copyjoined(struct StrList *out, const struct StrList *in, struct EvalCtx *ctx)
{
	size_t i;
	char *joined;

	memset(out, 0, sizeof(*out));
	if (!in->n)
		return;
	joined = xstrdup("");
	for (i = 0; i < in->n; i++) {
		char *s, *next;

		s = expandstr(ctx, in->v[i]);
		next = cat3(joined, i ? " " : "", s);
		free(joined);
		free(s);
		joined = next;
	}
	addstr(out, joined);
	free(joined);
}

static void
addrulesetassign(struct AssignNode **vec, size_t *n, const struct Node *src, struct EvalCtx *ctx)
{
	struct AssignNode *dst;

	*vec = xrealloc(*vec, (*n + 1) * sizeof((*vec)[0]));
	dst = &(*vec)[(*n)++];
	memset(dst, 0, sizeof(*dst));
	dst->lhs = xstrdup(src->data.assign.lhs);
	dst->op = src->data.assign.op;
	dst->origin = src->data.assign.origin;
	dst->exported = assignexported(ctx, &src->data.assign);
	dst->tspec = src->data.assign.tspec;
	dst->private = src->data.assign.private;
	if (src->data.assign.op == ASSIGN_DCOLON_EQ ||
	    src->data.assign.op == ASSIGN_COLON_EQ ||
	    src->data.assign.op == ASSIGN_COLON3_EQ) {
		char *rhs;

		rhs = expandstr(ctx, src->data.assign.rhs);
		dst->rhs = escapedollars(rhs);
		free(rhs);
	} else if (src->data.assign.op == ASSIGN_BANG_EQ) {
		dst->rhs = expandstr(ctx, src->data.assign.rhs);
	} else {
		dst->rhs = xstrdup(src->data.assign.rhs);
	}
	copywords(&dst->targets, &src->data.assign.targets, ctx);
}

/* directives are not suffix rules */
static int
isspecialname(const char *s)
{
	static const char *const names[] = {
		".PRECIOUS", ".SECONDARY", ".INTERMEDIATE", ".NOTINTERMEDIATE", ".SECONDEXPANSION",
		".DELETE_ON_ERROR", ".ONESHELL", ".LOW_RESOLUTION_TIME", ".NOTPARALLEL", ".SILENT",
		".IGNORE", ".PHONY", ".SUFFIXES", ".POSIX", ".EXPORT_ALL_VARIABLES", 0
	};
	size_t i;

	for (i = 0; names[i]; i++) {
		if (strcmp(s, names[i]) == 0)
			return 1;
	}
	return 0;
}

static int
issufruletargets(const struct RuleNode *rule)
{
	size_t i;
	char *a, *b;

	if (rule->targets.n == 0)
		return 0;
	for (i = 0; i < rule->targets.n; i++) {
		if (isspecialname(rule->targets.v[i]))
			return 0;
		if (issinglesuf(rule->targets.v[i], &a)) {
			free(a);
			continue;
		}
		if (issuf(0, rule->targets.v[i], &a, &b)) {
			free(a);
			free(b);
			continue;
		}
		return 0;
	}
	return 1;
}

static void
addrulesetrule(struct RuleSet *out, const struct RuleNode *src, struct EvalCtx *ctx, int secondexp)
{
	struct RuleNode *dst;

	out->rules = xrealloc(out->rules, (out->nrules + 1) * sizeof(out->rules[0]));
	dst = &out->rules[out->nrules++];
	memset(dst, 0, sizeof(*dst));
	dst->dcolon = src->dcolon;
	dst->empty = src->empty;
	dst->secondexp = secondexp;
	copywords(&dst->targets, &src->targets, ctx);
	if (src->target_pattern)
		dst->target_pattern = expandstr(ctx, src->target_pattern);
	if (secondexp) {
		copyjoined(&dst->prereqs, &src->prereqs, ctx);
		copyjoined(&dst->order_only, &src->order_only, ctx);
	} else {
		copywords(&dst->prereqs, &src->prereqs, ctx);
		copywords(&dst->order_only, &src->order_only, ctx);
	}
	addrecipes(&dst->recipes, &src->recipes);
}

static int
hasglobmeta(const char *s)
{
	for (; *s; s++) {
		if (*s == '*' || *s == '?' || *s == '[')
			return 1;
	}
	return 0;
}

static int
listmakefile(struct EvalCtx *ctx, const char *path, int plain)
{
	char *line;
	int rc;

	line = cat3(plain ? "MAKEFILE_LIST := " : "MAKEFILE_LIST += ", path, "\n");
	rc = evalsnippet(ctx, "*eval*", line);
	free(line);
	return rc;
}

/* a rule that names the file as a target makes it. the reference make does not remake a phony include
 * or one with a double colon rule, so those are read as they are */
static int
rulemakes(const struct RuleSet *rules, const char *path)
{
	size_t r, k;

	if (hasword(&rules->phony, path))
		return 0;
	for (r = 0; r < rules->nrules; r++) {
		if (rules->rules[r].dcolon)
			continue;
		for (k = 0; k < rules->rules[r].targets.n; k++) {
			if (strcmp(rules->rules[r].targets.v[k], path) == 0)
				return 1;
		}
	}
	return 0;
}

/* a pattern rule with a recipe or prerequisites makes the path it matches, as make's implicit rules do */
static int
patmakes(const struct RuleSet *rules, const char *path)
{
	size_t r, k;

	for (r = 0; r < rules->nrules; r++) {
		const struct RuleNode *rn = &rules->rules[r];
		if (rn->dcolon || (rn->recipes.n == 0 && rn->prereqs.n == 0))
			continue;
		for (k = 0; k < rn->targets.n; k++) {
			if (strchr(rn->targets.v[k], '%') && patmatches(rn->targets.v[k], path))
				return 1;
		}
	}
	return 0;
}

/* a rule of either kind names the path as a target */
static int
targetnamed(const struct RuleSet *rules, const char *path)
{
	size_t r, k;

	for (r = 0; r < rules->nrules; r++) {
		for (k = 0; k < rules->rules[r].targets.n; k++) {
			if (strcmp(rules->rules[r].targets.v[k], path) == 0)
				return 1;
		}
	}
	return 0;
}

/* where an include that is not read is named: the reason is the errno of the check that finds it
 * unreadable, which is made when it is said, so a file that is there but cannot be read says why */
static char *
locmsg(const struct EvalCtx *ctx, const char *path)
{
	int n;
	char *s;

	n = snprintf(0, 0, "%s:%d: %s", ctx->cur_path, ctx->cur_line, path);
	s = xmalloc(n + 1);
	snprintf(s, n + 1, "%s:%d: %s", ctx->cur_path, ctx->cur_line, path);
	return s;
}

/* a required pending entry carries its message after an r, so one with no message, the makefile
 * itself, is still required: an optional entry is the empty string */
static void
addpendingerr(struct StrList *errs, int optional, const char *msg)
{
	char *s;

	s = optional ? xstrdup("") : cat3("r", msg, "");
	addstr(errs, s);
	free(s);
}

/* a missing include may be made by a rule that comes after it, so it is decided once the whole file is
 * read: a file a rule makes is left pending for the runner, any other gets its error here, and a required
 * one stops the makefile as make does, since no rule makes it. returns -1 when one stopped it */
static int
resolveincludes(struct RuleSet *out)
{
	struct StrList keep, keeperr;
	size_t i;
	int rc = 0;
	int makefirst = 0;

	memset(&keep, 0, sizeof(keep));
	memset(&keeperr, 0, sizeof(keeperr));
	for (i = 0; i < out->pending.n; i++) {
		if (rulemakes(out, out->pending.v[i]) || patmakes(out, out->pending.v[i])) {
			if (!hasword(&keep, out->pending.v[i])) {
				addstr(&keep, out->pending.v[i]);
				addstr(&keeperr, out->pendingerr.v[i]);
				if (access(out->pending.v[i], F_OK) != 0)
					makefirst = 1;
			}
		} else if (out->pendingerr.v[i][0] && access(out->pending.v[i], R_OK) != 0) {
			int err = errno;

			/* make remakes the includes before a missing one, in order, and stops at it: when one of
			 * those is still to be made, this one is left to the next pass, which reads the makefile
			 * again and then finds nothing before it to make. an include with a rule that exists is
			 * remade only when out of date, which ninja decides, so it does not hold this one back */
			if (makefirst)
				break;
			fprintf(stderr, "%s: %s\n", out->pendingerr.v[i] + 1, strerror(err));
			/* a double-colon rule names it, but does not remake an include, and make stops without
			 * a second message; only a file no rule names gets the no rule error */
			if (!targetnamed(out, out->pending.v[i])) {
				char *detail = cat3("'", out->pending.v[i], "'");

				dielikemake(0, 0, "No rule to make target", detail);
				free(detail);
			}
			rc = -1;
		}
	}
	freestrs(&out->pending);
	freestrs(&out->pendingerr);
	out->pending = keep;
	out->pendingerr = keeperr;
	return rc;
}

static int
evalinclude(struct EvalCtx *ctx, const struct IncludeNode *inc)
{
	struct StrList paths;
	char *exp;
	size_t i;

	exp = expandstr(ctx, inc->path);
	memset(&paths, 0, sizeof(paths));
	splitwords(&paths, exp, strlen(exp));
	free(exp);
	for (i = 0; i < paths.n; i++) {
		size_t j, nmatch;
		char *single;
		const char *word;
		glob_t g;
		int grc;

		/* the parser read this file in already: only the rules that may make it are left to decide */
		if (inc->inlined) {
			char *m = locmsg(ctx, paths.v[i]);

			addstr(&ctx->out->pending, paths.v[i]);
			addpendingerr(&ctx->out->pendingerr, inc->optional, m);
			free(m);
			continue;
		}

		memset(&g, 0, sizeof(g));
		single = 0;
		word = paths.v[i];
		nmatch = 0;
		grc = 0;
		/* glob in include paths is a gnu extension */
		if (ctx->mode == MODE_GNU && hasglobmeta(word)) {
			grc = glob(word, 0, 0, &g);
			nmatch = (grc == 0 && g.gl_pathc > 0) ? g.gl_pathc : 0;
		} else {
			nmatch = 1;
			single = xstrdup(word);
		}

		if (nmatch == 0) {
			if (!inc->optional)
				fprintf(stderr, "%s:%d: %s: No such file or directory\n",
				        ctx->cur_path, ctx->cur_line, word);
			globfree(&g);
			continue;
		}

		for (j = 0; j < nmatch; j++) {
			char *src;
			const char *path;

			path = single ? single : g.gl_pathv[j];
			src = readfile(path);
			if (!src) {
				char *m = locmsg(ctx, path);

				addstr(&ctx->out->pending, path);
				addpendingerr(&ctx->out->pendingerr, inc->optional, m);
				free(m);
				continue;
			}
			if (listmakefile(ctx, path, 0) < 0 || evalsnippet(ctx, path, src) < 0) {
				free(src);
				if (single)
					free(single);
				globfree(&g);
				freestrs(&paths);
				return -1;
			}
			free(src);
			/* a file a rule makes is remade when it is out of date, as make does before it reads the
			 * goals: it is left pending, and the runner remakes it and reads the file again. the
			 * text of the entry only marks it as required, its message is not printed */
			{
				char *m = locmsg(ctx, path);

				addstr(&ctx->out->pending, path);
				addpendingerr(&ctx->out->pendingerr, inc->optional, m);
				free(m);
			}
		}
		if (single)
			free(single);
		globfree(&g);
	}
	freestrs(&paths);
	return 0;
}

static int
isgnutarget(const char *s)
{
	/*gnu only special targets that we actually handle*/
	static const char *const gnutargets[] = {
		".EXPORT_ALL_VARIABLES",
		0
	};
	size_t i;

	for (i = 0; gnutargets[i]; i++) {
		if (strcmp(s, gnutargets[i]) == 0)
			return 1;
	}
	return 0;
}

static int
evalnodes(const struct NodeList *in, struct RuleSet *out, struct EvalCtx *ctx)
{
	size_t i;
	struct SpecialTargets targets;

	initspecialtargets(&targets);
	targets.secondexp = ctx->secondexp;

	for (i = 0; i < in->n; i++) {
		const struct Node *src;

		src = &in->v[i];
		ctx->cur_line = src->loc.line0;
		switch (src->kind) {
		case NODE_BLANK:
			break;
		case NODE_RAW: {
			char *exp;

			exp = expandstr(ctx, src->data.raw.text);
			free(exp);
			break;
		}
		case NODE_COMMENT:
			break;
		case NODE_VPATH: {
			char *exp;

			exp = expandstr(ctx, src->data.raw.text);
			addstr(&out->vpaths, exp);
			free(exp);
			break;
		}
		case NODE_INCLUDE:
			if (evalinclude(ctx, &src->data.include) < 0)
				return -1;
			break;
		case NODE_COND:
			if (ctx->mode != MODE_GNU) {
				dielikemake(ctx->cur_path, ctx->cur_line, "conditionals are only valid in GNU", 0);
				ctx->errors++;
				break;
			}
			if (testcond(ctx, &src->data.cond)) {
				if (evalnodes(&src->data.cond.thenpart, out, ctx) < 0)
					return -1;
			} else {
				if (evalnodes(&src->data.cond.elsepart, out, ctx) < 0)
					return -1;
			}
			continue;
		case NODE_ASSIGN:
			if (ctx->mode != MODE_GNU && src->data.assign.define_block) {
				dielikemake(ctx->cur_path, ctx->cur_line, "'define'/'endef' are only valid in GNU", 0);
				ctx->errors++;
				break;
			}
			if (ctx->mode != MODE_GNU && src->data.assign.exported != 0) {
				dielikemake(ctx->cur_path, ctx->cur_line, "'export'/'unexport' are only valid in GNU", 0);
				ctx->errors++;
				break;
			}
			updatespecialassign(&targets, src->data.assign.lhs, src->data.assign.rhs);
			if (src->data.assign.tspec) {
				addrulesetassign(&out->tvars, &out->ntvars, src, ctx);
			} else {
				addrulesetassign(&out->vars, &out->nvars, src, ctx);
				evalassign(ctx, &src->data.assign);
			}
			break;
		case NODE_EXPORT:
			if (ctx->mode != MODE_GNU) {
				dielikemake(ctx->cur_path, ctx->cur_line, "'export'/'unexport' are only valid in GNU", 0);
				ctx->errors++;
				break;
			}
			if (src->data.export.undefine)
				evalundefine(ctx, &src->data.export);
			else
				evalexport(ctx, &src->data.export);
			break;
		case NODE_RULE: {
			struct StrList exptargets;
			struct RuleNode tmprule;

			/* expand targets before special target checks so that some pattern like
			 * "$X.POSIX:" with X undefined correctly resolves to just ".POSIX:" and
			 * set targets.posix before suffix rule prereq warnings fire
			 * (this is for gnu/features/suffixrules/t009). */
			memset(&exptargets, 0, sizeof(exptargets));
			copywords(&exptargets, &src->data.rule.targets, ctx);
			tmprule = src->data.rule;
			tmprule.targets = exptargets;
			if (ctx->mode != MODE_GNU && tmprule.dcolon) {
				dielikemake(ctx->cur_path, ctx->cur_line,
				            "double-colon rules are only valid in GNU", 0);
				ctx->errors++;
				freestrs(&exptargets);
				break;
			}
			/* ignore gnu only targets if not in gnu mode */
			if (ctx->mode != MODE_GNU &&
			    tmprule.targets.n == 1 &&
			    isgnutarget(tmprule.targets.v[0])) {
				freestrs(&exptargets);
				break;
			}
			if (tmprule.targets.n == 1 &&
			    strcmp(tmprule.targets.v[0], ".EXPORT_ALL_VARIABLES") == 0) {
				ctx->export_all = 1;
				freestrs(&exptargets);
				break;
			}
			if (tmprule.targets.n == 1 &&
			    strcmp(tmprule.targets.v[0], ".DEFAULT") == 0) {
				freerecipes(&out->defaultrule);
				addrecipes(&out->defaultrule, &src->data.rule.recipes);
				freestrs(&exptargets);
				break;
			}
			if (handlespecialrule(&targets, &tmprule)) {
				ctx->secondexp = targets.secondexp;
				freestrs(&exptargets);
				break;
			}
			if (!targets.posix &&
			    src->data.rule.prereqs.n > 0 &&
			    !issufrule(&tmprule) &&
			    issufruletargets(&tmprule))
				warnlikemake(ctx->cur_path, ctx->cur_line,
				             "ignoring prerequisites on suffix rule definition");
			freestrs(&exptargets);
			addrulesetrule(out, &src->data.rule, ctx, ctx->secondexp);
			break;
		}
		}
	}
	if (out)
		addwords(&out->phony, &targets.phony);
	if (out)
		out->export_all = ctx->export_all || targets.export_all;
	if (out && targets.secondary)
		out->secondary = 1;
	if (out && targets.oneshell)
		out->oneshell = 1;
	if (out && targets.silent)
		out->silent = 1;
	if (out)
		addwords(&out->silenttargets, &targets.silenttargets);
	freestrs(&targets.silenttargets);
	if (out)
		out->posix = targets.posix;
	freestrs(&targets.phony);
	return 0;
}

int
evalsnippet(struct EvalCtx *ctx, const char *path, const char *src)
{
	struct Ast ast;
	struct RuleSet scratch;
	const char *saved_path;
	struct RuleSet *saved_out;
	int rc;

	if (parse(path, src, &ast, ctx->mode, ctx->incdirs) < 0)
		return -1;
	/* recipe and graph expansion contexts do have an env but no mutable
	 * ruleset because the graph has already been constructed by then.
	 * give late evals a termporary ruleset for any new statements produced but 
	 * still apply assignments immediately */
	saved_out = ctx->out;
	if (!ctx->out) {
		memset(&scratch, 0, sizeof(scratch));
		scratch.export_all = ctx->export_all;
		ctx->out = &scratch;
	}
	saved_path = ctx->cur_path;
	ctx->cur_path = path;
	rc = evalnodes((const struct NodeList *)&ast, ctx->out, ctx);
	ctx->cur_path = saved_path;
	if (!saved_out) {
		freeruleset(&scratch);
		ctx->out = 0;
	}
	freeast(&ast);
	return rc;
}

int
eval(const char *path, const struct Ast *ast, const struct Ast *pre, int envoverride, int nobuiltinrules, int nobuiltinvars, enum ShinMode mode, const struct StrList *incdirs, struct RuleSet *out)
{
	struct Env env;
	struct EvalCtx ctx;
	int rc;

	memset(out, 0, sizeof(*out));
	out->envoverride = envoverride;
	out->nobuiltinrules = nobuiltinrules;
	out->nobuiltinvars = nobuiltinvars;
	memset(&env, 0, sizeof(env));
	memset(&ctx, 0, sizeof(ctx));
	seedenv(&env, 0, out->envoverride, out->nobuiltinvars, mode);
	ctx.env = &env;
	ctx.out = out;
	ctx.cur_path = path;
	ctx.mode = mode;
	ctx.incdirs = incdirs;
	if (pre) {
		rc = evalnodes((const struct NodeList *)pre, out, &ctx);
		if (rc < 0) {
			freeenv(&env);
			return rc;
		}
	}
	if (listmakefile(&ctx, path, 1) < 0) {
		freeenv(&env);
		return -1;
	}
	rc = evalnodes((const struct NodeList *)ast, out, &ctx);
	if (resolveincludes(out) < 0 && rc == 0)
		rc = -1;
	/* a makefile a rule makes is remade and read again before the goals run, as make does */
	if (rc == 0 && rulemakes(out, path)) {
		addstr(&out->pending, path);
		addpendingerr(&out->pendingerr, 0, "");
	}
	freeenv(&env);
	freestrs(&ctx.exports);
	out->unexports = ctx.unexports;
	memset(&ctx.unexports, 0, sizeof(ctx.unexports));
	if (rc == 0 && ctx.errors)
		return -1;
	return rc;
}

static void
freeassigns(struct AssignNode *v, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		free(v[i].lhs);
		free(v[i].rhs);
		freestrs(&v[i].targets);
	}
	free(v);
}

static void
freerules(struct RuleNode *v, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		freestrs(&v[i].targets);
		free(v[i].target_pattern);
		freestrs(&v[i].prereqs);
		freestrs(&v[i].order_only);
		freerecipes(&v[i].recipes);
	}
	free(v);
}

void
freeruleset(struct RuleSet *ruleset)
{
	if (!ruleset)
		return;
	freeassigns(ruleset->vars, ruleset->nvars);
	freeassigns(ruleset->tvars, ruleset->ntvars);
	freerules(ruleset->rules, ruleset->nrules);
	freerecipes(&ruleset->defaultrule);
	freestrs(&ruleset->phony);
	freestrs(&ruleset->vpaths);
	freestrs(&ruleset->unexports);
	freestrs(&ruleset->silenttargets);
	freestrs(&ruleset->pending);
	freestrs(&ruleset->pendingerr);
	memset(ruleset, 0, sizeof(*ruleset));
}

/*
 * strings in ast nodes are arena-owned, only free the v arrays and
 * the submake strings (xmalloc'd separately by parsesubmake)
 */
static void
freenodes(struct NodeList *list)
{
	size_t i, j;

	for (i = 0; i < list->n; i++) {
		switch (list->v[i].kind) {
		case NODE_COMMENT:
		case NODE_RAW:
		case NODE_VPATH:
		case NODE_INCLUDE:
			break;
		case NODE_EXPORT:
			free(list->v[i].data.export.names.v);
			break;
		case NODE_ASSIGN:
			free(list->v[i].data.assign.targets.v);
			break;
		case NODE_RULE:
			free(list->v[i].data.rule.targets.v);
			free(list->v[i].data.rule.prereqs.v);
			free(list->v[i].data.rule.order_only.v);
			for (j = 0; j < list->v[i].data.rule.recipes.n; j++)
				freesubmake(&list->v[i].data.rule.recipes.v[j].sm);
			free(list->v[i].data.rule.recipes.v);
			break;
		case NODE_COND:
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
	list->cap = 0;
}

void
freeast(struct Ast *ast)
{
	freenodes((struct NodeList *)ast);
	arena_free(&ast->arena);
}
