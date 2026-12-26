#include "shinobi.h"
#include "internal.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
 * parse owns the first bit of the pipeline:
 *   preproc reads file, joins \ newlines, strips comments,
 *   and resolves includes, passes that to buildast.
 *   buildast parses that gnu make syntax into nodes.
 *
 * this is only abt syntax. we dont eval variables or
 * execute conditional branches.
 */

struct AssignScan {
	size_t pos;
	size_t len;
	enum AssignOp op;
	int ok;
};

struct Inc {
	char **v;
	size_t n;
};

static int parseerrs;
static int deadlikemake;
static struct Arena *g_ast_arena;

static int preprocfile(const char *path, const char *src_override, struct Pre *pre, struct Inc *inc,
                       enum ShinMode mode);
static int preprocfile0(const char *path, const char *src_override, struct Pre *pre, struct Inc *inc,
                        struct SpecialTargets *targets, enum ShinMode mode, const char *shown);
static int preprocinclude(const char *dir, const char *incarg, struct Pre *pre, struct Inc *inc,
                          struct SpecialTargets *targets, enum ShinMode mode, char **used);

static char *
astdup(const char *s, size_t n)
{
	return arena_strndup(g_ast_arena, s, n);
}

static char *
atrimdup(const char *s, size_t n)
{
	size_t i, j;

	for (i = 0; i < n && isspace((unsigned char)s[i]); i++)
		;
	for (j = n; j > i && isspace((unsigned char)s[j - 1]); j--)
		;
	return astdup(s + i, j - i);
}

/* a value keeps its trailing blanks, as make does: AR = ar rc  leaves the blank before the target */
static char *
aleftdup(const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n && isspace((unsigned char)s[i]); i++)
		;
	return astdup(s + i, n - i);
}

static void
astsplitwords(struct StrList *out, const char *s, size_t n);

static void
addrecipe_ast(struct RecipeList *dest, const char *raw, const char *path, int line);

static int
skipref(const char *s, size_t n, size_t *i);

static void
addwords_ast(struct StrList *dest, const struct StrList *src)
{
	size_t i;

	if (dest->n + src->n > dest->cap) {
		dest->cap = dest->n + src->n;
		dest->v = xrealloc(dest->v, dest->cap * sizeof(dest->v[0]));
	}
	for (i = 0; i < src->n; i++)
		dest->v[dest->n++] = src->v[i];
}

static void
parseerr(const struct PreLine *line, const char *msg, const char *detail)
{
	dielikemake(line->path, line->line0, msg, detail);
	deadlikemake = 1;
	parseerrs++;
}


static const char *const unsupported_kws[] = {
    "private", "load", 0};

static char *
trimdup(const char *s, size_t n)
{
	size_t i, j;

	for (i = 0; i < n && isspace((unsigned char)s[i]); i++)
		;
	for (j = n; j > i && isspace((unsigned char)s[j - 1]); j--)
		;
	return xstrndup(s + i, j - i);
}

static int
haskw(const char *s, const char *kw)
{
	size_t n;

	n = strlen(kw);
	if (strncmp(s, kw, n) != 0)
		return 0;
	return s[n] == 0 || isspace((unsigned char)s[n]);
}

/* a keyword followed by an assignment operator names a variable, as make reads
 * "undefine = x" and "export = x". the keyword has kwlen characters. */
static int
kwassign(const char *s, size_t kwlen)
{
	const char *p;

	p = s + kwlen;
	while (*p == ' ' || *p == '\t')
		p++;
	while (*p && strchr(":?+!", *p))
		p++;
	return *p == '=';
}

static int
hasws(const char *s)
{
	size_t i, n;

	n = strlen(s);
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && skipref(s, n, &i)) {
			i--;
			continue;
		}
		if (isspace((unsigned char)s[i]))
			return 1;
	}
	return 0;
}

static int
hascont(const char *s, size_t n)
{
	size_t i, count;

	if (!n)
		return 0;
	for (i = n; i > 0 && (s[i - 1] == '\n' || s[i - 1] == '\r'); i--)
		;
	if (!i)
		return 0;
	count = 0;
	while (i > 0 && s[i - 1] == '\\') {
		count++;
		i--;
	}
	return (count & 1) != 0;
}

static int
iscommentline(const char *s, size_t n)
{
	size_t i;

	for (i = 0; i < n && isspace((unsigned char)s[i]); i++)
		;
	return i < n && s[i] == '#';
}

/* returns the index just past the bracket that closes the one before j. */
static size_t
scanclose(const char *s, size_t n, size_t j, char close)
{
	char open;

	open = close == ')' ? '(' : '{';
	while (j < n) {
		if (s[j] == '$' && j + 1 < n) {
			if (s[j + 1] == '(' || s[j + 1] == '{')
				j = scanclose(s, n, j + 2, s[j + 1] == '(' ? ')' : '}');
			else
				j += 2;
			continue;
		}
		if (s[j] == close)
			return j + 1;
		if (s[j] == open)
			j = scanclose(s, n, j + 1, close);
		else
			j++;
	}
	return n;
}

static int
skipref(const char *s, size_t n, size_t *i)
{
	size_t j;

	j = *i;
	if (j + 1 >= n || s[j] != '$')
		return 0;
	/* $$( is $( once the first expansion has run, so it is a call for the second one */
	if (s[j + 1] == '$' && j + 2 < n && (s[j + 2] == '(' || s[j + 2] == '{')) {
		*i = scanclose(s, n, j + 3, s[j + 2] == '(' ? ')' : '}');
		return 1;
	}
	if (s[j + 1] == '(' || s[j + 1] == '{')
		*i = scanclose(s, n, j + 2, s[j + 1] == '(' ? ')' : '}');
	else
		*i = j + 2;
	return 1;
}

