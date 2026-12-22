# Q'otro v1.1

An alien-geometric, super-readable standalone programming language written in pure C — with portal functions (`q'`), attributed signal channels (`~>>` / `<<~`), 64-bit mark-and-sweep GC, a Computed Goto bytecode VM, a native ARM64 JIT compiler (with native `guard`/`trap`/`fault` unwinding), **true multithreading + channels (`go`/`await`/`chan`)**, **compile-time static type checking (`qotro check`)**, a **built-in LSP server (`qotro lsp`)**, a **pure-Q'otro standard library (`std/`)**, pure-C HTTP sockets (plus **native WinHTTP HTTPS on Windows**), built-in 2D graphics, persistent KV DB, and multi-file QVFS single-binary bundling. **Zero external libraries and zero Python dependencies.**

## Install & Update

Works on Termux (Android), Linux, and macOS (requires `git` and `clang`/`gcc`):

```sh
curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh
```

Update anytime:

```sh
qotro update
```

## CLI Usage

```sh
qotro app.qo [args...]                         # run (static typecheck + ARM64 JIT on aarch64)
qotro --vm app.qo                              # run on bytecode VM
qotro check app.qo                             # static type & syntax check without running
qotro lsp                                      # built-in JSON-RPC 2.0 Language Server (VS Code / Neovim / etc.)
qotro build app.qo [-o app] [--asset data.txt] # bundle all link/std modules + assets into 1 executable
qotro                                          # interactive multi-line REPL (q'~>)
qotro --version                                # print version and backend
qotro-studio                                   # launch pure Q'otro web IDE (http://127.0.0.1:8765)
```

## 5-Glyph Quick-Start Cheat Sheet

Unlike Python, Q'otro feels like it came from another star system — yet reads effortlessly:

| Feature | Q'otro v1.1 Syntax |
| :--- | :--- |
| Comments | `;; line comment` and nested `;* block *;` |
| Bindings | `x := 10` (mutable), `PI ::= 3.14` (constant), `(a, b) := (1, 2)` |
| **Portal Functions (`q'`)** | `q'(n: int) <memo> { \| n <= 1 => ^ n \| _ => ^ fib(n - 1) + fib(n - 2) } => fib` |
| Short / Lambda | `q'(x) => x * 2 => dbl` and `inc := q'(x) => x + 1` |
| Signal Output / Input | `~>> <tag: "OK", color: "cyan", time: true> "Ready"` and `<<~ <prompt: "> ", as: "int">` |
| Branching | `? cond { ... } ?! other { ... } ! { ... }` |
| Pattern Matching | `?? v { \| 0 => "zero" \| 1..=9 => "digit" \| (a, b) => "${a}:${b}" \| _ => "other" }` |
| Orbits (Loops) | `@ cond { ... }`, `@ x <- 0..10 { ... }`, `@ (k, v) <- m { ... }`, `stop`, `skip` |
| Forms & Methods | `form Vec2 { x: float = 0.0, y: float = 0.0 }` and `q'(self: Vec2 :: dx) { self.x += dx } => Vec2::move` |
| Concurrency | `ch := chan()`, `t := go(fn, ch, x)`, `send(ch, v)`, `recv(ch)`, `await(t)` |
| Errors | `guard { fault "boom" } trap e { ~>> e }` |
| Pipelines & Compose | `5 \|> dbl \|> inc`, `dbl <\| 5`, `h := dbl >> inc` |
| Modules & Stdlib | `link "std/math.qo"`, `link "std/collections.qo"`, `link "std/crypto.qo"`, `link "std/test.qo"` |

## Function Attributes `<...>`

Combine any of these right after the parameter list of `q'(...)`:

- `<memo>` — automatic argument-keyed memoization cache
- `<pure>` — blocks I/O, network, files, `rand`, `sleep`, and outer/global mutations (throws catchable `fault`)
- `<trace>` — prints live indented call/return traces (`~> fn(...)` / `<= fn => res`)
- `<once>` — computes body once and caches the result forever
- `<retry: N>` — automatically retries on `fault` up to `N` times before propagating
- `<state: x = 0>` / `<state(a = 0, b = "ok")>` — persistent private memory cells attached to the closure

## Signal Channel Attributes `~>>` / `<<~`

- **`~>>` output**: `tag`, `color` (`red`/`green`/`yellow`/`blue`/`magenta`/`cyan`/`white`/`gray`/`bold`), `end`, `sep`, `to` (`"out"`, `"err"`, `"file:path"`, `"file!:path"`), `time`, `repeat`, `json`, `pad`
- **`<<~` input**: `prompt`, `as` (`"str"`, `"int"`, `"float"`), `default`

## Standard Library (`std/`)

- `std/math.qo` — `PI`, `TAU`, `E`, `PHI`, `deg2rad`, `rad2deg`, `lerp`, `inv_lerp`, `remap`, `smoothstep`, `gcd`, `lcm`, `is_prime`, `factorial`, `sum`, `mean`, `median`, `vec2_dot`, `vec2_dist`
- `std/collections.qo` — `reverse`, `unique`, `flatten`, `chunk`, `take`, `drop`, `count_by`, `group_by`, `range_step`, `merge_maps`, `entries`, `from_entries`
- `std/crypto.qo` — `fnv1a`, `djb2`, `hex_encode`, `hex_decode`, `base64_encode`, `base64_decode`, `xor_cipher`
- `std/test.qo` — `assert_eq`, `assert_true`, `assert_fault`, `test_summary`

## Build & Test

```sh
make clean && make && make test
```
