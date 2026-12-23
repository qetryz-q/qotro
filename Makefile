CC ?= clang
CFLAGS ?= -O3 -march=native -Wall -Wextra
PREFIX ?= /usr/local

qotro: src/qotro.c src/q_common.h src/q_gc.c src/q_lexer.c src/q_ast.h src/q_parser.c src/q_compiler.c src/q_typecheck.c src/q_runtime.c src/q_vm.c src/q_jit.c src/q_thread.c src/q_ffi.c src/q_net.c src/q_sys.c src/q_zip.c src/q_media.c src/q_bundle.c src/q_lsp.c src/q_pkg.c
	$(CC) $(CFLAGS) src/qotro.c -o qotro

install: qotro
	mkdir -p $(PREFIX)/bin $(PREFIX)/share/qotro/std
	install -m 755 qotro $(PREFIX)/bin/qotro
	install -m 644 std/*.qo $(PREFIX)/share/qotro/std/

test: qotro
	./qotro tests/run_tests.qo

clean:
	rm -f qotro
