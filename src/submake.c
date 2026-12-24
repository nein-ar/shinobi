#include "internal.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* recursive make handling: sort of done naively, doesent always work.
 *
 * TODO:
 * idea for a better implementation: create a new binary. shin replaces $(MAKE) with the 
 * name of this new binary that we create. this binary is a program that simply expands the 
 * graph of the submake and returns some sort of graph IR. shin pre-emptively runs all submake 
 * recipes with the new helper binary sibstituted in as $(MAKE), then it reads the output 
 * for each one and parses the graph IR into subgraphs. because we just shell out pre-emnptively,
 * we don't have to implement a small shell parser (like the one down below) and it will work
 * in 99% if not 100% of cases. */

static void
tokview(const char *s, const char **out, size_t *n)
{
	const char *p;
	size_t len;

	p = s;
	while (*p == '(')
		p++;
	len = strlen(p);
	while (len > 0 && (p[len - 1] == ')' || p[len - 1] == ';'))
		len--;
	*out = p;
	*n = len;
}

static int
tokeq(const char *s, const char *lit)
{
	const char *p;
	size_t n, ln;

	tokview(s, &p, &n);
	ln = strlen(lit);
	return n == ln && strncmp(p, lit, n) == 0;
}

static char *
tokdup(const char *s)
{
	const char *p;
	size_t n;

	tokview(s, &p, &n);
	return xstrndup(p, n);
}

static int
ismakevarref(const char *s)
{
	const char *p;
	char close;
	size_t n;

	if (!s)
		return 0;
	tokview(s, &p, &n);
	if (n == 0 || p[0] != '$')
		return 0;
	if (n != 7)
		return 0;
	if (p[1] != '(' && p[1] != '{')
		return 0;
	close = p[1] == '(' ? ')' : '}';
	return strncmp(p + 2, "MAKE", 4) == 0 && p[6] == close;
}

static int
ismaketoken(const char *s)
{
	const char *p;
	const char *base;
	size_t n;
	int ok;
	char *tmp;

	if (ismakevarref(s))
		return 1;
	tokview(s, &p, &n);
	tmp = xstrndup(p, n);
	base = strrchr(tmp, '/');
	base = base ? base + 1 : tmp;
	ok = strcmp(base, "make") == 0 || strcmp(base, "gmake") == 0;
	free(tmp);
	return ok;
}

static int
isassignment(const char *s)
{
	const char *eq;
	size_t i;

	eq = strchr(s, '=');
	if (!eq || eq == s)
		return 0;
	for (i = 0; s + i < eq; i++) {
		if (!(isalnum((unsigned char)s[i]) || s[i] == '_'))
			return 0;
	}
	return 1;
}

static int
flagsarg(const char *s)
{
	static const char *const flags[] = {
	    "-C", "--directory", "-f", "--file", "-I", "-o", "-W", "-j", "-l", "--eval", 0};
	size_t i;

	for (i = 0; flags[i]; i++) {
		if (strcmp(s, flags[i]) == 0)
			return 1;
	}
	return 0;
}

/* -j and -l, returns tokens consumed */
static size_t
jobsflag(const struct StrList *toks, size_t i, const char *ntok)
{
	static const char *const longs[] = {"--jobs", "--load-average", 0};
	size_t k, n;

	if (strncmp(ntok, "--", 2) != 0) {
		if (ntok[0] != '-' || (ntok[1] != 'j' && ntok[1] != 'l'))
			return 0;
		for (k = 2; ntok[k]; k++) {
			if (!isdigit((unsigned char)ntok[k]) && ntok[k] != '.')
				return 0;
		}
		n = ntok[2] ? 1 : 2;
	} else {
		for (k = 0; longs[k]; k++) {
			n = strlen(longs[k]);
			if (strncmp(ntok, longs[k], n) == 0 && (!ntok[n] || ntok[n] == '='))
				break;
		}
		if (!longs[k])
			return 0;
		n = ntok[n] ? 1 : 2;
	}
	if (n == 2 && !(i + 1 < toks->n && isdigit((unsigned char)toks->v[i + 1][0])))
		return 1;
	return n;
}

/* what changes only what a make prints: not a reason to run one */
static int
outputflag(const char *s)
{
	static const char *const flags[] = {
	    "--no-print-directory", "--print-directory", "-w", "-s", "--silent", "--quiet", 0};
	size_t i;

	for (i = 0; flags[i]; i++) {
		if (strcmp(s, flags[i]) == 0)
			return 1;
	}
	return 0;
}

static void
addtok(struct StrList *out, const char *s, size_t n)
{
	out->v = xrealloc(out->v, (out->n + 1) * sizeof(out->v[0]));
	out->v[out->n++] = xstrndup(s, n);
}

static void
freetoks(struct StrList *toks)
{
	freestrs(toks);
}

/* a backslash newline outside quotes is removed by the shell, so it separates words. */
static int
iscontline(const char *s)
{
	return s[0] == '\\' && s[1] == '\n';
}

