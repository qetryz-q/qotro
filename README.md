# Q'otro

A compact standalone programming language written in pure C with a Computed Goto bytecode VM and a native ARM64 JIT compiler, zero external dependencies.

## Install & Update

Works on Termux (Android), Linux, and macOS (requires `git` and `clang`/`gcc`):

```sh
curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh
```

Update to the latest version:

```sh
qotro update
```

## Usage

```sh
qotro app.qo          # run (ARM64 JIT by default on aarch64)
qotro --vm app.qo     # run on bytecode VM
qotro --version       # print version and backend
qotro-studio          # launch local web playground & reference (http://127.0.0.1:8765)
```

Executable scripts work via shebang:

```sh
#!/usr/bin/env qotro
out "Hello, Q'otro!"
```

## Features

- Variables, arithmetic (`+`, `-`, `*`, `/`, `%`), comparisons (`==`, `!=`, `<`, `>`, `<=`, `>=`), logic (`and`, `or`, `not`)
- `if` / `else if` / `else`, `loop`, functions `fn` / `return` (recursion, optional typed params `s: str`)
- Pipeline operator `|>` (`5 |> double |> out`), universal `out`, `in`, auto `"a" + 2` concatenation
- Dynamic arrays: `[1, 2, 3]`, `arr(n)`, `push(a, v)`, `len(a)`, `a[i]`
- Strings: `cat`, `str`, `num`, `slen`, `contains`, `replace`, `split`
- Built-in utilities: `read_file`, `write_file`, `file_exists`, `json_get`, `json_num`, `http_get`, `exec`, `time_ms`, `sleep`, `rand`, `abs`, `min`, `max`, `clamp`, `sqrt`

## Build & Test

```sh
make && make test && make install
```
