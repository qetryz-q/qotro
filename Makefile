CC ?= clang
CFLAGS ?= -O3 -march=native -Wall -Wextra
PREFIX ?= /usr/local

qotro: src/qotro.c
	$(CC) $(CFLAGS) src/qotro.c -o qotro

install: qotro
	mkdir -p $(PREFIX)/bin
	install -m 755 qotro $(PREFIX)/bin/qotro

test: qotro
	./qotro tests/run_tests.qo

clean:
	rm -f qotro