static void
stripcomment(char *s)
{
	size_t i, n, first;
	int colon = 0, assign = 0;

	n = strlen(s);
	for (first = 0; first < n && isspace((unsigned char)s[first]); first++)
		;
	if (first < n && s[first] == '#')
		return;
	for (i = 0; i < n; i++) {
		if (s[i] == '$' && skipref(s, n, &i)) {
			i--;
			continue;
		}
		if (s[i] == ':')
			colon = 1;
		else if (s[i] == '=')
			assign = 1;
		else if (s[i] == ';' && colon && !assign)
			/* the rest of a rule line is its recipe, where a # belongs to the shell */
			return;
		if (s[i] == '#') {
			size_t slashes = 0, drop, cut;

			while (slashes < i && s[i - slashes - 1] == '\\')
				slashes++;
			/* backslashes before a # quote each other in pairs, and an odd one quotes the # */
			drop = slashes - slashes / 2;
			memmove(s + i - drop, s + i, n - i + 1);
			i -= drop;
			n -= drop;
			if (slashes % 2)
				continue;
			s[i] = 0;
			/* the blanks before a comment are part of a value */
			cut = strlen(s);
			while (!assign && cut > 0 && isspace((unsigned char)s[cut - 1]))
				cut--;
			s[cut] = 0;
			return;
		}
	}
}

static struct AssignScan
findassign(const char *s, size_t n, size_t start)
{
	size_t i;
	struct AssignScan out;

	memset(&out, 0, sizeof(out));
	for (i = start; i < n; i++) {
		if (s[i] == '$' && skipref(s, n, &i)) {
			i--;
			continue;
		}
		if (i + 3 < n && s[i] == ':' && s[i + 1] == ':' && s[i + 2] == ':' && s[i + 3] == '=') {
			out.pos = i;
			out.len = 4;
			out.op = ASSIGN_COLON3_EQ;
			out.ok = 1;
			return out;
		}
		if (i + 2 < n && s[i] == ':' && s[i + 1] == ':' && s[i + 2] == '=') {
			out.pos = i;
			out.len = 3;
			out.op = ASSIGN_DCOLON_EQ;
			out.ok = 1;
			return out;
		}
		if (i + 1 < n && s[i] == '+' && s[i + 1] == '=') {
			out.pos = i;
			out.len = 2;
			out.op = ASSIGN_PLUS_EQ;
			out.ok = 1;
			return out;
		}
		if (i + 1 < n && s[i] == ':' && s[i + 1] == '=') {
			out.pos = i;
			out.len = 2;
			out.op = ASSIGN_COLON_EQ;
			out.ok = 1;
			return out;
		}
		if (i + 1 < n && s[i] == '?' && s[i + 1] == '=') {
			out.pos = i;
			out.len = 2;
			out.op = ASSIGN_QMARK_EQ;
			out.ok = 1;
			return out;
		}
		if (i + 1 < n && s[i] == '!' && s[i + 1] == '=') {
			out.pos = i;
			out.len = 2;
			out.op = ASSIGN_BANG_EQ;
			out.ok = 1;
			return out;
		}
		if (s[i] == '=') {
			out.pos = i;
			out.len = 1;
			out.op = ASSIGN_EQ;
			out.ok = 1;
			return out;
		}
	}
	return out;
}

static ptrdiff_t
findtop(const char *s, size_t n, char want)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (s[i] == '$' && skipref(s, n, &i)) {
			i--;
			continue;
		}
		/* $$| is the automatic variable $| once $$ is expanded, not an order-only bar */
		if (s[i] == want && !(want == '|' && i > 0 && s[i - 1] == '$'))
			return (ptrdiff_t)i;
	}
	return -1;
}

void
splitwords(struct StrList *out, const char *s, size_t n)
{
	size_t i, j, start;

	for (i = 0; i < n;) {
		while (i < n && isspace((unsigned char)s[i]))
			i++;
		if (i >= n)
			break;
		start = i;
		j = i;
		while (j < n) {
			if (s[j] == '$' && skipref(s, n, &j))
				continue;
			if (isspace((unsigned char)s[j]))
				break;
			j++;
		}
		if (out->n >= out->cap) {
			out->cap = out->cap ? out->cap * 2 : 4;
			out->v = xrealloc(out->v, out->cap * sizeof(out->v[0]));
		}
		out->v[out->n++] = xstrndup(s + start, j - start);
		i = j;
	}
}

/* a $$ before the operator is the escape that a second expansion reads, so the line is a rule;
 * a single $ is a variable name, as in VAR$(FOO)=ok */
static int
hasdoubledollar(const char *s, size_t n)
{
	size_t i;

	for (i = 0; i + 1 < n; i++)
		if (s[i] == '$' && s[i + 1] == '$')
			return 1;
	return 0;
}

static void
astsplitwords(struct StrList *out, const char *s, size_t n)
{
	size_t i, j, start;

	for (i = 0; i < n;) {
		while (i < n && isspace((unsigned char)s[i]))
			i++;
		if (i >= n)
			break;
		start = i;
		j = i;
		while (j < n) {
			if (s[j] == '$' && skipref(s, n, &j))
				continue;
			if (isspace((unsigned char)s[j]))
				break;
			j++;
		}
		if (out->n >= out->cap) {
			out->cap = out->cap ? out->cap * 2 : 4;
			out->v = xrealloc(out->v, out->cap * sizeof(out->v[0]));
		}
		out->v[out->n++] = astdup(s + start, j - start);
		i = j;
	}
}

static void
addrecipe_ast(struct RecipeList *dest, const char *raw, const char *path, int line)
{
	struct Recipe *r;
	const char *s;
	char *where;
	size_t n;

	s = raw;
	while (*s == ' ' || *s == '\t')
		s++;
	if (dest->n >= dest->cap) {
		dest->cap = dest->cap ? dest->cap * 2 : 4;
		dest->v = xrealloc(dest->v, dest->cap * sizeof(dest->v[0]));
	}
	r = &dest->v[dest->n++];
	memset(r, 0, sizeof(*r));
	takerecipeprefix(r, raw, &s);
	n = strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		n--;
	r->body = astdup(s, n);
	r->submake = parsesubmake(&r->sm, r->body);
	n = strlen(path) + 32;
	where = xmalloc(n);
	snprintf(where, n, "%s:%d", path, line);
	r->where = astdup(where, strlen(where));
	free(where);
}