static int
tokenizecmd(struct StrList *out, const char *s)
{
	size_t i;

	memset(out, 0, sizeof(*out));
	for (i = 0; s[i];) {
		size_t start;
		char quote;

		while (isspace((unsigned char)s[i]) || iscontline(s + i))
			i++;
		if (!s[i])
			break;
		/* comment after recope shouldnt get parsed as a target*/
		if (s[i] == '#')
			break;
		if (s[i] == '&' && s[i + 1] == '&') {
			addtok(out, "&&", 2);
			i += 2;
			continue;
		}
		start = i;
		quote = 0;
		while (s[i]) {
			if (!quote && isspace((unsigned char)s[i]))
				break;
			if (!quote && iscontline(s + i))
				break;
			if (!quote && s[i] == '&' && s[i + 1] == '&')
				break;
			if (!quote && s[i] == '#')
				break;
			if (s[i] == '\\' && s[i + 1]) {
				i += 2;
				continue;
			}
			if (!quote && (s[i] == '\'' || s[i] == '"')) {
				quote = s[i++];
				continue;
			}
			if (quote && s[i] == quote) {
				quote = 0;
				i++;
				continue;
			}
			i++;
		}
		addtok(out, s + start, i - start);
	}
	return 0;
}

void
freesubmake(struct SubMake *sm)
{
	if (!sm)
		return;
	free(sm->makeprog);
	sm->makeprog = 0;
	free(sm->dir);
	sm->dir = 0;
	free(sm->makefile);
	sm->makefile = 0;
	freestrs(&sm->assigns);
	freestrs(&sm->flags);
	freestrs(&sm->goals);
}

void
copysubmake(struct SubMake *dst, const struct SubMake *src)
{
	memset(dst, 0, sizeof(*dst));
	if (!src)
		return;
	if (src->makeprog)
		dst->makeprog = xstrdup(src->makeprog);
	if (src->dir)
		dst->dir = xstrdup(src->dir);
	if (src->makefile)
		dst->makefile = xstrdup(src->makefile);
	addwords(&dst->assigns, &src->assigns);
	addwords(&dst->flags, &src->flags);
	addwords(&dst->goals, &src->goals);
}

static char *
shdequote(const char *s)
{
	char *out;
	size_t n;
	char quote;

	out = xmalloc(strlen(s) + 1);
	n = 0;
	quote = 0;
	for (; *s; s++) {
		if (quote == '\'' && *s != '\'') {
			out[n++] = *s;
		} else if (quote == '"' && *s == '\\' && strchr("\"\\$`", s[1]) && s[1]) {
			out[n++] = *++s;
		} else if (quote && *s == quote) {
			quote = 0;
		} else if (!quote && (*s == '\'' || *s == '"')) {
			quote = *s;
		} else if (!quote && *s == '\\' && s[1]) {
			out[n++] = *++s;
		} else {
			out[n++] = *s;
		}
	}
	out[n] = 0;
	return out;
}

static int
isident(int c)
{
	return isalnum((unsigned char)c) || c == '_';
}

static char *
substname(const char *cmd, const char *name, const char *word)
{
	struct StrList parts;
	char *out;
	size_t nl;
	const char *p;

	memset(&parts, 0, sizeof(parts));
	nl = strlen(name);
	for (p = cmd; *p;) {
		if (p[0] == '$' && strncmp(p + 1, name, nl) == 0 && !isident(p[1 + nl])) {
			addstr(&parts, word);
			p += 1 + nl;
		} else if (p[0] == '$' && p[1] == '{' && strncmp(p + 2, name, nl) == 0 && p[2 + nl] == '}') {
			addstr(&parts, word);
			p += 3 + nl;
		} else {
			char one[2] = {*p, 0};

			addstr(&parts, one);
			p++;
		}
	}
	out = joinstrs(&parts, "");
	freestrs(&parts);
	return out;
}

