#include "shinobi.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

struct Var {
	char *name;
	char *val;
	int simple;
};

struct Env {
	struct Var *v;
	size_t n;
};

static void *
xmalloc(size_t n)
{
	void *p;

	p = malloc(n ? n : 1);
	if (!p) {
		fprintf(stderr, "out of memory\n");
		exit(1);
	}
	return p;
}

static void *
xrealloc(void *p, size_t n)
{
	void *q;

	q = realloc(p, n ? n : 1);
	if (!q) {
		fprintf(stderr, "out of memory\n");
		exit(1);
	}
	return q;
}

static char *
xstrndup(const char *s, size_t n)
{
	char *p;

	p = xmalloc(n + 1);
	memcpy(p, s, n);
	p[n] = 0;
	return p;
}

static char *
xstrdup(const char *s)
{
	return xstrndup(s, strlen(s));
}

static void
addnode(struct NodeList *list, struct Node node)
{
	list->v = xrealloc(list->v, (list->n + 1) * sizeof(list->v[0]));
	list->v[list->n++] = node;
}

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
skipref(const char *s, size_t n, size_t *i)
{
	size_t j, depth;
	char open, close;

	j = *i;
	if (j + 1 >= n || s[j] != '$')
		return 0;
	open = s[j + 1];
	if (open != '(' && open != '{') {
		*i = j + 1;
		return 1;
	}
	close = open == '(' ? ')' : '}';
	depth = 1;
	j += 2;
	while (j < n && depth) {
		if (s[j] == '$' && j + 1 < n && (s[j + 1] == '(' || s[j + 1] == '{')) {
			depth++;
			j += 2;
			continue;
		}
		if (s[j] == close)
			depth--;
		j++;
	}
	*i = j;
	return 1;
}

static void
stripcomment(char *s)
{
	size_t i, n, first;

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
		if (s[i] == '#') {
			size_t cut;

			s[i] = 0;
			cut = strlen(s);
			while (cut > 0 && isspace((unsigned char)s[cut - 1]))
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
		if (s[i] == want)
			return (ptrdiff_t)i;
	}
	return -1;
}

static void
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
		out->v = xrealloc(out->v, (out->n + 1) * sizeof(out->v[0]));
		out->v[out->n++] = xstrndup(s + start, j - start);
		i = j;
	}
}

