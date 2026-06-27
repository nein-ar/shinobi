.POSIX:
PREFIX = /usr
DESTDIR =
BINDIR = $(DESTDIR)$(PREFIX)/bin
MANDIR = $(DESTDIR)$(PREFIX)/share/man/man1

BIN = shin
RUNNERBIN = tests/runner/runner
HELPERBIN = tests/runner/testhelper
SRCS =  cli/main.c \
	src/parse.c \
	src/eval/eval.c \
	src/eval/dollar.c \
	src/graph/graph.c \
	src/graph/subgraph.c \
	src/sufrule.c \
	src/defaults.c \
	src/targets.c \
	src/gnu/pattern.c \
	backends/ninja.c \
	backends/graphviz.c \
	backends/compdb.c \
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
	  backends/compdb.h

OBJS = $(SRCS:.c=.o)
RUNNERSRCS = tests/runner/case.go \
	tests/runner/discover.go \
	tests/runner/main.go \
	tests/runner/preserve.go \
	tests/runner/suite.go \
	tests/runner/types.go \
	tests/runner/go.mod
HELPERSRCS = tests/runner/testhelp/main.go

CC = cc
CFLAGS = -std=c99 -O2 -Wall -Wextra -pedantic
CPPFLAGS = -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 -Isrc -Ibackends -DSHIN_WITH_GNU=$(SHIN_WITH_GNU)
LDFLAGS =

# set to 0 to exclude gnu mode from the runtime -M flag
SHIN_WITH_GNU = 1

.PHONY: all fmt test runner helper install clean

all: $(BIN)

.SUFFIXES: .c .o

.c.o:
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) -o $(BIN) $(OBJS) $(LDLIBS)

fmt:
	clang-format -i $(FMTSRCS)

runner: $(RUNNERBIN)

helper: $(HELPERBIN)

$(RUNNERBIN): $(RUNNERSRCS)
	cd tests/runner && go build -o runner

$(HELPERBIN): $(HELPERSRCS) tests/runner/go.mod
	cd tests/runner && go build -o testhelper ./testhelp

test: $(BIN) runner helper
	tests/shintest.sh

install: $(BIN)
	install -d $(BINDIR)
	install -m 755 $(BIN) $(BINDIR)/$(BIN)
	install -d $(MANDIR)
	install -m 644 doc/shin.1 $(MANDIR)/shin.1

clean:
	rm -f $(BIN) $(OBJS) $(RUNNERBIN) $(HELPERBIN)
