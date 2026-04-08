#ifndef INTERNAL_H
#define INTERNAL_H

#include "shinobi.h"

void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrndup(const char *s, size_t n);
char *xstrdup(const char *s);
void addnode(struct NodeList *list, struct Node node);
void splitwords(struct StrList *out, const char *s, size_t n);
char *cat3(const char *a, const char *b, const char *c);
void freestrs(struct StrList *list);
void freerecipes(struct RecipeList *list);

char *fnwildcard(const char *patterns);

#endif