/* how many variable references are open at the end of s, so a backslash newline inside one is a space
 * and not a line of the recipe */
static int
refdepth(const char *s, size_t n)
{
	size_t i;
	int depth = 0;

	for (i = 0; i < n; i++) {
		if (s[i] == '$' && i + 1 < n && s[i + 1] == '$') {
			i++;
		} else if (s[i] == '$' && i + 1 < n && (s[i + 1] == '(' || s[i + 1] == '{')) {
			depth++;
			i++;
		} else if (depth > 0 && (s[i] == ')' || s[i] == '}')) {
			depth--;
		}
	}
	return depth;
}

static int
readline(const char **src, int *lineno, struct PreLine *line, char recipeprefix, int rawlines)
{
	const char *p, *start;
	size_t cap, len, chunk;
	char *buf;
	int line0, line1;
	int comment_cont;
	int first;

	p = *src;
	if (!*p)
		return 0;

	buf = 0;
	cap = 0;
	len = 0;
	line0 = *lineno;
	line1 = *lineno;
	comment_cont = 0;
	first = 1;
	line->isrecipe = 0;
	line->recipeprefix = 0;

	for (;;) {
		start = p;
		while (*p && *p != '\n')
			p++;
		chunk = (size_t)(p - start);
		if (*p == '\n')
			p++;

		if (first && chunk > 0 && start[0] == recipeprefix) {
			line->isrecipe = 1;
			line->recipeprefix = recipeprefix;
		}
		/* a line that starts as a comment stays a comment across
		   backslash line joins. this is a hack that bearssl uses
		   to hide microsoft nmake directives, so nmake sees them
		   and unix make doesn't, this is used to get nmake and make
		   to include different files depending on what is used. */
		if (first && !line->isrecipe && iscommentline(start, chunk))
			comment_cont = 1;

		if (!(comment_cont && !first)) {
			/* room for the chunk, the newline a recipe keeps after it, and the nul after that */
			if (len + chunk + 2 > cap) {
				cap = (len + chunk + 2) * 2;
				buf = xrealloc(buf, cap);
			}
			memcpy(buf + len, start, chunk);
			len += chunk;
			buf[len] = 0;
		}

		/* the lines of a define stay apart, parsedefine folds them into the value */
		if (rawlines || !(comment_cont ? hascont(start, chunk) : hascont(buf, len)))
			break;
		/* a recipe keeps its backslash and newline, the shell reads them, and drops only the tab that
		 * starts the next line */
		if (line->isrecipe && !comment_cont && refdepth(buf, len) == 0) {
			buf[len++] = '\n';
			buf[len] = 0;
			if (*p == recipeprefix)
				p++;
		} else {
			if (!comment_cont) {
				len--;
				buf[len++] = ' ';
			}
			while (*p == ' ' || *p == '\t')
				p++;
		}
		line1++;
		first = 0;
		if (!*p)
			break;
	}

	*lineno = line1 + 1;
	*src = p;
	line->text = buf ? buf : xstrndup("", 0);
	line->line0 = line0;
	line->line1 = line1;
	return 1;
}

static void
popinc(struct Inc *inc)
{
	if (!inc->n)
		return;
	free(inc->v[inc->n - 1]);
	inc->n--;
}

static int
hasinc(struct Inc *inc, const char *path)
{
	size_t i;

	for (i = 0; i < inc->n; i++) {
		if (strcmp(inc->v[i], path) == 0)
			return 1;
	}
	return 0;
}

static int
isplainpath(const char *s)
{
	size_t i;

	if (!*s)
		return 0;
	for (i = 0; s[i]; i++) {
		if (isspace((unsigned char)s[i]) || s[i] == '$')
			return 0;
	}
	return 1;
}

static char *
dirpart(const char *path)
{
	const char *slash;

	slash = strrchr(path, '/');
	if (!slash)
		return xstrdup(".");
	return xstrndup(path, (size_t)(slash - path));
}

/* the file an include names, as make looks for it: as named, in the directory of the including
 * file, then in each -I directory. a file that is there is taken even when it cannot be read, so the
 * read error is the one that is said. 0 when none of the places has it. */
static char *
findinclude(const char *dir, const char *incarg, const struct StrList *incdirs)
{
	char *full;
	size_t i;

	if (access(incarg, F_OK) == 0)
		return xstrdup(incarg);
	if (strcmp(dir, ".") != 0) {
		full = joinpath(dir, incarg);
		if (access(full, F_OK) == 0)
			return full;
		free(full);
	}
	for (i = 0; incdirs && i < incdirs->n; i++) {
		full = joinpath(incdirs->v[i], incarg);
		if (access(full, F_OK) == 0)
			return full;
		free(full);
	}
	return 0;
}

static int
preprocinclude(const char *dir, const char *incarg, struct Pre *pre, struct Inc *inc,
               struct SpecialTargets *targets, enum ShinMode mode, char **used)
{
	int rc;

	*used = findinclude(dir, incarg, pre->incdirs);
	if (!*used)
		return -1;
	rc = preprocfile0(*used, 0, pre, inc, targets, mode, incarg);
	if (rc != 0) {
		free(*used);
		*used = 0;
	}
	return rc;
}

static int
preprocfile0(const char *path, const char *src_override, struct Pre *pre, struct Inc *inc,
             struct SpecialTargets *targets, enum ShinMode mode, const char *shown)
{
	char *src, *dir;
	const char *p;
	int lineno, defdepth;
	struct PreLine line;

