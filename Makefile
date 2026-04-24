.POSIX: 
PREFIX = /usr
DESTDIR =
BINDIR = $(DESTDIR)$(PREFIX)/bin

BIN = shin
SRCS =  cli/main.c \
	src/parse.c \
	src/eval/eval.c \
	src/eval/dollar.c \
	src/graph/graph.c \
	src/graph/subgraph.c \
	src/posix.c \
	src/targets.c \
	src/gnu/pattern.c \
	backends/ninja.c \
	backends/graphviz.c \
	backends/compcmd.c \
	src/util.c \
	src/submake.c \
	src/gnu/functions.c 

FMTSRCS = $(SRCS) \
	  src/shinobi.h \
	  src/internal.h \
	  src/posix.h \
	  src/gnu/pattern.h \
	  backends/ninja.h \
	  backends/graphviz.h \
	  backends/compcmd.h

OBJS = $(SRCS:.c=.o)

CC = clang
CFLAGS = -O2 -Wall -Wextra -pedantic -Isrc -Ibackends
CPPFLAGS =
LDFLAGS = -static

all: $(BIN)

.SUFFIXES: .c .o

.c.o:
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) -o $(BIN) $(OBJS) $(LDLIBS)

fmt:
	clang-format -i $(FMTSRCS)

test: $(BIN)
	tests/shintest.sh

install: $(BIN)
	install -d $(BINDIR)
	install -m 755 $(BIN) $(BINDIR)/$(BIN)

clean:
	rm -f $(BIN) $(OBJS)
