#include "posix.h"
#include "gnu/pattern.h"

#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char **environ;

struct DefaultVar {
	const char *name;
	const char *val;
};

static void
seeddefaults(struct Env *env, const struct DefaultVar *vars)
{
	size_t i;

	for (i = 0; vars[i].name; i++)
		envsetvar(env, vars[i].name, xstrdup(vars[i].val), 1, ORIGIN_DEFAULT, 0);
}

/* rules shared by all dialects except the .c.o rule, which differs */
#define IMPRULES_COMMON \
	".c:\n" \
	"\t$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $<\n" \
	".sh:\n" \
	"\tcp $< $@\n" \
	"\tchmod a+x $@\n" \
	".y.o:\n" \
	"\t$(YACC) $(YFLAGS) $<\n" \
	"\t$(CC) $(CPPFLAGS) $(CFLAGS) -c y.tab.c\n" \
	"\trm -f y.tab.c\n" \
	"\tmv y.tab.o $@\n" \
	".l.o:\n" \
	"\t$(LEX) $(LFLAGS) $<\n" \
	"\t$(CC) $(CPPFLAGS) $(CFLAGS) -c lex.yy.c\n" \
	"\trm -f lex.yy.c\n" \
	"\tmv lex.yy.o $@\n" \
	".y.c:\n" \
	"\t$(YACC) $(YFLAGS) $<\n" \
	"\tmv y.tab.c $@\n" \
	".l.c:\n" \
	"\t$(LEX) $(LFLAGS) $<\n" \
	"\tmv lex.yy.c $@\n"

/* posix 2008 includes fortran; posix 2024 dropped it */
#define IMPRULES_POSIX_2008 \
	".SUFFIXES: .o .c .f .y .l .sh\n" \
	IMPRULES_COMMON \
	".f:\n" \
	"\t$(FC) $(FFLAGS) $(LDFLAGS) -o $@ $<\n" \
	".c.o:\n" \
	"\t$(CC) $(CFLAGS) -c $<\n" \
	".f.o:\n" \
	"\t$(FC) $(FFLAGS) -c $<\n"

#define IMPRULES_POSIX_2024 \
	".SUFFIXES: .o .c .y .l .sh\n" \
	IMPRULES_COMMON \
	".c.o:\n" \
	"\t$(CC) $(CFLAGS) -c $<\n"

#define IMPRULES_GNU \
	".SUFFIXES: .o .c .f .y .l .sh\n" \
	IMPRULES_COMMON \
	".f:\n" \
	"\t$(FC) $(FFLAGS) $(LDFLAGS) -o $@ $<\n" \
	".c.o:\n" \
	"\t$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<\n" \
	".f.o:\n" \
	"\t$(FC) $(FFLAGS) -c -o $@ $<\n"

#define IMPPATRULES_GNU \
	"%: %.o\n" \
	"\t$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%: %.c\n" \
	"\t$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.c\n" \
	"\t$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<\n" \
	"%: %.cc\n" \
	"\t$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.cc\n" \
	"\t$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<\n" \
	"%: %.C\n" \
	"\t$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.C\n" \
	"\t$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<\n" \
	"%: %.cpp\n" \
	"\t$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.cpp\n" \
	"\t$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<\n" \
	"%: %.p\n" \
	"\t$(FC) $(FFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.p\n" \
	"\t$(FC) $(FFLAGS) -c -o $@ $<\n" \
	"%: %.f\n" \
	"\t$(FC) $(FFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.f\n" \
	"\t$(FC) $(FFLAGS) -c -o $@ $<\n" \
	"%: %.F\n" \
	"\t$(FC) $(FFLAGS) $(CPPFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.F\n" \
	"\t$(FC) $(CPPFLAGS) $(FFLAGS) -c -o $@ $<\n" \
	"%.f: %.F\n" \
	"\t$(FC) $(CPPFLAGS) $(FFLAGS) -o $@ -c $<\n" \
	"%: %.m\n" \
	"\t$(OBJC) $(OBJCFLAGS) $(CPPFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.m\n" \
	"\t$(OBJC) $(CPPFLAGS) $(OBJCFLAGS) -c -o $@ $<\n" \
	"%: %.r\n" \
	"\t$(FC) $(FFLAGS) $(RFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.r\n" \
	"\t$(FC) $(FFLAGS) $(RFLAGS) -c -o $@ $<\n" \
	"%.f: %.r\n" \
	"\t$(FC) $(FFLAGS) $(RFLAGS) -F $< > $@\n" \
	"%: %.s\n" \
	"\t$(AS) $(ASFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.s\n" \
	"\t$(AS) $(ASFLAGS) -o $@ $<\n" \
	"%: %.S\n" \
	"\t$(CC) $(ASFLAGS) $(CPPFLAGS) $(LDFLAGS) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.S\n" \
	"\t$(CC) $(ASFLAGS) $(CPPFLAGS) -c -o $@ $<\n" \
	"%.s: %.S\n" \
	"\t$(CC) $(ASFLAGS) $(CPPFLAGS) -E $< > $@\n"

