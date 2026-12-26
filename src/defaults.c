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

/* the variables make itself defines, which -R keeps: MAKE, SHELL and .SHELLFLAGS. */
static const char *const keptbyr[] = {"MAKE", "SHELL", ".SHELLFLAGS", 0};

/* -R in the MAKEFLAGS a makefile sets drops the builtin variables from that point on, as make does. */
void
dropbuiltinvars(struct Env *env)
{
	struct StrList names;
	size_t i, k, j;
	int kept;

	memset(&names, 0, sizeof(names));
	for (i = 0; i < env->n; i++) {
		if (env->v[i].origin != ORIGIN_DEFAULT)
			continue;
		kept = 0;
		for (j = 0; keptbyr[j]; j++) {
			if (strcmp(env->v[i].name, keptbyr[j]) == 0)
				kept = 1;
		}
		if (!kept)
			addstr(&names, env->v[i].name);
	}
	for (k = 0; k < names.n; k++)
		envdelvar(env, names.v[k]);
	freestrs(&names);
}

static void
seeddefaults(struct Env *env, const struct DefaultVar *vars)
{
	size_t i;

	for (i = 0; vars[i].name; i++)
		envsetvar(env, vars[i].name, xstrdup(vars[i].val), 0, ORIGIN_DEFAULT, 0);
}

/* posix default inference rules in both 08 and 24 */
#define IMPRULES_POSIX_COMMON \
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
	IMPRULES_POSIX_COMMON \
	".f:\n" \
	"\t$(FC) $(FFLAGS) $(LDFLAGS) -o $@ $<\n" \
	".c.o:\n" \
	"\t$(CC) $(CFLAGS) -c $<\n" \
	".f.o:\n" \
	"\t$(FC) $(FFLAGS) -c $<\n"

#define IMPRULES_POSIX_2024 \
	".SUFFIXES: .o .c .y .l .sh\n" \
	IMPRULES_POSIX_COMMON \
	".c.o:\n" \
	"\t$(CC) $(CFLAGS) -c $<\n"

#define IMPRULES_GNU \
	".SUFFIXES: .out .a .ln .o .c .cc .C .cpp .p .f .F .m .r .y .l .ym .yl .s .S .mod .sym .def .h .info .dvi .tex .texinfo .texi .txinfo .w .ch .web .sh .elc .el\n" \
	".c:\n" \
	"\t$(LINK.c) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	".sh:\n" \
	"\tcp $< $@\n" \
	"\tchmod a+x $@\n" \
	".y.o:\n" \
	"\t$(YACC.y) $<\n" \
	"\t$(COMPILE.c) y.tab.c\n" \
	"\trm -f y.tab.c\n" \
	"\tmv y.tab.o $@\n" \
	".l.o:\n" \
	"\t$(LEX.l) $<\n" \
	"\t$(COMPILE.c) lex.yy.c\n" \
	"\trm -f lex.yy.c\n" \
	"\tmv lex.yy.o $@\n" \
	".y.c:\n" \
	"\t$(YACC.y) $<\n" \
	"\tmv y.tab.c $@\n" \
	".l.c:\n" \
	"\t$(LEX.l) $< > $@\n" \
	".f:\n" \
	"\t$(LINK.f) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	".c.o:\n" \
	"\t$(COMPILE.c) $(OUTPUT_OPTION) $<\n" \
	".f.o:\n" \
	"\t$(COMPILE.f) $(OUTPUT_OPTION) $<\n"

