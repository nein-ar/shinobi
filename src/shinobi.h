#ifndef SHINOBI_H
#define SHINOBI_H

#include <stddef.h>

/* -M flag: controls the makefile dialect accepted at eval time */
enum ShinMode {
	MODE_GNU = 0,
	MODE_POSIX_2024,
	MODE_POSIX_2008,
};

/*
 * types
 * PreLine: one preprocessed line with source location
 * Pre: flattened preprocessed makefile input
 * Node: one parsed syntax node
 * Ast: parsed nodes in source order with nested cond blocks
 */

struct ArenaBlock;

struct Arena {
	struct ArenaBlock *head;
	size_t block_size;
};

enum NodeKind {
	NODE_BLANK,
	NODE_COMMENT,
	NODE_ASSIGN,
	NODE_RULE,
	NODE_INCLUDE,
	NODE_COND,
	NODE_EXPORT,
	NODE_VPATH,
	NODE_RAW,
};

enum AssignOp {
	ASSIGN_EQ,
	ASSIGN_PLUS_EQ,
	ASSIGN_DCOLON_EQ,
	ASSIGN_COLON_EQ,
	ASSIGN_COLON3_EQ,
	ASSIGN_QMARK_EQ,
	ASSIGN_BANG_EQ,
};

enum Origin {
	ORIGIN_DEFAULT,
	ORIGIN_ENV,
	ORIGIN_FILE,
	ORIGIN_ENV_OVERRIDE,
	ORIGIN_COMMAND,
	ORIGIN_OVERRIDE,
	ORIGIN_AUTOMATIC, /* bound by let, which origin reports as automatic */
};

enum CondKind {
	COND_IFEQ,
	COND_IFNEQ,
	COND_IFDEF,
	COND_IFNDEF,
	COND_ELSE,
	COND_ENDIF,
};

struct SrcLoc {
	int line0;
	int line1;
};

struct PreLine {
	char *path;
	char *text;
	int line0;
	int line1;
	int isrecipe;
	int inlined; /* an include whose text the preprocessor already read in */
	char recipeprefix;
};

struct StrList {
	char **v;
	size_t n;
	size_t cap;
};

struct Pre {
	struct PreLine *v;
	size_t n;
	const struct StrList *incdirs; /* the -I directories, searched for an include after its own place */
};

struct SubMake {
	char *makeprog;
	char *dir;
	char *makefile;
	struct StrList assigns;
	struct StrList flags;
	struct StrList goals;
};

struct Recipe {
	char *body;
	char *prefix; /* the @ - + characters the line began with, a .ONESHELL script keeps them after its first line */
	char *where; /* file:line of the line: make names it when the line fails. 0 for text no makefile line gave */
	int silent;
	int ignore;
	int recursive;
	int submake;
	struct SubMake sm;
};

struct RecipeList {
	struct Recipe *v;
	size_t n;
	size_t cap;
};

struct AssignNode {
	char *lhs;
	char *rhs;
	enum AssignOp op;
	enum Origin origin;
	int exported;
	int private;
	int define_block;
	int tspec;
	struct StrList targets;
};

struct RuleNode {
	struct StrList targets;
	char *target_pattern;
	struct StrList prereqs;
	struct StrList order_only;
	struct RecipeList recipes;
	int empty; /* a ; with nothing after it */
	int dcolon;
	int secondexp; /* prereqs are expanded again per target, after .SECONDEXPANSION */
};

struct IncludeNode {
	int optional;
	int sinclude;
	int inlined; /* read in already: only its rules may make it */
	char *path;
};

struct RawNode {
	char *text;
};

struct ExportNode {
	int all;
	int exported;
	int undefine; /* "undefine NAMES": the names are variables to drop, not to export */
	struct StrList names;
};

struct Node;

struct NodeList {
	struct Node *v;
	size_t n;
	size_t cap;
};

struct CondNode {
	enum CondKind kind;
	char *arg1;
	char *arg2;
	char *raw;
	struct NodeList thenpart;
	struct NodeList elsepart;
};

struct Node {
	enum NodeKind kind;
	struct SrcLoc loc;
	union StmtData {
		struct AssignNode assign;
		struct RuleNode rule;
		struct IncludeNode include;
		struct CondNode cond;
		struct ExportNode export;
		struct RawNode raw;
	} data;
};

struct Ast {
	struct Node *v;
	size_t n;
	size_t cap;
	struct Arena arena;
};