	if (hasinc(inc, path)) {
		dielikemake(shown, 0, "include cycle", shown);
		return -1;
	}
	if (src_override) {
		src = xstrdup(src_override);
	} else {
		src = readfile(path);
		if (!src)
			return -1;
	}
	inc->v = xrealloc(inc->v, (inc->n + 1) * sizeof(inc->v[0]));
	inc->v[inc->n++] = xstrdup(path);
	dir = dirpart(path);
	p = src;
	lineno = 1;
	defdepth = 0;
	/* main file is added in eval, it would come before .POSIX */
	if (inc->n > 1) {
		memset(&line, 0, sizeof(line));
		line.path = xstrdup(shown);
		line.text = cat3("MAKEFILE_LIST += ", path, "");
		pre->v = xrealloc(pre->v, (pre->n + 1) * sizeof(pre->v[0]));
		pre->v[pre->n++] = line;
	}
	while (readline(&p, &lineno, &line, targets->recipeprefix, defdepth > 0)) {
		line.path = xstrdup(shown);
		if (!line.isrecipe) {
			char *trim, *incarg;
			int opt;

			/* the body of a define is text, so a # in it is not a comment */
			if (defdepth == 0)
				stripcomment(line.text);
			trim = trimdup(line.text, strlen(line.text));
			if (haskw(trim, "define")) {
				defdepth++;
			} else if (haskw(trim, "endef") && defdepth > 0) {
				defdepth--;
			}
				if (haskw(trim, "include") || haskw(trim, "-include") || haskw(trim, "sinclude")) {
					int rc;
					size_t kwlen;

					opt = haskw(trim, "-include") || haskw(trim, "sinclude");
					if (mode == MODE_POSIX_2008 && opt) {
						dielikemake(shown, line.line0,
						            "optional includes are not valid in POSIX 2008", 0);
						free(trim);
						free(line.path);
						free(line.text);
						free(dir);
						free(src);
						popinc(inc);
						return -2;
					}
					if (mode == MODE_POSIX_2024 && haskw(trim, "sinclude")) {
						dielikemake(shown, line.line0,
						            "'sinclude' is not valid in POSIX 2024; use '-include'", 0);
						free(trim);
						free(line.path);
						free(line.text);
						free(dir);
						free(src);
						popinc(inc);
						return -2;
					}
					kwlen = (haskw(trim, "-include") || haskw(trim, "sinclude")) ? 8 : 7;
				incarg = trimdup(trim + kwlen, strlen(trim + kwlen));
				if (isplainpath(incarg)) {
					char *used = 0;

					rc = preprocinclude(dir, incarg, pre, inc, targets, mode, &used);
					if (rc == 0) {
						struct PreLine mark;
						int opt = haskw(trim, "-include") || haskw(trim, "sinclude");

						/* the text is read in above, but a rule may make the file, so the
						 * evaluator still sees the include, marked as read: it is then remade */
						memset(&mark, 0, sizeof(mark));
						mark.path = xstrdup(line.path);
						mark.line0 = line.line0;
						mark.line1 = line.line1;
						mark.text = cat3(opt ? "-include " : "include ", used, "");
						mark.inlined = 1;
						pre->v = xrealloc(pre->v, (pre->n + 1) * sizeof(pre->v[0]));
						pre->v[pre->n++] = mark;
						free(used);
						free(incarg);
						free(line.path);
						free(line.text);
						continue;
					}
					/* an unresolved include stays in the stream: eval time handling
					 * remakes it from a rule, or reports it when it is required */
				}
				free(incarg);
			}
			{
				size_t n;
				ptrdiff_t colon;
				struct AssignScan as;

				n = strlen(trim);
				colon = findtop(trim, n, ':');
				as = findassign(trim, n, 0);
				if (as.ok && (colon < 0 || as.pos <= (size_t)colon)) {
					char *lhs, *rhs;

					lhs = trimdup(trim, as.pos);
					rhs = trimdup(trim + as.pos + as.len, n - as.pos - as.len);
					updatespecialassign(targets, lhs, rhs);
					free(lhs);
					free(rhs);
				}
			}
			free(trim);
		}
		pre->v = xrealloc(pre->v, (pre->n + 1) * sizeof(pre->v[0]));
		pre->v[pre->n++] = line;
	}
	free(dir);
	free(src);
	popinc(inc);
	return 0;
}

static int
preprocfile(const char *path, const char *src_override, struct Pre *pre, struct Inc *inc,
            enum ShinMode mode)
{
	struct SpecialTargets targets;

	initspecialtargets(&targets);
	return preprocfile0(path, src_override, pre, inc, &targets, mode, path);
}

void
freepre(struct Pre *pre)
{
	size_t i;

	for (i = 0; i < pre->n; i++)
		free(pre->v[i].path);
	for (i = 0; i < pre->n; i++)
		free(pre->v[i].text);
	free(pre->v);
	pre->v = 0;
	pre->n = 0;
}

static struct Node
parseinclude(const struct PreLine *line, const char *s, enum ShinMode mode)
{
	struct Node state;
	size_t off;
	size_t i, nwords;
	const char *p;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_INCLUDE;
	state.data.include.inlined = line->inlined;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;

	if (haskw(s, "-include")) {
		state.data.include.optional = 1;
		off = strlen("-include");
	} else if (haskw(s, "sinclude")) {
		state.data.include.optional = 1;
		state.data.include.sinclude = 1;
		off = strlen("sinclude");
	} else {
		off = strlen("include");
	}
	state.data.include.path = atrimdup(s + off, strlen(s + off));
	if (mode == MODE_POSIX_2008) {
		p = state.data.include.path;
		nwords = 0;
		for (i = 0; p[i];) {
			while (p[i] && isspace((unsigned char)p[i]))
				i++;
			if (!p[i])
				break;
			nwords++;
			while (p[i] && !isspace((unsigned char)p[i]))
				i++;
		}
		if (nwords != 1) {
			memset(&state, 0, sizeof(state));
			state.kind = NODE_BLANK;
			state.loc.line0 = line->line0;
			state.loc.line1 = line->line1;
			parseerr(line, "include in POSIX 2008 must specify exactly one file", 0);
			return state;
		}
	}
	return state;
}