static int
loadimprules(struct SufRules *rules, const char *src)
{
	struct Ast ast;
	size_t i;
	int rc;

	rc = parse("<built-in-rules>", src, &ast, MODE_GNU);
	if (rc < 0)
		return -1;
	for (i = 0; i < ast.n; i++) {
		struct Node *node = &ast.v[i];

		if (node->kind != NODE_RULE)
			continue;
		if (issufrule(&node->data.rule)) {
			addsufs(&rules->active, &node->data.rule.prereqs);
			continue;
		}
		(void)collectsufrule(rules, &node->data.rule);
	}
	freeast(&ast);
	return 0;
}

static int
loadimppatrules(struct PatRules *rules, const char *src)
{
	struct Ast ast;
	size_t i;
	int rc;

	rc = parse("<built-in-pattern-rules>", src, &ast, MODE_GNU);
	if (rc < 0)
		return -1;
	for (i = 0; i < ast.n; i++) {
		struct Node *node = &ast.v[i];

		if (node->kind != NODE_RULE)
			continue;
		collectpat(rules, &node->data.rule, 1);
	}
	freeast(&ast);
	return 0;
}

void
seedenv(struct Env *env, int isposix, int envoverride, enum ShinMode mode)
{
	char *cwd;
	size_t i;
	static const struct DefaultVar posix[] = {
		{"AR", "ar"},
		{"ARFLAGS", "-rv"},
		{"YACC", "yacc"},
		{"YFLAGS", ""},
		{"LEX", "lex"},
		{"LFLAGS", ""},
		{"LDFLAGS", ""},
		/* even though posix specifies it like '-O 1', gcc and clang dont seem to like that*/
		{"CFLAGS", "-O1"},
		{0, 0},
	};
	static const struct DefaultVar posix2024[] = {
		{"CC", "c17"},
		{0, 0},
	};
	static const struct DefaultVar posix2008[] = {
		{"MAKE", "make"},
		{"CC", "c99"},
		{"FC", "fort77"},
		{"FFLAGS", "-O1"},
		{0, 0},
	};
	static const struct DefaultVar gnu[] = {
		{"CC", "cc"},
		{"CFLAGS", ""},
		{"CXX", "c++"},
		{"CPP", "$(CC) -E"},
		{"FC", "fort77"},
		{"FFLAGS", ""},
		{"AR", "ar"},
		{"ARFLAGS", "-rv"},
		{"RANLIB", "ranlib"},
		{"AS", "as"},
		{"GET", "get"},
		{"GFLAGS", ""},
		{"LD", "ld"},
		{"LDFLAGS", ""},
		{"LEX", "lex"},
		{"LFLAGS", ""},
		{"SCCSFLAGS", ""},
		{"SCCSGETFLAGS", "-s"},
		{"YACC", "yacc"},
		{"YFLAGS", ""},
		{"SHELL", "/bin/sh"},
		{"MAKE", "make"},
		/* we lie about being the latest version of gnu make. i think it's
		 * kinda selfish they made this be MAKE_VERSION instead of GMAKE_VERSION,
		 * what if bsd make wanted to add a similar one? */
		{"MAKE_VERSION", "4.4.1"},
		{"RM", "rm -f"},
		{0, 0},
	};

	if (mode == MODE_POSIX_2024) {
		seeddefaults(env, posix);
		seeddefaults(env, posix2024);
	} else if (mode == MODE_POSIX_2008 || isposix) {
		seeddefaults(env, posix);
		seeddefaults(env, posix2008);
	} else {
		seeddefaults(env, gnu);
		cwd = getcwddup();
		/*TODO: do this properly, this only expands at evaluation time,
		 * unsure about behaviour under directory change condition or
		 * in submakes. should work for most simple cases. */
		envsetvar(env, "CURDIR", cwd, 1, ORIGIN_FILE, 0);
	}
	for (i = 0; environ && environ[i]; i++) {
		const char *eq;
		char *name;

		eq = strchr(environ[i], '=');
		if (!eq || eq == environ[i])
			continue;
		name = xstrndup(environ[i], (size_t)(eq - environ[i]));
		if (mode == MODE_POSIX_2008 && strcmp(name, "CURDIR") == 0) {
			free(name);
			continue;
		}
		envsetvar(env, name, xstrdup(eq + 1), 1,
		          envoverride ? ORIGIN_ENV_OVERRIDE : ORIGIN_ENV, 0);
		free(name);
	}
}

void
imprules(struct SufRules *rules, int posix, enum ShinMode mode)
{
	const char *src;

	if (mode == MODE_POSIX_2024)
		src = IMPRULES_POSIX_2024;
	else if (mode == MODE_POSIX_2008 || posix)
		src = IMPRULES_POSIX_2008;
	else
		src = IMPRULES_GNU;
	if (loadimprules(rules, src) < 0) {
		fprintf(stderr, "failed to load built-in implicit rules\n");
		exit(1);
	}
}

int
imppatrules(struct PatRules *rules, enum ShinMode mode)
{
	if (mode != MODE_GNU)
		return 0;
	return loadimppatrules(rules, IMPPATRULES_GNU);
}