static int
readline(const char **src, int *lineno, struct PreLine *line)
{
	const char *p, *start;
	size_t cap, len, chunk;
	char *buf;
	int line0, line1;
	int first;

	p = *src;
	if (!*p)
		return 0;

	buf = 0;
	cap = 0;
	len = 0;
	line0 = *lineno;
	line1 = *lineno;
	first = 1;
	line->isrecipe = 0;

	for (;;) {
		start = p;
		while (*p && *p != '\n')
			p++;
		chunk = (size_t)(p - start);
		if (*p == '\n')
			p++;

		if (first && chunk > 0 && start[0] == '\t')
			line->isrecipe = 1;

		if (len + chunk + 1 > cap) {
			cap = (len + chunk + 1) * 2;
			buf = xrealloc(buf, cap);
		}
		memcpy(buf + len, start, chunk);
		len += chunk;
		buf[len] = 0;

		if (line->isrecipe || !hascont(buf, len))
			break;
		len--;
		buf[len++] = ' ';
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

static char *
readfile(const char *path)
{
	FILE *fp;
	long n;
	char *buf;

	fp = fopen(path, "rb");
	if (!fp)
		return 0;
	if (fseek(fp, 0, SEEK_END) < 0) {
		fclose(fp);
		return 0;
	}
	n = ftell(fp);
	if (n < 0) {
		fclose(fp);
		return 0;
	}
	if (fseek(fp, 0, SEEK_SET) < 0) {
		fclose(fp);
		return 0;
	}
	buf = xmalloc((size_t)n + 1);
	if (fread(buf, 1, (size_t)n, fp) != (size_t)n) {
		fclose(fp);
		free(buf);
		return 0;
	}
	buf[n] = 0;
	fclose(fp);
	return buf;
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

static char *
joinpath(const char *dir, const char *name)
{
	size_t ndir, nname;
	char *out;

	ndir = strlen(dir);
	nname = strlen(name);
	out = xmalloc(ndir + 1 + nname + 1);
	memcpy(out, dir, ndir);
	out[ndir] = '/';
	memcpy(out + ndir + 1, name, nname);
	out[ndir + 1 + nname] = 0;
	return out;
}

static int
preprocfile(const char *path, struct Pre *pre, struct Inc *inc)
{
	char *src, *dir;
	const char *p;
	int lineno;
	struct PreLine line;

	if (hasinc(inc, path)) {
		fprintf(stderr, "include cycle: %s\n", path);
		return -1;
	}
	src = readfile(path);
	if (!src)
		return -1;
	inc->v = xrealloc(inc->v, (inc->n + 1) * sizeof(inc->v[0]));
	inc->v[inc->n++] = xstrdup(path);
	dir = dirpart(path);
	p = src;
	lineno = 1;
	while (readline(&p, &lineno, &line)) {
		line.path = xstrdup(path);
		if (!line.isrecipe) {
			char *trim, *incarg;
			int opt;

			stripcomment(line.text);
			trim = trimdup(line.text, strlen(line.text));
			if (haskw(trim, "include") || haskw(trim, "-include")) {
				char *full;
				int rc;

				opt = haskw(trim, "-include");
				incarg = trimdup(trim + (opt ? 8 : 7), strlen(trim + (opt ? 8 : 7)));
				if (isplainpath(incarg)) {
					full = incarg[0] == '/' ? xstrdup(incarg) : joinpath(dir, incarg);
					free(line.path);
					free(line.text);
					free(trim);
					free(incarg);
					rc = preprocfile(full, pre, inc);
					free(full);
					if (rc < 0 && !opt) {
						free(dir);
						free(src);
						popinc(inc);
						return -1;
					}
					continue;
				}
				free(incarg);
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

int
preproc(const char *path, struct Pre *pre)
{
	struct Inc inc;

	memset(pre, 0, sizeof(*pre));
	memset(&inc, 0, sizeof(inc));
	if (preprocfile(path, pre, &inc) < 0) {
		free(inc.v);
		freepre(pre);
		return -1;
	}
	free(inc.v);
	return 0;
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
parseinclude(const struct PreLine *line, const char *s)
{
	struct Node state;
	size_t off;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_INCLUDE;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;

	if (haskw(s, "-include")) {
		state.data.include.optional = 1;
		off = strlen("-include");
	} else {
		off = strlen("include");
	}
	state.data.include.path = trimdup(s + off, strlen(s + off));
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
	state.data.cond.raw = xstrndup(s, strlen(s));

	if (haskw(s, "ifeq")) {
		state.data.cond.kind = COND_IFEQ;
		p = s + 4;
	} else if (haskw(s, "ifneq")) {
		state.data.cond.kind = COND_IFNEQ;
		p = s + 5;
	} else {
		state.data.cond.kind = COND_ENDIF;
		return state;
	}

	while (*p && isspace((unsigned char)*p))
		p++;
	n = strlen(p);
	if (!n) {
		state.data.cond.arg1 = xstrndup("", 0);
		state.data.cond.arg2 = xstrndup("", 0);
		return state;
	}
	if ((p[0] == '(' && p[n - 1] == ')') || (p[0] == '"' && p[n - 1] == '"')) {
		mid = n / 2;
		state.data.cond.arg1 = xstrndup(p, n);
		state.data.cond.arg2 = xstrndup("", 0);
		if (p[0] == '(') {
			mid = (size_t)(findtop(p + 1, n - 2, ','));
			if (mid != (size_t)-1) {
				free(state.data.cond.arg1);
				free(state.data.cond.arg2);
				state.data.cond.arg1 = trimdup(p + 1, mid);
				state.data.cond.arg2 = trimdup(p + 2 + mid, n - 3 - mid);
			}
		}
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
	state.data.assign.tspec = tspec;
	state.data.assign.lhs = trimdup(s + base, as.pos - base);
	state.data.assign.rhs = trimdup(s + as.pos + as.len, n - as.pos - as.len);
	if (tspec)
		splitwords(&state.data.assign.targets, s, tend);
	return state;
}

static struct Node
parserule(const struct PreLine *line, const char *s, size_t n, size_t colon)
{
	struct Node state;
	const char *rhs;
	size_t rhsn, split;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_RULE;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;

	splitwords(&state.data.rule.targets, s, colon);

	rhs = s + colon + 1;
	rhsn = n - colon - 1;
	split = (size_t)findtop(rhs, rhsn, '|');
	if (split != (size_t)-1) {
		splitwords(&state.data.rule.prereqs, rhs, split);
		splitwords(&state.data.rule.order_only, rhs + split + 1, rhsn - split - 1);
	} else {
		splitwords(&state.data.rule.prereqs, rhs, rhsn);
	}
	return state;
}

/*unclassified line*/
static struct Node
parseraw(const struct PreLine *line, const char *s)
{
	struct Node state;

	memset(&state, 0, sizeof(state));
	state.kind = NODE_RAW;
	state.loc.line0 = line->line0;
	state.loc.line1 = line->line1;
	state.data.raw.text = xstrndup(s, strlen(s));
	return state;
}

static struct Node
parseline(const struct PreLine *line)
{
	struct Node state;
	struct AssignScan as;
	char *trim;
	size_t n;
	ptrdiff_t colon;

	trim = trimdup(line->text, strlen(line->text));
	n = strlen(trim);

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
		state.data.raw.text = trim;
		return state;
	}
	if (haskw(trim, "ifeq") || haskw(trim, "ifneq") ||
	    haskw(trim, "else") || haskw(trim, "endif")) {
		state = parsecond(line, trim);
		free(trim);
		return state;
	}
	if (haskw(trim, "include") || haskw(trim, "-include")) {
		state = parseinclude(line, trim);
		free(trim);
		return state;
	}

	colon = findtop(trim, n, ':');
	as = findassign(trim, n, 0);
	if (colon >= 0 && as.ok && (size_t)colon < as.pos) {
		state = parseassign(line, trim, n, (size_t)colon + 1, as, 1, (size_t)colon);
		free(trim);
		return state;
	}
	if (colon >= 0) {
		state = parserule(line, trim, n, (size_t)colon);
		free(trim);
		return state;
	}
	if (as.ok) {
		state = parseassign(line, trim, n, 0, as, 0, 0);
		free(trim);
		return state;
	}
	state = parseraw(line, trim);
	free(trim);
	return state;
}

static int
parseblock(const struct Pre *pre, size_t *i, struct NodeList *out)
{
	struct Node state;
	struct Node *last_rule;

	last_rule = 0;
	while (*i < pre->n) {
		struct PreLine *line;
		char *trim;

		line = &pre->v[*i];
		if (line->isrecipe) {
			if (last_rule) {
				last_rule->data.rule.recipes.v = xrealloc(last_rule->data.rule.recipes.v,
				                                          (last_rule->data.rule.recipes.n + 1) * sizeof(last_rule->data.rule.recipes.v[0]));
				last_rule->data.rule.recipes.v[last_rule->data.rule.recipes.n++] =
				    xstrndup(line->text + 1, strlen(line->text + 1));
				last_rule->loc.line1 = line->line1;
				(*i)++;
				continue;
			}
			memmove(line->text, line->text + 1, strlen(line->text + 1) + 1);
		}
		trim = trimdup(line->text, strlen(line->text));
		if (haskw(trim, "else") || haskw(trim, "endif")) {
			free(trim);
			break;
		}
		if (haskw(trim, "ifeq") || haskw(trim, "ifneq")) {
			state = parsecond(line, trim);
			free(trim);
			(*i)++;
			if (parseblock(pre, i, &state.data.cond.thenpart) < 0)
				return -1;
			if (*i < pre->n) {
				struct PreLine *endline;
				char *endtrim;

				endline = &pre->v[*i];
				endtrim = trimdup(endline->text, strlen(endline->text));
				if (haskw(endtrim, "else")) {
					free(endtrim);
					(*i)++;
					if (parseblock(pre, i, &state.data.cond.elsepart) < 0)
						return -1;
					if (*i >= pre->n)
						return -1;
					endline = &pre->v[*i];
					endtrim = trimdup(endline->text, strlen(endline->text));
				}
				if (!haskw(endtrim, "endif")) {
					free(endtrim);
					return -1;
				}
				state.loc.line1 = endline->line1;
				free(endtrim);
				(*i)++;
			} else {
				return -1;
			}
			addnode(out, state);
			last_rule = 0;
			continue;
		}
		free(trim);

		state = parseline(line);
		addnode(out, state);
		if (state.kind == NODE_RULE)
			last_rule = &out->v[out->n - 1];
		else if (state.kind != NODE_BLANK && state.kind != NODE_COMMENT)
			last_rule = 0;
		(*i)++;
	}
	return 0;
}

int
buildast(const char *path, const struct Pre *pre, struct Ast *ast)
{
	size_t i;

	(void)path;
	memset(ast, 0, sizeof(*ast));
	i = 0;
	if (parseblock(pre, &i, (struct NodeList *)ast) < 0)
		return -1;

	return 0;
}

/* pre procces build ast, */
int
parse(const char *path, const char *src, struct Ast *ast)
{
	struct Pre pre;
	int rc;

	(void)src;
	rc = preproc(path, &pre);
	if (rc < 0)
		return rc;
	rc = buildast(path, &pre, ast);
	freepre(&pre);
	return rc;
}

static struct Var *
findvar(struct Env *env, const char *name)
{
	size_t i;

	for (i = 0; i < env->n; i++) {
		if (strcmp(env->v[i].name, name) == 0)
			return &env->v[i];
	}
	return 0;
}

static char *
cat2(const char *a, const char *b)
{
	size_t na, nb;
	char *s;

	na = strlen(a);
	nb = strlen(b);
	s = xmalloc(na + nb + 1);
	memcpy(s, a, na);
	memcpy(s + na, b, nb);
	s[na + nb] = 0;
	return s;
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

static char *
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
		} else {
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

static void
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

static void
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

static void
evalassign(struct Env *env, const struct AssignNode *in)
{
	struct Var *v;
	char *rhs, *joined;

	if (in->tspec)
		return;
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
		joined = cat2(v->val, rhs);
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
	char *a, *b;
	int ok;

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
		out->v = xrealloc(out->v, (out->n + 1) * sizeof(out->v[0]));
		out->v[out->n++] = expandstr(env, in->v[i]);
	}
}

static void
copyrecipes(struct RecipeList *out, const struct RecipeList *in, struct Env *env)
{
	size_t i;

	memset(out, 0, sizeof(*out));
	for (i = 0; i < in->n; i++) {
		out->v = xrealloc(out->v, (out->n + 1) * sizeof(out->v[0]));
		out->v[out->n++] = expandstr(env, in->v[i]);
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
		case NODE_RAW:
			node.data.raw.text = xstrdup(src->data.raw.text);
			break;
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
			evalassign(env, &src->data.assign);
			break;
		case NODE_RULE:
			copywords(&node.data.rule.targets, &src->data.rule.targets, env);
			copywords(&node.data.rule.prereqs, &src->data.rule.prereqs, env);
			copywords(&node.data.rule.order_only, &src->data.rule.order_only, env);
			copyrecipes(&node.data.rule.recipes, &src->data.rule.recipes, env);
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
	rc = evalnodes((const struct NodeList *)ast, (struct NodeList *)out, &env);
	freeenv(&env);
	return rc;
}

static void
freestrs(struct StrList *list)
{
	size_t i;

	for (i = 0; i < list->n; i++)
		free(list->v[i]);
	free(list->v);
}

static void
freerec(struct RecipeList *list)
{
	size_t i;

	for (i = 0; i < list->n; i++)
		free(list->v[i]);
	free(list->v);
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
			freerec(&list->v[i].data.rule.recipes);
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