static struct Node
parsecond(const struct PreLine *line, const char *s)
{
	struct Node state;
	const char *p;
	size_t n, mid;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_COND;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;
	state.data.cond.raw = astdup(s, strlen(s));

	if (haskw(s, "ifeq")) {
		state.data.cond.kind = COND_IFEQ;
		p = s + 4;
	} else if (haskw(s, "ifneq")) {
		state.data.cond.kind = COND_IFNEQ;
		p = s + 5;
	} else if (haskw(s, "ifdef")) {
		state.data.cond.kind = COND_IFDEF;
		p = s + 5;
	} else if (haskw(s, "ifndef")) {
		state.data.cond.kind = COND_IFNDEF;
		p = s + 6;
	} else {
		state.data.cond.kind = COND_ENDIF;
		return state;
	}

	while (*p && isspace((unsigned char)*p))
		p++;
	n = strlen(p);
	if (!n) {
		state.data.cond.arg1 = astdup("", 0);
		state.data.cond.arg2 = astdup("", 0);
		return state;
	}
	if (state.data.cond.kind == COND_IFDEF || state.data.cond.kind == COND_IFNDEF) {
		state.data.cond.arg1 = astdup(p, n);
		state.data.cond.arg2 = astdup("", 0);
		return state;
	}
	if (p[0] == '(' && p[n - 1] == ')') {
		mid = (size_t)(findtop(p + 1, n - 2, ','));
		if (mid != (size_t)-1) {
			state.data.cond.arg1 = atrimdup(p + 1, mid);
			state.data.cond.arg2 = atrimdup(p + 2 + mid, n - 3 - mid);
		} else {
			parseerr(line, "malformed ifeq/ifneq arguments", p);
			state.data.cond.arg1 = astdup("", 0);
			state.data.cond.arg2 = astdup("", 0);
		}
	} else if (p[0] == '"' || p[0] == '\'') {
		size_t e1, s2, e2;
		char q1 = p[0], q2;
		e1 = 1;
		while (e1 < n && p[e1] != q1)
			e1++;
		if (e1 >= n) {
			parseerr(line, "malformed ifeq/ifneq arguments", p);
			state.data.cond.arg1 = astdup("", 0);
			state.data.cond.arg2 = astdup("", 0);
			return state;
		}
		s2 = e1 + 1;
		while (s2 < n && isspace((unsigned char)p[s2]))
			s2++;
		if (s2 >= n || (p[s2] != '"' && p[s2] != '\'')) {
			parseerr(line, "malformed ifeq/ifneq arguments", p);
			state.data.cond.arg1 = astdup("", 0);
			state.data.cond.arg2 = astdup("", 0);
			return state;
		}
		q2 = p[s2];
		e2 = s2 + 1;
		while (e2 < n && p[e2] != q2)
			e2++;
		if (e2 >= n || e2 != n - 1) {
			parseerr(line, "malformed ifeq/ifneq arguments", p);
			state.data.cond.arg1 = astdup("", 0);
			state.data.cond.arg2 = astdup("", 0);
			return state;
		}
		state.data.cond.arg1 = astdup(p + 1, e1 - 1);
		state.data.cond.arg2 = astdup(p + s2 + 1, e2 - s2 - 1);
	} else {
		parseerr(line, "malformed ifeq/ifneq arguments", p);
		state.data.cond.arg1 = astdup("", 0);
		state.data.cond.arg2 = astdup("", 0);
	}
	return state;
}

static struct Node
parseassign(const struct PreLine *line, const char *s, size_t n, size_t base, struct AssignScan as, int tspec, size_t tend)
{
	struct Node state;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_ASSIGN;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;
	state.data.assign.op = as.op;
	state.data.assign.exported = 0;
	state.data.assign.tspec = tspec;
	state.data.assign.lhs = atrimdup(s + base, as.pos - base);
	state.data.assign.rhs = aleftdup(s + as.pos + as.len, n - as.pos - as.len);
	if (tspec)
		astsplitwords(&state.data.assign.targets, s, tend);
	return state;
}

static struct Node
parserule(const struct PreLine *line, const char *s, size_t n, size_t colon, int dcolon, enum ShinMode mode)
{
	struct Node state;
	const char *rhs;
	size_t off;
	size_t rhsn, split, semi;
	ptrdiff_t patcolon;
	char *recipe;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_RULE;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;
	state.data.rule.dcolon = dcolon;

	off = dcolon ? 2 : 1;
	rhs = s + colon + off;
	rhsn = n - colon - off;
	semi = (size_t)findtop(rhs, rhsn, ';');
	if (semi != (size_t)-1) {
		recipe = trimdup(rhs + semi + 1, rhsn - semi - 1);
		if (recipe[0]) {
			addrecipe_ast(&state.data.rule.recipes, recipe, line->path, line->line0);
			free(recipe);
		} else {
			state.data.rule.empty = 1;
			free(recipe);
		}
		rhsn = semi;
	}
	astsplitwords(&state.data.rule.targets, s, colon);
	patcolon = -1;
	if (mode == MODE_GNU && !dcolon)
		patcolon = findtop(rhs, rhsn, ':');
	if (patcolon >= 0) {
		state.data.rule.target_pattern = atrimdup(rhs, (size_t)patcolon);
		rhs += (size_t)patcolon + 1;
		rhsn -= (size_t)patcolon + 1;
	}
	split = (size_t)findtop(rhs, rhsn, '|');
	if (split != (size_t)-1) {
		astsplitwords(&state.data.rule.prereqs, rhs, split);
		astsplitwords(&state.data.rule.order_only, rhs + split + 1, rhsn - split - 1);
	} else {
		astsplitwords(&state.data.rule.prereqs, rhs, rhsn);
	}
	return state;
}

static struct Node
parseexpr(const struct PreLine *line, const char *s)
{
	struct Node state;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_RAW;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;
	state.data.raw.text = astdup(s, strlen(s));
	return state;
}

static struct Node
parseexport(const struct PreLine *line, const char *s, int exported)
{
	struct Node state;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_EXPORT;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;
	state.data.export.exported = exported;
	state.data.export.all = *s == 0;
	if (!state.data.export.all)
		astsplitwords(&state.data.export.names, s, strlen(s));
	return state;
}