/* for loop running make, expand it. 0 leaves it to the shell */
int
unrollfor(struct StrList *cmds, const char *body)
{
	const char *p, *in, *do_, *end;
	char *name, *list, *cmd, *tail;
	struct StrList words;
	size_t i, n;
	int ok;

	memset(cmds, 0, sizeof(*cmds));
	p = body;
	while (isspace((unsigned char)*p))
		p++;
	if (strncmp(p, "for", 3) != 0 || !isspace((unsigned char)p[3]))
		return 0;
	p += 3;
	while (isspace((unsigned char)*p))
		p++;
	for (in = p; isident(*in); in++)
		;
	if (in == p || !isspace((unsigned char)*in))
		return 0;
	name = xstrndup(p, (size_t)(in - p));
	while (isspace((unsigned char)*in))
		in++;
	if (strncmp(in, "in", 2) != 0 || !isspace((unsigned char)in[2])) {
		free(name);
		return 0;
	}
	in += 2;
	do_ = strchr(in, ';');
	if (!do_) {
		free(name);
		return 0;
	}
	list = xstrndup(in, (size_t)(do_ - in));
	do_++;
	while (isspace((unsigned char)*do_))
		do_++;
	if (strncmp(do_, "do", 2) != 0 || !isspace((unsigned char)do_[2])) {
		free(name);
		free(list);
		return 0;
	}
	do_ += 2;
	end = do_ + strlen(do_);
	while (end > do_ && (isspace((unsigned char)end[-1]) || end[-1] == ';'))
		end--;
	if (end - do_ < 4 || strncmp(end - 4, "done", 4) != 0 || (end - 4 > do_ && isident(end[-5]))) {
		free(name);
		free(list);
		return 0;
	}
	end -= 4;
	cmd = xstrndup(do_, (size_t)(end - do_));
	tail = strstr(cmd, "|| exit");
	if (tail)
		*tail = 0;
	for (n = strlen(cmd); n > 0 && (isspace((unsigned char)cmd[n - 1]) || cmd[n - 1] == ';'); n--)
		cmd[n - 1] = 0;
	memset(&words, 0, sizeof(words));
	splitwords(&words, list, strlen(list));
	ok = words.n > 0;
	for (i = 0; ok && i < words.n; i++) {
		struct SubMake sm;
		char *one;

		if (strpbrk(words.v[i], "$`'\"\\*?[;|&()<>"))
			ok = 0;
		one = ok ? substname(cmd, name, words.v[i]) : 0;
		if (one && strpbrk(one, ";|<>`") ) {
			free(one);
			one = 0;
		}
		if (!one || !parsesubmake(&sm, one)) {
			free(one);
			ok = 0;
			break;
		}
		freesubmake(&sm);
		addstr(cmds, one);
		free(one);
	}
	freestrs(&words);
	free(name);
	free(list);
	free(cmd);
	if (!ok) {
		freestrs(cmds);
		memset(cmds, 0, sizeof(*cmds));
	}
	return ok;
}

int
parsesubmake(struct SubMake *dst, const char *cmd)
{
	struct StrList toks;
	size_t i, start, n;
	const char *cddir;
	const char *makeprog;

	memset(dst, 0, sizeof(*dst));
	cddir = 0;
	makeprog = 0;
	tokenizecmd(&toks, cmd);
	start = 0;
	if (toks.n >= 3 && tokeq(toks.v[0], "cd") && tokeq(toks.v[2], "&&")) {
		cddir = toks.v[1];
		start = 3;
	}
	if (start >= toks.n || !ismaketoken(toks.v[start])) {
		freetoks(&toks);
		return 0;
	}
	makeprog = toks.v[start];
	dst->makeprog = tokdup(makeprog);
	if (cddir)
		dst->dir = tokdup(cddir);
	for (i = start + 1; i < toks.n; i++) {
		const char *tok;
		char *ntok;

		tok = toks.v[i];
		ntok = tokdup(tok);
		if (strcmp(ntok, "&&") == 0) {
			free(ntok);
			break;
		}
		if ((strcmp(ntok, "-C") == 0 || strcmp(ntok, "--directory") == 0) && i + 1 < toks.n) {
			free(dst->dir);
			dst->dir = tokdup(toks.v[++i]);
			free(ntok);
			continue;
		}
		if (strncmp(ntok, "-C", 2) == 0 && ntok[2]) {
			free(dst->dir);
			dst->dir = xstrdup(ntok + 2);
			free(ntok);
			continue;
		}
		if (strncmp(ntok, "--directory=", 12) == 0) {
			free(dst->dir);
			dst->dir = xstrdup(ntok + 12);
			free(ntok);
			continue;
		}
		if ((strcmp(ntok, "-f") == 0 || strcmp(ntok, "--file") == 0) && i + 1 < toks.n) {
			free(dst->makefile);
			dst->makefile = tokdup(toks.v[++i]);
			free(ntok);
			continue;
		}
		if (strncmp(ntok, "-f", 2) == 0 && ntok[2]) {
			free(dst->makefile);
			dst->makefile = xstrdup(ntok + 2);
			free(ntok);
			continue;
		}
		if (strncmp(ntok, "--file=", 7) == 0) {
			free(dst->makefile);
			dst->makefile = xstrdup(ntok + 7);
			free(ntok);
			continue;
		}
		if ((n = jobsflag(&toks, i, ntok))) {
			i += n - 1;
			free(ntok);
			continue;
		}
		if (flagsarg(ntok) && i + 1 < toks.n) {
			addstr(&dst->flags, ntok);
			i++;
			free(ntok);
			continue;
		}
		if (outputflag(ntok)) {
			free(ntok);
			continue;
		}
		if (ntok[0] == '-') {
			addstr(&dst->flags, ntok);
			free(ntok);
			continue;
		}
		if (isassignment(ntok)) {
			char *val;

			val = shdequote(ntok);
			addstr(&dst->assigns, val);
			free(val);
			free(ntok);
			continue;
		}
		addstr(&dst->goals, ntok);
		free(ntok);
	}
	freetoks(&toks);
	return 1;
}