#define IMPPATRULES_GNU \
	"%: %.o\n" \
	"\t$(LINK.o) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%: %.c\n" \
	"\t$(LINK.c) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.c\n" \
	"\t$(COMPILE.c) $(OUTPUT_OPTION) $<\n" \
	"%: %.cc\n" \
	"\t$(LINK.cc) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.cc\n" \
	"\t$(COMPILE.cc) $(OUTPUT_OPTION) $<\n" \
	"%: %.C\n" \
	"\t$(LINK.C) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.C\n" \
	"\t$(COMPILE.C) $(OUTPUT_OPTION) $<\n" \
	"%: %.cpp\n" \
	"\t$(LINK.cpp) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.cpp\n" \
	"\t$(COMPILE.cpp) $(OUTPUT_OPTION) $<\n" \
	"%: %.p\n" \
	"\t$(LINK.p) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.p\n" \
	"\t$(COMPILE.p) $(OUTPUT_OPTION) $<\n" \
	"%: %.f\n" \
	"\t$(LINK.f) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.f\n" \
	"\t$(COMPILE.f) $(OUTPUT_OPTION) $<\n" \
	"%: %.F\n" \
	"\t$(LINK.F) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.F\n" \
	"\t$(COMPILE.F) $(OUTPUT_OPTION) $<\n" \
	"%.f: %.F\n" \
	"\t$(PREPROCESS.F) $(OUTPUT_OPTION) $<\n" \
	"%: %.m\n" \
	"\t$(LINK.m) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.m\n" \
	"\t$(COMPILE.m) $(OUTPUT_OPTION) $<\n" \
	"%: %.r\n" \
	"\t$(LINK.r) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.r\n" \
	"\t$(COMPILE.r) $(OUTPUT_OPTION) $<\n" \
	"%.f: %.r\n" \
	"\t$(PREPROCESS.r) $(OUTPUT_OPTION) $<\n" \
	"%: %.s\n" \
	"\t$(LINK.s) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.s\n" \
	"\t$(COMPILE.s) -o $@ $<\n" \
	"%: %.S\n" \
	"\t$(LINK.S) $^ $(LOADLIBES) $(LDLIBS) -o $@\n" \
	"%.o: %.S\n" \
	"\t$(COMPILE.S) -o $@ $<\n" \
	"%.s: %.S\n" \
	"\t$(PREPROCESS.S) $< > $@\n"

