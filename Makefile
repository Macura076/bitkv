CC     ?= gcc
CFLAGS ?= -O2 -g
ALL_CFLAGS = -std=gnu11 -Wall -Wextra -Wpedantic -Iinclude $(CFLAGS)

LIB = src/bitkv.c src/index.c src/platform.c
HDR = include/bitkv.h src/index.h src/platform.h

ifeq ($(OS),Windows_NT)
EXE = .exe
endif

all: bitkv$(EXE)

bitkv$(EXE): src/main.c $(LIB) $(HDR)
	$(CC) $(ALL_CFLAGS) -o $@ src/main.c $(LIB)

test_bitkv$(EXE): tests/test_bitkv.c $(LIB) $(HDR)
	$(CC) $(ALL_CFLAGS) -o $@ tests/test_bitkv.c $(LIB)

test: test_bitkv$(EXE)
	./test_bitkv$(EXE)

# Linux/macOS: roda os testes procurando erros de memória
sanitize:
	$(CC) $(ALL_CFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all \
		-o test_sanitize tests/test_bitkv.c $(LIB)
	./test_sanitize

clean:
	$(RM) bitkv$(EXE) test_bitkv$(EXE) test_sanitize

.PHONY: all test sanitize clean
