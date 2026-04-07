BIN = shin
SRCS = main.c parse.c eval.c util.c
FMTSRCS = $(SRCS) shinobi.h
OBJS = $(SRCS:.c=.o)

CC = clang
CFLAGS = -O2 -Wall -Wextra -pedantic
CPPFLAGS =
LDFLAGS = -static

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) -o $(BIN) $(OBJS) $(LDLIBS)

fmt:
	clang-format -i $(FMTSRCS)

clean:
	rm -f $(BIN) $(OBJS)
