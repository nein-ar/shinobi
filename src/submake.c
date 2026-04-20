#include "internal.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* recursive make handling */

static int
ismakevarref(const char *s)
{
	char close;
	size_t n;

	if (!s || s[0] != '$')
		return 0;
	if (s[1] != '(' && s[1] != '{')
		return 0;
	n = strlen(s);
	if (n != 7)
		return 0;
	close = s[1] == '(' ? ')' : '}';
	return strncmp(s + 2, "MAKE", 4) == 0 && s[6] == close && s[7] == 0;
}

static int
ismaketoken(const char *s)
{
	const char *base;

	if (ismakevarref(s))
		return 1;
	base = strrchr(s, '/');
	base = base ? base + 1 : s;
	return strcmp(base, "make") == 0 || strcmp(base, "gmake") == 0;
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

static void
addstr(struct StrList *list, const char *s)
{
	list->v = xrealloc(list->v, (list->n + 1) * sizeof(list->v[0]));
	list->v[list->n++] = xstrdup(s);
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

static int
tokenizecmd(struct StrList *out, const char *s)
{
	size_t i;

	memset(out, 0, sizeof(*out));
	for (i = 0; s[i];) {
		size_t start;
		char quote;

		while (isspace((unsigned char)s[i]))
			i++;
		if (!s[i])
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
			if (!quote && s[i] == '&' && s[i + 1] == '&')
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

int
parsesubmake(struct SubMake *dst, const char *cmd)
{
	struct StrList toks;
	size_t i, start;
	const char *cddir;
	const char *makeprog;

	memset(dst, 0, sizeof(*dst));
	cddir = 0;
	makeprog = 0;
	tokenizecmd(&toks, cmd);
	start = 0;
	if (toks.n >= 3 && strcmp(toks.v[0], "cd") == 0 && strcmp(toks.v[2], "&&") == 0) {
		cddir = toks.v[1];
		start = 3;
	}
	if (start >= toks.n || !ismaketoken(toks.v[start])) {
		freetoks(&toks);
		return 0;
	}
	makeprog = toks.v[start];
	dst->makeprog = xstrdup(makeprog);
	if (cddir)
		dst->dir = xstrdup(cddir);
	for (i = start + 1; i < toks.n; i++) {
		const char *tok;

		tok = toks.v[i];
		if (strcmp(tok, "&&") == 0)
			break;
		if ((strcmp(tok, "-C") == 0 || strcmp(tok, "--directory") == 0) && i + 1 < toks.n) {
			addstr(&dst->flags, tok);
			free(dst->dir);
			dst->dir = xstrdup(toks.v[++i]);
			continue;
		}
		if (strncmp(tok, "-C", 2) == 0 && tok[2]) {
			addstr(&dst->flags, "-C");
			free(dst->dir);
			dst->dir = xstrdup(tok + 2);
			continue;
		}
		if (strncmp(tok, "--directory=", 12) == 0) {
			addstr(&dst->flags, "--directory");
			free(dst->dir);
			dst->dir = xstrdup(tok + 12);
			continue;
		}
		if ((strcmp(tok, "-f") == 0 || strcmp(tok, "--file") == 0) && i + 1 < toks.n) {
			addstr(&dst->flags, tok);
			free(dst->makefile);
			dst->makefile = xstrdup(toks.v[++i]);
			continue;
		}
		if (strncmp(tok, "-f", 2) == 0 && tok[2]) {
			addstr(&dst->flags, "-f");
			free(dst->makefile);
			dst->makefile = xstrdup(tok + 2);
			continue;
		}
		if (strncmp(tok, "--file=", 7) == 0) {
			addstr(&dst->flags, "--file");
			free(dst->makefile);
			dst->makefile = xstrdup(tok + 7);
			continue;
		}
		if (flagsarg(tok) && i + 1 < toks.n) {
			addstr(&dst->flags, tok);
			i++;
			continue;
		}
		if (tok[0] == '-') {
			addstr(&dst->flags, tok);
			continue;
		}
		if (isassignment(tok)) {
			addstr(&dst->assigns, tok);
			continue;
		}
		addstr(&dst->goals, tok);
	}
	freetoks(&toks);
	return 1;
}
