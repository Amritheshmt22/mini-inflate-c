# minigunzip - a DEFLATE/gzip decompressor
CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2 -g
SRC = src/main.c src/inflate.c src/crc32.c
OBJ = $(SRC:.c=.o)
BIN = minigunzip

.PHONY: all test clean

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ)

src/%.o: src/%.c src/inflate.h
	$(CC) $(CFLAGS) -c -o $@ $<

test: $(BIN)
	./tests/test_inflate.sh

clean:
	rm -f $(BIN) $(OBJ)
