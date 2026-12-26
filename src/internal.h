#ifndef INTERNAL_H
#define INTERNAL_H

#include "shinobi.h"

/* the shell and flags make uses when the makefile leaves SHELL and .SHELLFLAGS alone; ninja runs each
 * command with these itself, so a recipe line in them needs no wrapper */
#define SHELL_DEFAULT "/bin/sh"
#define SHELLFLAGS_DEFAULT "-c"

struct CallFrame {
	char **args;
	size_t nargs;
	struct CallFrame *next;
};

struct EvalCtx {
	struct Env *env;
	struct RuleSet *out;
	const struct StrList *incdirs; /* the -I directories, for an include that a snippet of eval reads */
	struct CallFrame *call;
	const char *auto_target;
	const struct StrList *auto_prereqs;
	const char *auto_stem;
	const char *auto_first; /* $< when the rule with the recipe is not the first one of the target */
	int errors;
	/* a target the goals do not reach is expanded so its submakes match make, but its errors are not said */
	int quiet;
	int avoid_io;
	struct StrList *side_effects;
	const char *cur_path;
	int cur_line;
	struct StrList exports;
	struct StrList unexports;
	int export_all;
	int secondexp; /* .SECONDEXPANSION has been seen, it reaches the rules after an ifdef too */
	enum ShinMode mode;
};

struct SpecialTargets {
	int posix;
	struct StrList phony;
	char recipeprefix;
	int export_all;
	int secondary; /* .SECONDARY */
	int oneshell; /* .ONESHELL */
	int secondexp; /* .SECONDEXPANSION */
	int silent; /* .SILENT with no prerequisites: no recipe line is echoed */
	struct StrList silenttargets; /* .SILENT with prerequisites: the targets whose recipe lines are not echoed */
};

void *xmalloc(size_t n);
void set_progname(const char *name);
const char *shinprogname(void);
void set_makename(const char *name);
const char *shinmakename(void);
char *absolutename(const char *name);
void warnlikemake(const char *path, int line, const char *msg);
void dielikemake(const char *path, int line, const char *msg, const char *detail);
void *xrealloc(void *p, size_t n);
char *xstrndup(const char *s, size_t n);
char *xstrdup(const char *s);
void arena_init(struct Arena *a, size_t block_size);
void *arena_alloc(struct Arena *a, size_t n);
char *arena_strndup(struct Arena *a, const char *s, size_t n);
char *arena_strdup(struct Arena *a, const char *s);
void arena_free(struct Arena *a);
const char *intern(const char *s);
char *readfile(const char *path);
int loadmakefile(const char *path, char **path_out, char **src_out);

/* the make this claims to be: the version its MAKE_VERSION variable and --version state */
#define SHIN_MAKE_VERSION "4.4.1"
const char *defaultinclude(void);
char *appendassigns(char *src, const struct StrList *assigns);
char *getcwddup(void);
char *joinpath(const char *dir, const char *name);
char *normpath(const char *path);
char *joinstrs(const struct StrList *list, const char *sep);
void addstr(struct StrList *list, const char *s);
int hasword(const struct StrList *list, const char *word);
int targetownedby(const struct Target *t, const char *owner);
int usesub(const struct Graph *graph, size_t idx);
const struct Target *defaulttarget(const struct Graph *graph, const char *owner);
void addnode(struct NodeList *list, struct Node node);
void splitwords(struct StrList *out, const char *s, size_t n);
char *cat3(const char *a, const char *b, const char *c);
void addwords(struct StrList *dest, const struct StrList *src);
void adduniqwords(struct StrList *dest, const struct StrList *src);
void addrecipe(struct RecipeList *dest, const char *raw);
void takerecipeprefix(struct Recipe *r, const char *raw, const char **sp);
void addrecipes(struct RecipeList *dest, const struct RecipeList *src);
void freestrs(struct StrList *list);
void freerecipes(struct RecipeList *list);
void freesubmake(struct SubMake *sm);
void copysubmake(struct SubMake *dst, const struct SubMake *src);
int parsesubmake(struct SubMake *dst, const char *cmd);
int unrollfor(struct StrList *cmds, const char *body);
void envsetvar(struct Env *env, const char *name, char *val, int simple, enum Origin origin,
               int exported);