struct RuleSet {
	struct AssignNode *vars;
	size_t nvars;
	struct AssignNode *tvars;
	size_t ntvars;
	struct RuleNode *rules;
	size_t nrules;
	struct RecipeList defaultrule;
	struct StrList phony;
	struct StrList vpaths; /* each vpath directive as it was written, in order */
	int export_all;
	struct StrList unexports; /* named by unexport, the graph marks them so recipes do not inherit them */
	struct StrList pending; /* missing includes: the runner makes those a rule makes, then shin reads them */
	struct StrList pendingerr; /* per pending entry: empty if optional, else r and the error for a missing include */
	int secondary;
	int oneshell;
	int silent; /* .SILENT with no prerequisites, or -s: no recipe line is echoed */
	int touch; /* -t: a recipe that is not of + lines is a touch of its target, as make does */
	struct StrList silenttargets; /* .SILENT with prerequisites: their recipe lines are not echoed */
	int posix;
	int envoverride;
	int nobuiltinrules; /* -r: no implicit rules, no suffix list */
	int nobuiltinvars; /* -R: no default variables, which implies -r */
};

struct Var {
	const char *name; /* interned */
	char *val;
	int simple;
	enum Origin origin;
	int exported;
	int unexported; /* named by unexport: a recipe must not inherit it from the process */
	int busy; /* being expanded, catches self reference */
	int private; /* set by a private target-specific assignment: prerequisites do not see the value */
	char *privval; /* the value prerequisites inherit instead, NULL when they inherit none */
	int privsimple;
};

struct EnvIndexEnt;

struct Env {
	struct Var *v;
	size_t n;
	size_t cap;
	struct EnvIndexEnt *varindex;
	size_t nvarindex;
	size_t cap_varindex;
};

struct Target {
	const char *name; /* interned */
	char *owner;
	struct StrList prereqs;
	struct StrList impprereqs;
	char *recipefirst; /* $< of the rule that gives the recipe; 0 when that rule has no prerequisites */
	char *stem; /* $* of the rule that gives the recipe, 0 when the name has no known suffix */
	struct StrList order_only;
	struct RecipeList recipes;
	struct Env env;
	int dcolon;
	int defined;
	int phony;
	int wanted;
	int norule; /* given an empty recipe: none is searched for */
	int commands; /* a rule gave it commands, even ones that expand to nothing */
	int implicit; /* made by a pattern rule, not written in the makefile */
};

struct SubGraph;
struct GraphIndexEnt;

struct Graph {
	struct Target *v;
	size_t n;
	struct GraphIndexEnt *targetindex;
	size_t ntargetindex;
	size_t cap_targetindex;
	struct SubGraph *subs;
	size_t nsubs;
	int secondary;
	int oneshell;
	int silent; /* no recipe line is echoed: .SILENT with no prerequisites, or -s */
	int touch; /* -t: a recipe that is not of + lines is a touch of its target, as make does */
	struct StrList silenttargets; /* the targets named by .SILENT, whose recipe lines are not echoed */
	struct StrList phony; /* the names of .PHONY: a phony prerequisite needs no rule, as make has it */
	struct Env env; /* the global env, shared by every target that does not keep its own */
	char *shell; /* SHELL and .SHELLFLAGS as the makefile leaves them, each recipe line runs as shell flags line */
	char *shellflags;
};

struct SubGraph {
	char *cwd;
	char *prefix;
	char *makefile;
	struct StrList parents;
	struct StrList pendingerr;
	struct StrList pending;
	struct StrList envassigns;
	struct StrList assigns;
	struct StrList evals; /* -E texts, then the MAKEFILES includes: read before the makefile, as make reads them */
	struct StrList flags;
	struct StrList goals;
	struct Graph graph;
	enum ShinMode mode;
	int wanted;
};

void freepre(struct Pre *pre);
int buildast(const char *path, const struct Pre *pre, struct Ast *ast, enum ShinMode mode);
int eval(const char *path, const struct Ast *ast, const struct Ast *pre, int envoverride, int nobuiltinrules, int nobuiltinvars, enum ShinMode mode, const struct StrList *incdirs, struct RuleSet *out);
int parse(const char *path, const char *src, struct Ast *ast, enum ShinMode mode, const struct StrList *incdirs);
/* the -I directories of a subgraph, read from its flags, into out (the caller frees it) */
void subgraphincdirs(const struct SubGraph *sg, struct StrList *out);
void freeast(struct Ast *ast);
void freeruleset(struct RuleSet *ruleset);
int buildgraph(const struct RuleSet *ruleset, const struct StrList *goals, struct Graph *graph, enum ShinMode mode);
int expandgraph(struct Graph *graph, enum ShinMode mode);
void freegraph(struct Graph *graph);
int buildsubgraph(struct SubGraph *sg);
int printmakeflags(const struct SubGraph *sg);
void freesubgraph(struct SubGraph *sg);

#endif