static struct Node
parseundefine(const struct PreLine *line, const char *s)
{
	struct Node state;

	state = parseexport(line, s, 0);
	state.data.export.undefine = 1;
	return state;
}

/* unclassified line, treat as unsupported syntax */
static struct Node
parseraw(const struct PreLine *line, const char *s, char recipeprefix)
{
	struct Node state;

	(void)s;
	if (recipeprefix == '\t' && strncmp(line->text, "        ", 8) == 0)
		parseerr(line, "missing separator (did you mean TAB instead of 8 spaces?)", 0);
	else
		parseerr(line, "missing separator", 0);
	memset(&state, 0, sizeof(state));
	state.kind = NODE_BLANK;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;
	return state;
}

static struct Node
blanknode(const struct PreLine *line)
{
	struct Node state;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_BLANK;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;
	return state;
}

static int
ruleinlist(const struct NodeList *out, const struct Node *rule)
{
	size_t i;

	for (i = 0; i < out->n; i++) {
		if (&out->v[i] == rule)
			return 1;
	}
	return 0;
}

static struct Node *
branchrule(struct NodeList *out, const struct Node *src, const struct PreLine *line)
{
	struct Node state;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_RULE;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;
	state.data.rule.dcolon = src->data.rule.dcolon;
	addwords_ast(&state.data.rule.targets, &src->data.rule.targets);
	if (src->data.rule.target_pattern)
		state.data.rule.target_pattern = astdup(src->data.rule.target_pattern,
		                                        strlen(src->data.rule.target_pattern));
	if (src->data.rule.target_pattern || strchr(src->data.rule.targets.v[0], '%')) {
		addwords_ast(&state.data.rule.prereqs, &src->data.rule.prereqs);
		addwords_ast(&state.data.rule.order_only, &src->data.rule.order_only);
	}
	addnode(out, state);
	return &out->v[out->n - 1];
}

/* a define is one value, so a line ending in an odd number of backslashes joins the next line:
 * the blanks before the backslash, the backslash, the newline and the blanks after it become one
 * space, as make reads it. an escaped backslash does not join. returns the new length. */
static size_t
foldbody(char *s, size_t n)
{
	size_t i, w;

	for (i = 0, w = 0; i < n; i++) {
		size_t bs;

		if (s[i] != '\n') {
			s[w++] = s[i];
			continue;
		}
		bs = 0;
		while (w > bs && s[w - 1 - bs] == '\\')
			bs++;
		if (bs % 2 == 0) {
			s[w++] = '\n';
			continue;
		}
		w--;
		while (w > 0 && (s[w - 1] == ' ' || s[w - 1] == '\t'))
			w--;
		s[w++] = ' ';
		while (i + 1 < n && (s[i + 1] == ' ' || s[i + 1] == '\t'))
			i++;
	}
	return w;
}

static int
parsedefine(const struct Pre *pre, size_t *i, struct Node *out)
{
	struct PreLine *line;
	char *trim, *name;
	size_t bodycap, bodylen;
	int depth;
	char *body;

	line = &pre->v[*i];
	trim = trimdup(line->text, strlen(line->text));
	name = atrimdup(trim + strlen("define"), strlen(trim + strlen("define")));
	free(trim);

	memset(out, 0, sizeof(*out));
	out->kind = NODE_ASSIGN;
	out->loc.line0 = line->line0;
	out->loc.line1 = line->line1;
	out->data.assign.lhs = name;
	out->data.assign.op = ASSIGN_EQ;
	out->data.assign.origin = ORIGIN_FILE;
	out->data.assign.define_block = 1;

	bodycap = 64;
	bodylen = 0;
	body = xmalloc(bodycap);
	body[0] = 0;
	depth = 1;
	(*i)++;
	while (*i < pre->n) {
		struct PreLine *cur;
		char *curtrim;
		size_t n;

		cur = &pre->v[*i];
		curtrim = trimdup(cur->text, strlen(cur->text));
		if (haskw(curtrim, "define")) {
			depth++;
			free(curtrim);
		} else if (haskw(curtrim, "endef")) {
			depth--;
			free(curtrim);
			if (depth == 0) {
				out->loc.line1 = cur->line1;
				(*i)++;
				bodylen = foldbody(body, bodylen);
				/* the value has no newline after its last line, the endef does not add one */
				if (bodylen > 0 && body[bodylen - 1] == '\n')
					bodylen--;
				out->data.assign.rhs = astdup(body, bodylen);
				free(body);
				return 0;
			}
		} else {
			free(curtrim);
		}

		n = strlen(cur->text);
		if (bodylen + n + 2 > bodycap) {
			while (bodycap < bodylen + n + 2)
				bodycap *= 2;
			body = xrealloc(body, bodycap);
		}
		memcpy(body + bodylen, cur->text, n);
		bodylen += n;
		body[bodylen++] = '\n';
		body[bodylen] = 0;
		out->loc.line1 = cur->line1;
		(*i)++;
	}

	parseerr(&pre->v[*i > 0 ? *i - 1 : 0], "unterminated 'define'", 0);
	free(body);
	return -1;
}

