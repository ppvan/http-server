CC     = /usr/bin/clang
CFLAGS = -std=c23 -g3 -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
         -Wformat=2 -Wnull-dereference -Wimplicit-fallthrough -pthread -D_GNU_SOURCE -Iinclude
SAN    = -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

.PHONY: all debug tsan release clean test

all: debug test

test:
	@mkdir -p build
	$(CC) $(CFLAGS) -O0 $(SAN) -o build/loop_test.out test/loop_test.c src/loop.c
	$(CC) $(CFLAGS) -O0 $(SAN) -o build/http_test.out test/http_test.c src/http.c
	./build/loop_test.out
	./build/http_test.out

build:
	@mkdir -p build
	$(CC) $(CFLAGS) -O0 $(SAN) -o build/http_server.out src/http_server.c src/http.c src/loop.c src/conn.c src/cli.c
	$(CC) $(CFLAGS) -O0 $(SAN) -o build/echo.out src/echo.c src/loop.c src/cli.c src/conn.c

tsan:
	@mkdir -p build
	$(CC) $(CFLAGS) -O1 -fsanitize=thread -o build/echo.out src/echo.c src/loop.c src/cli.c src/conn.c
	$(CC) $(CFLAGS) -O1 -fsanitize=thread -o build/http_server.out src/http_server.c src/http.c src/loop.c src/conn.c src/cli.c

release:
	@mkdir -p build
	$(CC) $(CFLAGS) -O2 -D_FORTIFY_SOURCE=2 -o build/echo[release].out src/echo.c src/loop.c src/cli.c src/conn.c
	$(CC) $(CFLAGS) -O2 -D_FORTIFY_SOURCE=2 -o build/http_server[release].out src/http_server.c src/http.c src/loop.c src/conn.c src/cli.c

clean:
	rm -f build/*.out