static int
loadimprules(struct SufRules *rules, const char *src)
{
	struct Ast ast;
	size_t i;
	int rc;

	rc = parse("<built-in-rules>", src, &ast, MODE_GNU, 0);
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
		(void)collectsufrule(rules, &node->data.rule, 1);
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

	rc = parse("<built-in-pattern-rules>", src, &ast, MODE_GNU, 0);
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
seedenv(struct Env *env, int isposix, int envoverride, int nobuiltinvars, enum ShinMode mode)
{
	char *cwd;
	size_t i;
	static const struct DefaultVar makeinternal[] = {
		{"SHELL", SHELL_DEFAULT},
		{".SHELLFLAGS", SHELLFLAGS_DEFAULT},
		{0, 0},
	};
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
		{"CC", "c99"},
		{"FC", "fort77"},
		{"FFLAGS", "-O1"},
		{0, 0},
	};
	static const struct DefaultVar gnu[] = {
		{"CC", "cc"},
		{"CXX", "c++"},
		{"CPP", "$(CC) -E"},
		{"FC", "fort77"},
		{"FFLAGS", ""},
		{"PC", "pc"},
		{"OBJC", "cc"},
		{"AR", "ar"},
		{"ARFLAGS", "-rv"},
		{"RANLIB", "ranlib"},
		{"AS", "as"},
		{"GET", "get"},
		{"GFLAGS", ""},
		{"LD", "ld"},
		{"LDFLAGS", ""},
		{"OUTPUT_OPTION", "-o $@"},
		{"COMPILE.c", "$(CC) $(CFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -c"},
		{"LINK.c", "$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) $(TARGET_ARCH)"},
		{"COMPILE.cc", "$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -c"},
		{"LINK.cc", "$(CXX) $(CXXFLAGS) $(CPPFLAGS) $(LDFLAGS) $(TARGET_ARCH)"},
		{"COMPILE.C", "$(COMPILE.cc)"},
		{"LINK.C", "$(LINK.cc)"},
		{"COMPILE.cpp", "$(COMPILE.cc)"},
		{"LINK.cpp", "$(LINK.cc)"},
		{"COMPILE.p", "$(PC) $(PFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -c"},
		{"LINK.p", "$(PC) $(PFLAGS) $(CPPFLAGS) $(LDFLAGS) $(TARGET_ARCH)"},
		{"COMPILE.f", "$(FC) $(FFLAGS) $(TARGET_ARCH) -c"},
		{"LINK.f", "$(FC) $(FFLAGS) $(LDFLAGS) $(TARGET_ARCH)"},
		{"COMPILE.F", "$(FC) $(FFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -c"},
		{"LINK.F", "$(FC) $(FFLAGS) $(CPPFLAGS) $(LDFLAGS) $(TARGET_ARCH)"},
		{"PREPROCESS.F", "$(FC) $(FFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -F"},
		{"COMPILE.m", "$(OBJC) $(OBJCFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -c"},
		{"LINK.m", "$(OBJC) $(OBJCFLAGS) $(CPPFLAGS) $(LDFLAGS) $(TARGET_ARCH)"},
		{"COMPILE.r", "$(FC) $(FFLAGS) $(RFLAGS) $(TARGET_ARCH) -c"},
		{"LINK.r", "$(FC) $(FFLAGS) $(RFLAGS) $(LDFLAGS) $(TARGET_ARCH)"},
		{"PREPROCESS.r", "$(FC) $(FFLAGS) $(RFLAGS) $(TARGET_ARCH) -F"},
		{"COMPILE.s", "$(AS) $(ASFLAGS) $(TARGET_MACH)"},
		{"LINK.s", "$(CC) $(ASFLAGS) $(LDFLAGS) $(TARGET_MACH)"},
		{"COMPILE.S", "$(CC) $(ASFLAGS) $(CPPFLAGS) $(TARGET_MACH) -c"},
		{"LINK.S", "$(CC) $(ASFLAGS) $(CPPFLAGS) $(LDFLAGS) $(TARGET_MACH)"},
		{"PREPROCESS.S", "$(CPP) $(CPPFLAGS)"},
		{"LINK.o", "$(CC) $(LDFLAGS) $(TARGET_ARCH)"},
		{"LEX.l", "$(LEX) $(LFLAGS) -t"},
		{"YACC.y", "$(YACC) $(YFLAGS)"},
		{"LEX", "lex"},
		{"LFLAGS", ""},
		{"SCCSFLAGS", ""},
		{"SCCSGETFLAGS", "-s"},
		{"YACC", "yacc"},
		{"YFLAGS", ""},
		/* we claim to be the latest version of make. the name MAKE_VERSION rather than
		 * a tool prefixed one is kept so a bsd make can add a similar one */
		{"MAKE_VERSION", SHIN_MAKE_VERSION},
		{"RM", "rm -f"},
		{"TEX", "tex"},
		{"TEXI2DVI", "texi2dvi"},
		{0, 0},
	};

	/* make itself defines these, so -R keeps them, as the reference make does */
	seeddefaults(env, makeinternal);
	/* MAKE is the name this program was invoked by, so a recipe runs the same program again */
	envsetvar(env, "MAKE", xstrdup(shinmakename()), 0, ORIGIN_DEFAULT, 0);
	if (nobuiltinvars) {
		/* -R drops the other default variables, the environment is still imported below */
	} else if (mode == MODE_POSIX_2024) {
		seeddefaults(env, posix);
		seeddefaults(env, posix2024);
	} else if (mode == MODE_POSIX_2008) {
		seeddefaults(env, posix);
		seeddefaults(env, posix2008);
	} else {
		seeddefaults(env, gnu);
		if (isposix) {
			/* GNU make keeps the whole gnu variable set under .POSIX
			 * then replaces only defaults for variables specifically specified
			 * by posix */
			seeddefaults(env, posix);
			seeddefaults(env, posix2008);
		}
	}
	if (mode != MODE_POSIX_2024 && mode != MODE_POSIX_2008) {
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
		/* the shell of recipes comes from the makefile, never from the shell the user is logged in with */
		if (strcmp(name, "SHELL") == 0) {
			free(name);
			continue;
		}
		/* env vars are recursive */
		envsetvar(env, name, xstrdup(eq + 1), 0,
		          envoverride ? ORIGIN_ENV_OVERRIDE : ORIGIN_ENV, 0);
		free(name);
	}
}

void
imprules(struct SufRules *rules, enum ShinMode mode)
{
	const char *src;

	if (mode == MODE_POSIX_2024)
		src = IMPRULES_POSIX_2024;
	else if (mode == MODE_POSIX_2008)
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