static struct Node
parseline(const struct PreLine *line, const struct SpecialTargets *targets, enum ShinMode mode)
{
	struct Node state;
	struct AssignScan as;
	char *trim;
	int dcolon;
	int is_override;
	int is_export;
	int is_private;
	int is_unexport;
	size_t n;
	ptrdiff_t colon;

	trim = trimdup(line->text, strlen(line->text));
	is_override = 0;
	is_export = 0;
	is_unexport = 0;
	if (haskw(trim, "override") && !kwassign(trim, 8)) {
		char *rest;

		rest = trimdup(trim + 8, strlen(trim + 8));
		free(trim);
		trim = rest;
		is_override = 1;
	}
	if (haskw(trim, "export") && !kwassign(trim, 6)) {
		char *rest;

		rest = trimdup(trim + 6, strlen(trim + 6));
		free(trim);
		trim = rest;
		is_export = 1;
	}
	if (haskw(trim, "unexport") && !kwassign(trim, 8)) {
		char *rest;

		rest = trimdup(trim + 8, strlen(trim + 8));
		free(trim);
		trim = rest;
		is_unexport = 1;
	}
	n = strlen(trim);

	if ((is_export || is_unexport) && n == 0) {
		state = parseexport(line, trim, is_export && !is_unexport);
		free(trim);
		return state;
	}

	if (!n) {
		memset(&state, 0, sizeof(state));
		state.kind = NODE_BLANK;
		state.loc.line0 = line->line0;
		state.loc.line1 = line->line1;
		free(trim);
		return state;
	}
	if (trim[0] == '#') {
		memset(&state, 0, sizeof(state));
		state.kind = NODE_COMMENT;
		state.loc.line0 = line->line0;
		state.loc.line1 = line->line1;
		state.data.raw.text = astdup(trim, strlen(trim));
		free(trim);
		return state;
	}
	if (strncmp(trim, "ifeq(", 5) == 0 || strncmp(trim, "ifneq(", 6) == 0) {
		parseerr(line, "missing separator (ifeq/ifneq must be followed by whitespace)", 0);
		free(trim);
		return blanknode(line);
	}
	if (haskw(trim, "ifeq") || haskw(trim, "ifneq") ||
	    haskw(trim, "ifdef") || haskw(trim, "ifndef") ||
	    haskw(trim, "else") || haskw(trim, "endif")) {
		state = parsecond(line, trim);
		free(trim);
		return state;
	}
	if (haskw(trim, "vpath")) {
		memset(&state, 0, sizeof(state));
		state.kind = NODE_VPATH;
		state.loc.line0 = line->line0;
		state.loc.line1 = line->line1;
		state.data.raw.text = astdup(trim + 5, strlen(trim + 5));
		free(trim);
		return state;
	}
	if (haskw(trim, "undefine") && !kwassign(trim, 8)) {
		char *rest;

		rest = trimdup(trim + 8, strlen(trim + 8));
		state = parseundefine(line, rest);
		free(rest);
		free(trim);
		return state;
	}
	if (haskw(trim, "include") || haskw(trim, "-include") || haskw(trim, "sinclude")) {
		state = parseinclude(line, trim, mode);
		free(trim);
		return state;
	}
	{
		size_t k;

		for (k = 0; unsupported_kws[k]; k++) {
			if (haskw(trim, unsupported_kws[k])) {
				parseerr(line, "directive", unsupported_kws[k]);
				state = blanknode(line);
				free(trim);
				return state;
			}
		}
	}

	colon = findtop(trim, n, ':');
	dcolon = colon >= 0 && (size_t)colon + 1 < n && trim[colon + 1] == ':';
	as = findassign(trim, n, 0);
	if (colon >= 0 && as.ok && (size_t)colon < as.pos) {
		/* some inline rule like 'all: ; @echo hi' */
		size_t off = dcolon ? 2 : 1;
		size_t base = (size_t)colon + off;
		int assign_override = is_override;
		ptrdiff_t semi = findtop(trim + colon + off, as.pos - (size_t)colon - off, ';');

		while (base < n && isspace((unsigned char)trim[base]))
			base++;
		if (haskw(trim + base, "override")) {
			base += 8;
			while (base < n && isspace((unsigned char)trim[base]))
				base++;
			assign_override = 1;
		}
		is_private = 0;
		if (haskw(trim + base, "private")) {
			base += 7;
			while (base < n && isspace((unsigned char)trim[base]))
				base++;
			is_private = 1;
		}
		/* a doubled dollar before the operator makes it a prerequisite, as in 2.x: $$(info a=b) */
		if (semi < 0 && !hasdoubledollar(trim + colon + off, as.pos - (size_t)colon - off)) {
			state = parseassign(line, trim, n, base, as, 1, (size_t)colon);
			state.data.assign.private = is_private;
			if (assign_override)
				state.data.assign.origin = ORIGIN_OVERRIDE;
			if (is_export)
				state.data.assign.exported = 1;
			if (is_unexport)
				state.data.assign.exported = -1;
			free(trim);
			return state;
		}
	}
	if (as.ok && (colon < 0 || as.pos <= (size_t)colon)) {
		char *lhs;

		lhs = trimdup(trim, as.pos);
		if (hasws(lhs)) {
			free(lhs);
			parseerr(line, "missing separator", 0);
			free(trim);
			return blanknode(line);
		}
		free(lhs);
		{
			/* the value keeps the blanks at the end of the line, which trim has lost */
			size_t full = strlen(line->text), keep = full;
			char *val;

			while (keep > 0 && isspace((unsigned char)line->text[keep - 1]))
				keep--;
			val = cat3(trim, line->text + keep, "");
			state = parseassign(line, val, n + (full - keep), 0, as, 0, 0);
			free(val);
		}
		if (is_override)
			state.data.assign.origin = ORIGIN_OVERRIDE;
		if (is_export)
			state.data.assign.exported = 1;
		if (is_unexport)
			state.data.assign.exported = -1;
		free(trim);
		return state;
	}
	if (is_export || is_unexport) {
		state = parseexport(line, trim, is_export && !is_unexport);
		free(trim);
		return state;
	}
	if (colon >= 0) {
		state = parserule(line, trim, n, (size_t)colon, dcolon, mode);
		free(trim);
		return state;
	}
	if (trim[0] == '$' && (trim[1] == '(' || trim[1] == '{')) {
		state = parseexpr(line, trim);
		free(trim);
		return state;
	}
	state = parseraw(line, trim, targets->recipeprefix);
	free(trim);
	return state;
}

static int
parseblock(const struct Pre *pre, size_t *i, struct NodeList *out, struct Node **last_rulep,
           struct SpecialTargets *targets, enum ShinMode mode)
{
	struct Node state;
	struct Node *last_rule;