void envdelvar(struct Env *env, const char *name);
void copyinherited(struct Env *dst, const struct Env *src);
char *envvarnames(const struct Env *env);
struct Target *findtarget(struct Graph *graph, const char *name);
const struct Target *findctarget(const struct Graph *graph, const char *name);
struct Target *gettarget(struct Graph *graph, const char *name, int *added);
void reindexgraph(struct Graph *graph);
const char *firstprereq(const struct Target *t);
char *joinallprereqs(const struct Target *t, const char *sep);
char *newerprereqs(const char *target, const struct StrList *prereqs, char part);
size_t totalprereqs(const struct Target *t);
void initspecialtargets(struct SpecialTargets *targets);
void updatespecialassign(struct SpecialTargets *targets, const char *lhs, const char *rhs);
int handlespecialrule(struct SpecialTargets *targets, const struct RuleNode *rule);

struct Var *findvar(struct Env *env, const char *name);
char *expandstr(struct EvalCtx *ctx, const char *s);
char *autopart(const char *val, char kind);
char stemref(const char *s, size_t *len);
void evalerr(struct EvalCtx *ctx, const char *msg, const char *detail);
void seedenv(struct Env *env, int posix, int envoverride, int nobuiltinvars, enum ShinMode mode);
void freeenv(struct Env *env);
void copyenv(struct Env *dst, const struct Env *src);
void envdelta(struct Env *delta, struct Env *global, const struct Env *full);
void envmerge(struct Env *dst, const struct Env *global, const struct Env *delta);
const struct Env *graphtargetenv(const struct Graph *graph, const struct Target *t, struct Env *buf);
void evalassign(struct EvalCtx *ctx, const struct AssignNode *in);
int makeflagsset(struct Env *env, const char *letters);
void dropbuiltinvars(struct Env *env);

char *fnwildcard(const char *patterns);
char *fnshell(const char *cmd);
char *fnfilter(const char *patterns, const char *text);
char *fnfilterout(const char *patterns, const char *text);
char *fnfindstring(const char *find, const char *in);
char *fnaddprefix(const char *prefix, const char *names);
char *fnaddsuffix(const char *suffix, const char *names);
char *fnjoin(const char *list1, const char *list2);
char *fnstrip(const char *text);
char *fnsort(const char *text);
char *fninfo(struct EvalCtx *ctx, const char *args);
char *fnwarning(struct EvalCtx *ctx, const char *args);
char *fnerror(struct EvalCtx *ctx, const char *args);
char *fnorigin(struct EvalCtx *ctx, const char *args);
char *fnfile(struct EvalCtx *ctx, const char *args);
char *fnvalue(struct EvalCtx *ctx, const char *args);
char *fnflavor(struct EvalCtx *ctx, const char *args);
char *fnintcmp(struct EvalCtx *ctx, const char *args);
char *fnlet(struct EvalCtx *ctx, const char *args);
char *fnnotdir(const char *names);
char *fndir(const char *names);
char *fnbasename(const char *names);
char *fnsuffix(const char *names);
char *fnsubst(const char *from, const char *to, const char *text);
char *fnpatsubst(const char *pattern, const char *replacement, const char *text);
char *fnif(struct EvalCtx *ctx, const char *args);
char *fnand(struct EvalCtx *ctx, const char *args);
char *fnor(struct EvalCtx *ctx, const char *args);
char *fnwords(const char *text);
char *fnword(const char *n, const char *list);
char *fnwordlist(const char *s, const char *e, const char *list);
char *fnfirstword(const char *list);
char *fnlastword(const char *list);
char *fnrealpath(const char *path);
char *fnabspath(const char *path);

char *fncall(struct EvalCtx *ctx, const char *args);
char *fnforeach(struct EvalCtx *ctx, const char *args);
char *fneval(struct EvalCtx *ctx, const char *args);
int evalsnippet(struct EvalCtx *ctx, const char *path, const char *src);

const char *shinmode_name(enum ShinMode mode);
int shinmode_parse(const char *s, enum ShinMode *out);

#endif
