PREFIX = /usr
DESTDIR =
BINDIR = $(DESTDIR)$(PREFIX)/bin

BIN = shin
SRCS = cli/main.c src/parse.c src/eval.c src/graph.c src/posix.c src/gnu/pattern.c backends/ninja.c src/util.c src/gnu/functions.c
FMTSRCS = $(SRCS) src/shinobi.h src/internal.h src/posix.h src/gnu/pattern.h backends/ninja.h
OBJS = $(SRCS:.c=.o)

CC = clang
CFLAGS = -O2 -Wall -Wextra -pedantic -Isrc -Ibackends
CPPFLAGS =
LDFLAGS = -static

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) -o $(BIN) $(OBJS) $(LDLIBS)

.c.o:
	$(CC) $(CFLAGS) -c -o $@ $<

fmt:
	clang-format -i $(FMTSRCS)

test: $(BIN)
	tests/shintest.sh

install: $(BIN)
	install -d $(BINDIR)
	install -m 755 $(BIN) $(BINDIR)/$(BIN)

clean:
	rm -f $(BIN) $(OBJS)