	last_rule = last_rulep ? *last_rulep : 0;
	while (*i < pre->n) {
		struct PreLine *line;
		char *trim;
		size_t kept_idx = 0;
		int kept = 0;

		line = &pre->v[*i];
		if (line->isrecipe) {
			if (last_rule) {
				if (!ruleinlist(out, last_rule))
					last_rule = branchrule(out, last_rule, line);
				addrecipe_ast(&last_rule->data.rule.recipes, line->text + 1, line->path, line->line0);
				last_rule->loc.line1 = line->line1;
				(*i)++;
				continue;
			}
			memmove(line->text, line->text + 1, strlen(line->text + 1) + 1);
			stripcomment(line->text);
		}
		trim = trimdup(line->text, strlen(line->text));
		if (haskw(trim, "else") || haskw(trim, "endif")) {
			free(trim);
			break;
		}
		if (haskw(trim, "define")) {
			free(trim);
			if (parsedefine(pre, i, &state) < 0)
				return -1;
			addnode(out, state);
			last_rule = 0;
			continue;
		}
		if (haskw(trim, "ifeq") || haskw(trim, "ifneq") ||
		    haskw(trim, "ifdef") || haskw(trim, "ifndef")) {
			size_t last_rule_idx;
			int last_rule_in_out;

			last_rule_idx = 0;
			last_rule_in_out = last_rule && ruleinlist(out, last_rule);
			if (last_rule_in_out)
				last_rule_idx = (size_t)(last_rule - out->v);
			state = parsecond(line, trim);
			free(trim);
			(*i)++;
			if (parseblock(pre, i, &state.data.cond.thenpart, &last_rule, targets, mode) < 0)
				return -1;
			if (*i < pre->n) {
				struct PreLine *endline;
				char *endtrim;

				endline = &pre->v[*i];
				endtrim = trimdup(endline->text, strlen(endline->text));
				if (haskw(endtrim, "else")) {
					const char *rest = endtrim + 4;
					while (*rest && isspace((unsigned char)*rest))
						rest++;
					if (*rest) {
						/* else-if form; rewrite the current line
						   to drop else and recurse, the inner
						   conditional's endif also closes us */
						char *rep = xstrndup(rest, strlen(rest));
						free(endline->text);
						endline->text = rep;
						free(endtrim);
						if (parseblock(pre, i, &state.data.cond.elsepart, &last_rule, targets, mode) < 0)
							return -1;
						state.loc.line1 = endline->line1;
						addnode(out, state);
						if (last_rule_in_out)
							last_rule = &out->v[last_rule_idx];
						continue;
					}
					free(endtrim);
					(*i)++;
					if (parseblock(pre, i, &state.data.cond.elsepart, &last_rule, targets, mode) < 0)
						return -1;
					if (*i >= pre->n) {
						parseerr(&pre->v[pre->n - 1], "missing 'endif'", 0);
						return -1;
					}
					endline = &pre->v[*i];
					endtrim = trimdup(endline->text, strlen(endline->text));
					if (haskw(endtrim, "else")) {
						free(endtrim);
						parseerr(endline, "only one 'else' per conditional", 0);
						return -1;
					}
				}
				if (!haskw(endtrim, "endif")) {
					free(endtrim);
					parseerr(endline, "missing 'endif'", 0);
					return -1;
				}
				state.loc.line1 = endline->line1;
				free(endtrim);
				(*i)++;
			} else {
				parseerr(&pre->v[pre->n - 1], "missing 'endif'", 0);
				return -1;
			}
			addnode(out, state);
			if (last_rule_in_out)
				last_rule = &out->v[last_rule_idx];
			continue;
		}
		free(trim);

		state = parseline(line, targets, mode);
		if (deadlikemake)
			return -1;
		if (state.kind == NODE_ASSIGN)
			updatespecialassign(targets, state.data.assign.lhs, state.data.assign.rhs);
		// addnode may move out->v, which last_rule points into
		kept = last_rule && ruleinlist(out, last_rule);
		if (kept)
			kept_idx = (size_t)(last_rule - out->v);
		addnode(out, state);
		if (state.kind == NODE_RULE)
			last_rule = &out->v[out->n - 1];
		else if (state.kind != NODE_BLANK && state.kind != NODE_COMMENT)
			last_rule = 0;
		else if (kept)
			last_rule = &out->v[kept_idx];
		(*i)++;
	}
	if (last_rulep)
		*last_rulep = last_rule;
	return 0;
}

int
buildast(const char *path, const struct Pre *pre, struct Ast *ast, enum ShinMode mode)
{
	size_t i;
	struct SpecialTargets targets;
	int rc;

	(void)path;
	memset(ast, 0, sizeof(*ast));
	arena_init(&ast->arena, 0);
	g_ast_arena = &ast->arena;
	parseerrs = 0;
	deadlikemake = 0;
	initspecialtargets(&targets);
	i = 0;
	rc = parseblock(pre, &i, (struct NodeList *)ast, 0, &targets, mode);
	g_ast_arena = 0;
	if (rc < 0)
		return deadlikemake ? -2 : -1;
	if (i < pre->n) {
		char *trim;

		trim = trimdup(pre->v[i].text, strlen(pre->v[i].text));
		if (haskw(trim, "endif"))
			parseerr(&pre->v[i], "extraneous 'endif'", 0);
		else if (haskw(trim, "else"))
			parseerr(&pre->v[i], "extraneous 'else'", 0);
		free(trim);
	}
	if (parseerrs)
		return deadlikemake ? -2 : -1;

	return 0;
}

/* preprocess and parse */
int
parse(const char *path, const char *src, struct Ast *ast, enum ShinMode mode, const struct StrList *incdirs)
{
	struct Pre pre;
	struct Inc inc;
	int rc;

	memset(&pre, 0, sizeof(pre));
	pre.incdirs = incdirs;
	memset(&inc, 0, sizeof(inc));
	rc = preprocfile(path, src, &pre, &inc, mode);
	free(inc.v);
	if (rc < 0) {
		freepre(&pre);
		return rc;
	}
	rc = buildast(path, &pre, ast, mode);
	freepre(&pre);
	return rc;
}
