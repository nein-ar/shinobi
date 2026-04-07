#ifndef INTERNAL_H
#define INTERNAL_H

#include "shinobi.h"

void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrndup(const char *s, size_t n);
char *xstrdup(const char *s);
void addnode(struct NodeList *list, struct Node node);

#endif
