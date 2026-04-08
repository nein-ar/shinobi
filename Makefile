BIN = shin
SRCS = cli/main.c src/parse.c src/eval.c src/graph.c backends/ninja.c src/util.c src/functions.c
FMTSRCS = $(SRCS) src/shinobi.h src/internal.h backends/ninja.h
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

clean:
	rm -f $(BIN) $(OBJS)
