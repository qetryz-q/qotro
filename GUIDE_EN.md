<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="./assets/logo-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="./assets/logo.png">
  <img src="./assets/logo.png" width="130" alt="Q'otro Logo">
</picture>

# Q'otro v1.2 — Complete Programming Guide

<p>
  <a href="./README.md"><img src="https://img.shields.io/badge/←_README-Home-3f3f46?style=for-the-badge&labelColor=18181b" alt="README"></a>
  <a href="./GUIDE_EN.md"><img src="https://img.shields.io/badge/EN_English-Active-f4f4f5?style=for-the-badge&labelColor=18181b" alt="English"></a>
  <a href="./GUIDE_RU.md"><img src="https://img.shields.io/badge/RU_Русский-Switch-3f3f46?style=for-the-badge&labelColor=18181b" alt="Русский"></a>
  <a href="https://github.com/qetryz-q/qotro/releases/tag/latest"><img src="https://img.shields.io/badge/Release-v1.2.0-f4f4f5?style=for-the-badge&labelColor=18181b&logo=github&logoColor=white" alt="Release v1.2.0"></a>
  <a href="https://qetryz-q.github.io/qotro/"><img src="https://img.shields.io/badge/WEB_Interactive_UI-Live_Web_Guide-f4f4f5?style=for-the-badge&labelColor=18181b" alt="Interactive Web Guide"></a>
</p>

**From your first portal signal to multithreaded channels, static checking, LSP tooling, and standalone binaries.**

</div>

---

## Table of Contents

1. [Philosophy, Setup & Your First Program](#1-philosophy-setup--your-first-program)
2. [Comments, Types, Conversions & String Interpolation](#2-comments-types-conversions--string-interpolation)
3. [Bindings, Constants & Destructuring](#3-bindings-constants--destructuring)
4. [Portal Functions (`q'`)](#4-portal-functions-q)
5. [Function Attributes (`<...>`)](#5-function-attributes-)
6. [Signal Channels: Attributed Output (`~>>`) & Input (`<<~`)](#6-signal-channels-attributed-output---input-)
7. [Operators, Mesorithm, Ranges, Pipelines & Composition](#7-operators-mesorithm-ranges-pipelines--composition)
8. [Control Flow: Branches (`?`), Pattern Matching (`??`) & Orbits (`@`)](#8-control-flow-branches--pattern-matching--orbits-)
9. [Collections & Strings](#9-collections--strings)
10. [Forms (Structs) & Methods](#10-forms-structs--methods)
11. [Structured Error Handling (`guard` / `trap` / `fault`)](#11-structured-error-handling-guard--trap--fault)
12. [True Multithreading & Channels](#12-true-multithreading--channels)
13. [Modules (`link`) & Standard Library (`std/`)](#13-modules-link--standard-library-std)
14. [Batteries Included: Files, JSON, HTTP, KV DB, Math, 2D GFX & GC](#14-batteries-included-files-json-http-kv-db-math-2d-gfx--gc)
15. [Tooling & Production Deployment](#15-tooling--production-deployment)
16. [Three Complete End-to-End Mini-Projects](#16-three-complete-end-to-end-mini-projects)

---

## 1. Philosophy, Setup & Your First Program

Q'otro is an **independent, zero-Python programming language written in pure C**. Its syntax intentionally avoids Pythonic conventions (`def`, `print`, indentation blocks):

- **Functions are portals (`q'`)**: inputs and behavioral attributes enter on the left, logic sits inside `{ ... }`, and the portal's name appears **at the end** after `=>`.
- **I/O uses attributed signal channels (`~>>` / `<<~`)** instead of plain `print()` / `input()`.
- **Control flow uses compact geometric glyphs** (`?`, `?!`, `!`, `??`, `@`, `|>`, `<|`, `>>`).
- **Execution is fast and standalone**: Computed Goto bytecode VM, native ARM64 JIT compiler, 64-bit tagged `QVal` runtime with Mark-and-Sweep GC, and single-file QVFS executable bundling.

### Installation

**Termux (Android), Linux & macOS:**
```sh
curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh
qotro --version
```

**Windows (PowerShell — no admin rights needed):**
```powershell
$dir = "$env:LOCALAPPDATA\qotro"
New-Item -ItemType Directory -Force $dir | Out-Null
Invoke-WebRequest -Uri "https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip" -OutFile "$dir\qotro-windows.zip"
Expand-Archive -Path "$dir\qotro-windows.zip" -DestinationPath $dir -Force
Remove-Item "$dir\qotro-windows.zip"
qotro --version
```

### Your First Program (`hello.qo`)

```qotro
;; hello.qo — first signal from Q'otro
name ::= "Traveler"
~>> <tag: "BOOT", color: "cyan", time: true> "Welcome, ${name}!"
```

Run it:
```sh
qotro hello.qo
```

### Interactive REPL & Studio Web IDE

```sh
qotro          # launches the multi-line REPL (prompt: q'~>)
qotro-studio   # starts the pure-Q'otro IDE at http://127.0.0.1:8765
               # and the interactive web guide at http://127.0.0.1:8765/guide
```

> [!TIP]
> On Termux/Linux/macOS, you can make a `.qo` script directly executable by placing `#!/usr/bin/env qotro` on line 1 and running `chmod +x script.qo`.

---

## 2. Comments, Types, Conversions & String Interpolation

### Comments

```qotro
;; Single-line comment

;*
   Multi-line block comment.
   ;* Nested block comments are fully supported! *;
   Everything here is ignored cleanly.
*;
```

### Core Types

| Type | Examples | `typeof(v)` |
| :--- | :--- | :--- |
| Integer (64-bit signed) | `0`, `42`, `-17` | `"int"` |
| Floating-point (IEEE 754) | `3.14`, `-0.5`, `1.0` | `"float"` |
| Boolean | `true`, `false` | `"bool"` |
| String (UTF-8) | `"Q'otro"`, `"line1\nline2"` | `"str"` |
| Nil (absence of value) | `nil` | `"nil"` |
| Array | `[1, 2, 3]` | `"arr"` |
| Tuple | `(10, 20)` | `"tuple"` |
| Map | `{ name: "Q'otro", ver: 1 }` | `"map"` |
| Function / Closure | `q'(x) => x + 1` | `"fn"` |
| Form instance | `Vec2(1.0, 2.0)` | `"form"` (or form name) |

### Type Conversions & Inspection

```qotro
~>> typeof(42)          ;; "int"
~>> typeof(3.14)        ;; "float"
~>> typeof("hi")        ;; "str"
~>> int("123") + 7      ;; 130
~>> float(5) / 2.0      ;; 2.5
~>> str(42) + " units"  ;; "42 units"
~>> bool(0)             ;; false
~>> bool("non-empty")   ;; true
```

### String Interpolation

Embed any expression inside double-quoted strings with `${...}`:

```qotro
lang := "Q'otro"
ver := 1.1
~>> "Running ${lang} v${ver} -> next major is ${int(ver) + 1}"
```

> [!NOTE]
> Escape literal quotes with `\"`, backslashes with `\\`, newlines with `\n`, tabs with `\t`, and a literal dollar-brace with `\$`.

---

## 3. Bindings, Constants & Destructuring

| Syntax | Meaning | Example |
| :--- | :--- | :--- |
| `:=` | Mutable binding | `score := 0` |
| `::=` | Immutable constant | `TAU ::= 6.283185` |
| `: Type :=` | Typed mutable binding | `count: int := 10` |
| `=` | Reassignment | `score = 42` |
| `+= -= *= /= %=` | Compound assignment | `score += 8` |
| `(a, b) := expr` | Destructuring assignment | `(x, y) := (10, 20)` |

```qotro
PI ::= 3.14159265
radius: float := 4.0
area := PI * radius * radius
~>> "area = ${area}"

;; Compound mutations
hp := 100
hp -= 25
hp *= 2
~>> "hp = ${hp}" ;; 150

;; Destructuring tuples and arrays with (...)
(lat, lon) := (55.75, 37.61)
(first, second) := ["alpha", "beta"]
~>> "${lat},${lon} :: ${first}/${second}"
```

> [!WARNING]
> Attempting to reassign a constant declared with `::=` is rejected. Use `::=` for configuration values, mathematical constants, and lookup tables.

---

## 4. Portal Functions (`q'`)

In Q'otro, functions are declared as **portals** starting with `q'`. Think of it as data entering a portal on the left, transforming inside, and emerging under a name on the right:

```qotro
q'(params...) <attributes> : ReturnType {
    | condition => ^ value
    | _         => ^ fallback
} => function_name
```

### Standard Portal with Guard Arms & `^` Return

```qotro
q'(n: int) : str {
    | n < 0  => ^ "negative"
    | n == 0 => ^ "zero"
    | _      => ^ "positive"
} => sign_label

~>> [sign_label(-5), sign_label(0), sign_label(9)]
```

### Default Arguments & Short Form

```qotro
q'(name: str, greeting: str = "Signal received") => "${greeting}, ${name}!" => greet

~>> greet("Pilot")
~>> greet("Nova", "Docking cleared")
```

### Lambdas & First-Class Closures

Omit `=> name` to create an anonymous portal function:

```qotro
make_adder := q'(base: int) {
    ^ q'(x: int) => base + x
}

add10 := make_adder(10)
~>> add10(32) ;; 42
```

### Mutual Recursion & Block Bodies

```qotro
q'(n: int) {
    | n == 0 => ^ true
    | _      => ^ is_odd(n - 1)
} => is_even

q'(n: int) {
    | n == 0 => ^ false
    | _      => ^ is_even(n - 1)
} => is_odd

~>> (is_even(10), is_odd(10)) ;; (true, false)
```

> [!TIP]
> Inside guard arms (`| cond => expr`), `^` is optional for single return expressions — `| n <= 1 => n` and `| n <= 1 => ^ n` both work cleanly.

---

## 5. Function Attributes (`<...>`)

Attach declarative superpowers right after `q'(...)`. Attributes can be freely combined with commas: `<memo, pure>`.

| Attribute | Behavior |
| :--- | :--- |
| `<memo>` | Caches return values keyed by arguments (huge speedup for recursion) |
| `<pure>` | Enforces purity: blocks I/O, files, HTTP, `rand`, `sleep`, and global/outer mutations (raises catchable `fault`) |
| `<trace>` | Prints live indented call/return traces (`~> fn(...)` and `<= fn => result`) |
| `<once>` | Evaluates body only once and returns the cached result forever |
| `<retry: N>` | Automatically retries the body up to `N` times when a `fault` occurs |
| `<state: x = 0>` | Attaches a private persistent memory cell directly to the function |
| `<state(a = 0, b = "ok")>` | Attaches multiple private persistent memory cells to the function |

### `<memo>` + `<pure>`

```qotro
q'(n: int) <memo, pure> {
    | n <= 1 => ^ n
    | _      => ^ fib(n - 1) + fib(n - 2)
} => fib

~>> fib(40) ;; instant!
```

### `<state>` — Persistent Organ Memory

```qotro
q'(step: int = 1) <state(total = 0, calls = 0)> {
    total += step
    calls += 1
    ^ (calls, total)
} => odometer

~>> odometer(10) ;; (1, 10)
~>> odometer(5)  ;; (2, 15)
~>> odometer()   ;; (3, 16)
```

### `<retry: N>`, `<once>`, and `<trace>`

```qotro
attempts := 0
q'() <retry: 3> {
    attempts += 1
    ? attempts < 3 { fault "transient glitch #${attempts}" }
    ^ "connected on try ${attempts}"
} => connect

q'() <once> {
    ~>> "Computing expensive config once..."
    ^ "CFG-V11"
} => load_cfg

q'(x: int) <trace> {
    | x <= 0 => ^ 0
    | _      => ^ x + tri(x - 1)
} => tri

~>> connect()
~>> (load_cfg(), load_cfg())
~>> tri(3)
```

---

## 6. Signal Channels: Attributed Output (`~>>`) & Input (`<<~`)

### Output Emitter (`~>>`)

`~>>` sends values through a configurable channel using `<key: value, ...>`:

| Attribute | Values / Type | Effect |
| :--- | :--- | :--- |
| `tag` | `str` | Prepends `[TAG]` badge before the message |
| `color` | `"red"`, `"green"`, `"yellow"`, `"blue"`, `"magenta"`, `"cyan"`, `"white"`, `"gray"`, `"bold"` | ANSI color styling |
| `end` | `str` | Line terminator (default `"\n"`) |
| `sep` | `str` | Separator between tuple/multi elements (default `" "`) |
| `to` | `"out"`, `"err"`, `"file:path"`, `"file!:path"` | Destination (`file:` appends, `file!:` overwrites) |
| `time` | `bool` | Prepends elapsed timestamp |
| `repeat` | `int` | Repeats output `N` times |
| `json` | `bool` | Serializes value as JSON |
| `pad` | `int` | Pads output to minimum width |

```qotro
~>> <tag: "OK", color: "green", time: true> "Reactor online"
~>> <sep: " -> "> ("origin", "orbit", "qotro")
~>> <json: true> { lang: "Q'otro", version: 1.1, fast: true }
~>> <tag: "LOG", to: "file:session.log"> "Saved event"
~>> <end: " | ", repeat: 3> "*"
~>> ""
```

### Input Receiver (`<<~`)

| Attribute | Values / Type | Effect |
| :--- | :--- | :--- |
| `prompt` | `str` | Text printed before reading input |
| `as` | `"str"`, `"int"`, `"float"` | Automatic parsing & conversion |
| `default` | any | Fallback value if input is empty |

```qotro
name := <<~ <prompt: "Callsign: ", default: "Pilot">
age  := <<~ <prompt: "Age: ", as: "int", default: 18>
gain := <<~ <prompt: "Gain (0.0-1.0): ", as: "float", default: 0.5>
~>> "Hi ${name}, age=${age}, gain=${gain}"
```

---

## 7. Operators, Mesorithm, Ranges, Pipelines & Composition

### Arithmetic, Comparison & Logical

- Arithmetic: `+`, `-`, `*`, `/`, `%`
- Comparison: `==`, `!=`, `<`, `<=`, `>`, `>=`
- Logical (short-circuit): `&&`, `||`, `!`

### Mesorithm (`~>`, `mes`, `ames`)

Q'otro includes native interpolation primitives:
- `a ~> b` — midpoint between `a` and `b` (`(a + b) / 2`)
- `mes(a, b, t)` — linear interpolation `a + (b - a) * t`
- `ames(a, b, x)` — inverse interpolation `(x - a) / (b - a)`

```qotro
~>> 10 ~> 20          ;; 15.0
~>> mes(0, 100, 0.25) ;; 25.0
~>> ames(0, 100, 75)  ;; 0.75
```

### Ranges (`..` and `..=`)

- `0..5` — exclusive range: `0, 1, 2, 3, 4`
- `0..=5` — inclusive range: `0, 1, 2, 3, 4, 5`

### Pipelines (`|>`, `<|`) & Composition (`>>`)

```qotro
q'(x) => x * 2 => dbl
q'(x) => x + 3 => add3

;; Forward pipe
~>> 5 |> dbl |> add3         ;; 13

;; Reverse apply
~>> add3 <| (dbl <| 5)       ;; 13

;; Left-to-right function composition
transform := dbl >> add3
~>> transform(5)             ;; 13
```

---

## 8. Control Flow: Branches (`?`), Pattern Matching (`??`) & Orbits (`@`)

### Conditional Branches (`?` / `?!` / `!`)

```qotro
temp := 32
? temp > 30 {
    ~>> "Hot"
} ?! temp > 15 {
    ~>> "Mild"
} ! {
    ~>> "Cold"
}
```

### Pattern Matching (`??`)

`??` works as both a statement and an expression, supporting literals, OR-patterns (`|`), inclusive/exclusive ranges, tuple destructuring, conditional guards (`?`), and wildcard (`_`):

```qotro
q'(code) => ?? code {
    | 200 | 201         => "success"
    | 300..=399         => "redirect"
    | 404               => "not found"
    | 500..=599         => "server error"
    | _                 => "other"
} => http_label

q'(pt) => ?? pt {
    | (0, 0)            => "origin"
    | (x, y) ? x == y   => "diagonal (${x})"
    | (1 | 2, y)        => "near-axis y=${y}"
    | (x, y)            => "point (${x}, ${y})"
} => describe

~>> http_label(201)
~>> [describe((0, 0)), describe((4, 4)), describe((2, 9)), describe((7, 3))]
```

### Orbits / Loops (`@`)

```qotro
;; Infinite orbit with stop
n := 0
@ {
    n += 1
    ? n == 3 { skip }
    ? n > 5  { stop }
    ~>> "tick ${n}"
}

;; While orbit
k := 3
@ k > 0 {
    ~>> "T-${k}"
    k -= 1
}

;; Range, array, string & map iteration
@ i <- 0..=4 { ~>> i }
@ (idx, ch) <- "Q'OTRO" { ~>> "${idx}:${ch}" }
@ (key, val) <- { a: 1, b: 2 } { ~>> "${key}=${val}" }
```

---

## 9. Collections & Strings

### Arrays, Tuples & Maps

```qotro
arr := [10, 20, 30]
push(arr, 40)
last := pop(arr)
~>> (arr, last, len(arr), slice(arr, 0, 2))

tup := (1, "two", true)
~>> tup[1] ;; "two"

cfg := { host: "127.0.0.1", port: 8765 }
mset(cfg, "debug", true)
~>> (mget(cfg, "host"), mhas(cfg, "debug"), mkeys(cfg), mvals(cfg))
mdel(cfg, "debug")
```

### Higher-Order Builtins

```qotro
nums := [5, 2, 8, 1, 9, 4]
evens := nums |> filter(q'(x) => x % 2 == 0)
squared := map(evens, q'(x) => x * x)
total := reduce(squared, 0, q'(acc, x) => acc + x)
~>> (evens, squared, total)

~>> any(nums, q'(x) => x > 8)    ;; true
~>> all(nums, q'(x) => x > 0)    ;; true
~>> find(nums, q'(x) => x > 6)   ;; 8
~>> zip(["a", "b"], [1, 2])      ;; [("a", 1), ("b", 2)]
sort(nums)
each(nums, q'(x) => x)
```

### String Builtins

| Function | Description |
| :--- | :--- |
| `slen(s)` | String length |
| `contains(s, sub)` | Substring / element membership check |
| `replace(s, old, new)` | Replace occurrences |
| `split(s, delim)` | Split into array |
| `join(arr, delim)` | Join array elements into string |
| `substr(s, start, len)` | Extract substring |
| `index_of(s, sub)` | First match index or `-1` |
| `trim(s)` | Strip leading/trailing whitespace |
| `lower(s)` / `upper(s)` | Case conversion |

---

## 10. Forms (Structs) & Methods

Define typed data shapes with `form`, and attach methods using `::`:

```qotro
form Vec2 {
    x: float = 0.0,
    y: float = 0.0
}

q'(self: Vec2 :: dx: float, dy: float) {
    self.x += dx
    self.y += dy
} => Vec2::translate

q'(self: Vec2) : float {
    ^ sqrt(self.x * self.x + self.y * self.y)
} => Vec2::length

v := Vec2(3.0, 4.0)
~>> v.length()         ;; 5.0
v.translate(3.0, 4.0)
~>> (v.x, v.y, v.length())
```

---

## 11. Structured Error Handling (`guard` / `trap` / `fault`)

Q'otro provides structured exception handling natively in **both the bytecode VM and the ARM64 JIT compiler**:

```qotro
q'(a: float, b: float) : float {
    | b == 0.0 => { fault "division by zero" }
    | _        => ^ a / b
} => safe_div

guard {
    ~>> safe_div(10.0, 2.0)
    ~>> safe_div(10.0, 0.0)
} trap err {
    ~>> <tag: "TRAPPED", color: "red"> err
}
```

> [!IMPORTANT]
> Purity violations inside `<pure>` functions also raise a catchable `fault`. And `<retry: N>` automatically intercepts faults up to `N` times before letting them escape to the outer `guard`/`trap`.

---

## 12. True Multithreading & Channels

Q'otro v1.2 spawns **real OS threads** running isolated VMs/ARM64 JITs that communicate safely over lock-free/mutex-guarded FIFO channels.

| Builtin | Description |
| :--- | :--- |
| `go(fn, args...)` | Spawn a parallel OS thread running `fn(args...)`; returns task handle |
| `await(task)` | Wait for the thread to finish and return its result value |
| `chan()` | Create a thread-safe FIFO channel |
| `send(ch, val)` | Push a value into the channel |
| `recv(ch)` | Block until a value arrives (returns `nil` if closed & empty) |
| `try_recv(ch)` | Non-blocking receive |
| `close_chan(ch)` | Close the channel so waiting receivers unblock |
| `spawn(cmd)` / `task_done(h)` / `task_wait(h)` | Asynchronous background shell command execution |

```qotro
q'(ch, id: int, n: int) {
    sum := 0
    @ i <- 1..=n { sum += i }
    send(ch, { worker: id, sum: sum })
    ^ sum
} => worker_sum

ch := chan()
t1 := go(worker_sum, ch, 1, 1000)
t2 := go(worker_sum, ch, 2, 2000)

r1 := await(t1)
r2 := await(t2)
m1 := recv(ch)
m2 := recv(ch)
close_chan(ch)

~>> (r1, r2, m1, m2)
```

> [!NOTE]
> Each `go` worker executes in an isolated runtime state with its own GC heap, eliminating data races. Share data by returning values via `await` or passing messages via `chan()`.

---

## 13. Modules (`link`) & Standard Library (`std/`)

Load local files or built-in standard library modules with `link`:

```qotro
link "std/math.qo"
link "std/collections.qo"
link "std/crypto.qo"
link "std/test.qo"
```

### Complete `std/` Reference

| Module | Exported Constants & Functions |
| :--- | :--- |
| `std/math.qo` | `PI`, `TAU`, `E`, `PHI`, `deg2rad`, `rad2deg`, `lerp`, `inv_lerp`, `remap`, `smoothstep`, `gcd`, `lcm`, `is_prime`, `factorial`, `sum`, `mean`, `median`, `vec2_dot`, `vec2_dist` |
| `std/collections.qo` | `reverse`, `unique`, `flatten`, `chunk`, `take`, `drop`, `count_by`, `group_by`, `range_step`, `merge_maps`, `entries`, `from_entries` |
| `std/crypto.qo` | `fnv1a`, `djb2`, `hex_encode`, `hex_decode`, `base64_encode`, `base64_decode`, `xor_cipher` |
| `std/test.qo` | `assert_eq`, `assert_true`, `assert_fault`, `test_summary` |
| `std/regex.qo` | `regex_compile`, `Regex::test`, `Regex::find`, `Regex::find_all`, `regex_replace`, `regex_split`, `regex_full_match` |
| `std/time.qo` | `now_unix`, `now_ms`, `now_ns`, `format_iso_utc`, `is_leap_year`, `days_in_month`, `format_duration`, `stopwatch_start` |
| `std/ui.qo` | `ui_ctx`, `ui_begin`, `ui_end`, `ui_panel`, `ui_label`, `ui_button`, `ui_checkbox`, `ui_slider`, `ui_progress`, `ui_textbox` |

```qotro
link "std/crypto.qo"
link "std/test.qo"

encoded := base64_encode("Q'otro v1.2")
assert_eq("b64 roundtrip", base64_decode(encoded), "Q'otro v1.2")
assert_true("fnv1a non-zero", fnv1a("hello") != 0)
assert_fault("trap check", q'() { fault "boom" })
test_summary()
```

---

## 14. Batteries Included: Files, JSON, HTTP, KV DB, Math, 2D GFX & GC

| Category | Builtins |
| :--- | :--- |
| **Filesystem** | `read_file`, `write_file`, `append_file`, `file_exists`, `read_bytes`, `write_bytes`, `list_dir`, `mkdir`, `rm`, `is_dir` |
| **JSON** | `json_parse`, `json_stringify`, `json_esc`, `json_get`, `json_num`, `json_float` |
| **HTTP Client & Server** | `http_get`, `http_post`, `http_req`, `http_listen`, `http_accept`, `http_method`, `http_path`, `http_body`, `http_send`, `http_send_status` (pure-C sockets + **WinHTTP HTTPS** on Windows) |
| **Persistent KV DB** | `kv_open`, `kv_set`, `kv_get`, `kv_has`, `kv_del`, `kv_keys` |
| **Math (64-bit pure C)** | `abs`, `min`, `max`, `clamp`, `sqrt`, `sin`, `cos`, `tan`, `atan2`, `pow`, `exp`, `log`, `floor`, `ceil`, `round`, `mes`, `ames`, `rand` |
| **Bitwise & Bytes** | `bit_and`, `bit_or`, `bit_xor`, `bit_not`, `bit_shl`, `bit_shr`, `ord`, `chr`, `str_bytes`, `bytes_str` |
| **2D Graphics** | `rgb`, `win_open`, `win_poll`, `win_clear`, `win_color`, `win_pixel`, `win_rect`, `win_circle`, `win_line`, `win_text`, `win_present`, `win_save`, `key_down`, `mouse_x`, `mouse_y`, `mouse_down`, `app_window` |
| **Bytes & C FFI** | `bytes`, `bytes_len`, `bytes_push`, `bytes_slice`, `bytes_get/set_u16/u32/i64/f32_le/be`, `bytes_to_hex`, `bytes_ptr`, `ffi_open`, `ffi_sym`, `ffi_bind`, `ffi_call`, `ffi_close` |
| **TCP/UDP, WebSocket & TLS** | `tcp_listen`, `tcp_accept`, `tcp_connect`, `tcp_send`, `tcp_recv`, `udp_bind`, `udp_send_to`, `udp_recv_from`, `ws_listen`, `ws_accept`, `ws_connect`, `ws_send`, `ws_recv`, `tls_available`, `tls_connect` |
| **Subprocesses, Regex, Time & ZIP** | `proc_spawn`, `proc_write`, `proc_read_stdout`, `proc_read_stderr`, `proc_wait`, `proc_run`, `regex_match`, `regex_find`, `regex_replace`, `time_unix`, `time_utc`, `crc32`, `deflate_*`, `gzip_*`, `zip_*` |
| **Audio, PNG/BMP, Input & Desktop** | `sfx_tone`, `sfx_play`, `audio_encode_wav`, `audio_write_wav`, `img_new`, `img_load_png`, `img_save_png`, `img_load_bmp`, `win_blit`, `win_clip`, `win_measure_text`, `frame_begin`, `delta_time`, `fps`, `key_pressed`, `key_char`, `mouse_wheel`, `clipboard_get/set`, `dialog_open_file/save_file` |
| **System & GC** | `exec`, `args`, `env`, `time_ms`, `sleep`, `select`, `chan_len`, `chan_closed`, `gc_collect`, `gc_stats` |

### Quick JSON + File + KV Example

```qotro
doc := json_parse("{\"name\":\"Q'otro\",\"tags\":[\"fast\",\"alien\"]}")
~>> doc.name
~>> json_stringify(doc)

db := kv_open(".guide_demo.qkv")
kv_set(db, "mode", "warp")
~>> kv_get(db, "mode")
~>> gc_stats()
```

---

## 15. Tooling & Production Deployment

### Static Type Checker (`qotro check`)

Catch type mismatches and syntax issues before running a single instruction:

```sh
qotro check app.qo
```

### Built-in Language Server (`qotro lsp`)

Q'otro ships a native JSON-RPC 2.0 LSP server with zero external dependencies. Point VS Code, Neovim, Helix, or Zed at `qotro lsp` for live diagnostics and language features. The VS Code syntax extension lives in [`editors/vscode/`](./editors/vscode/).

### VM, Auto-JIT & Native ARM64 / x86-64 JIT

```sh
qotro bench.qo         # VM by default + automatic JIT promotion on hot functions
qotro --jit bench.qo   # force eager native ARM64 / x86-64 JIT machine code
qotro --vm bench.qo    # Computed Goto bytecode VM (portable everywhere)
```

### Built-in Profiler (`qotro profile`)

Profile function call counts, self/total time, and JIT tier promotion:

```sh
qotro profile app.qo
```

### Package Manager (`qotro pkg`)

Manage dependencies via `qotro.toml` and `qotro_modules/` (supports GitHub `user/repo[@ref]` and `path:./local`):

```sh
qotro pkg init my-app
qotro pkg add qetryz-q/some-pkg
qotro pkg install
qotro pkg list
qotro pkg remove some-pkg
```

### Standalone Single-Binary Bundler (QVFS)

Bundle your entry script, every `link`ed module (including `std/`), and arbitrary assets into **one portable executable**:

```sh
qotro build app.qo -o my_app --asset config.json
./my_app
```

---

## 16. Three Complete End-to-End Mini-Projects

### Project A — Parallel Prime Finder (`std/math.qo` + `go` + `chan`)

```qotro
link "std/math.qo"

q'(ch, lo: int, hi: int) {
    primes := []
    @ n <- lo..=hi {
        ? is_prime(n) { push(primes, n) }
    }
    send(ch, (lo, hi, len(primes)))
    ^ len(primes)
} => scan_range

t0 := time_ms()
ch := chan()
w1 := go(scan_range, ch, 2, 2500)
w2 := go(scan_range, ch, 2501, 5000)

c1 := await(w1)
c2 := await(w2)
r1 := recv(ch)
r2 := recv(ch)
close_chan(ch)

elapsed := time_ms() - t0
~>> <tag: "PRIMES", color: "green"> "Found ${c1 + c2} primes in ${elapsed} ms"
~>> <tag: "CHUNKS", color: "cyan"> [r1, r2]
```

### Project B — Task Manager (`form`, `<state>`, `??`, `guard`/`trap`, JSON)

```qotro
form Task {
    id: int = 0,
    title: str = "",
    done: bool = false
}

q'() <state(seq = 0)> {
    seq += 1
    ^ seq
} => next_id

q'(self: Task) {
    self.done = true
} => Task::complete

q'(self: Task) : str {
    ^ ?? self.done {
        | true  => "[x] #${self.id} ${self.title}"
        | false => "[ ] #${self.id} ${self.title}"
    }
} => Task::format

q'(title: str) : Task {
    | len(trim(title)) == 0 => { fault "task title cannot be empty" }
    | _                     => ^ Task(next_id(), trim(title), false)
} => create_task

tasks := []
push(tasks, create_task("Design alien logo"))
push(tasks, create_task("Write Q'otro guides"))
tasks[0].complete()

guard {
    push(tasks, create_task("   "))
} trap e {
    ~>> <tag: "VALIDATION", color: "yellow"> e
}

@ t <- tasks {
    ~>> t.format()
}

~>> <tag: "JSON", json: true> tasks
```

### Project C — Pure-Q'otro JSON Micro-API Server

```qotro
srv := http_listen(8080)
? srv < 0 {
    ~>> <tag: "ERR", color: "red"> "Cannot bind port 8080"
} ! {
    ~>> <tag: "API", color: "cyan"> "Listening on http://127.0.0.1:8080"
    @ {
        req := http_accept(srv)
        ? req >= 0 {
            path := http_path(req)
            ?? path {
                | "/" => {
                    http_send(req, "application/json", json_stringify({
                        service: "Q'otro API",
                        version: "1.2.0",
                        status: "ok"
                    }))
                }
                | "/ping" => {
                    http_send(req, "application/json", json_stringify({ pong: true, ts: time_ms() }))
                }
                | _ => {
                    http_send_status(req, 404, "application/json", json_stringify({ error: "not found" }))
                }
            }
        }
    }
}
```

> [!TIP]
> Test Project C with `curl http://127.0.0.1:8080/ping` — zero external frameworks, zero Python, pure Q'otro!

---

<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="./assets/logo-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="./assets/logo.png">
  <img src="./assets/logo.png" width="64" alt="Q'otro Logo">
</picture>

<p>
  <a href="./README.md"><img src="https://img.shields.io/badge/←_Back_to-README.md-3f3f46?style=for-the-badge&labelColor=18181b" alt="README"></a>
  <a href="./GUIDE_RU.md"><img src="https://img.shields.io/badge/RU_Читать_на_русском-GUIDE__RU.md-3f3f46?style=for-the-badge&labelColor=18181b" alt="Русский гайд"></a>
  <a href="https://qetryz-q.github.io/qotro/"><img src="https://img.shields.io/badge/WEB_Interactive_UI-Live_Web_Guide-f4f4f5?style=for-the-badge&labelColor=18181b" alt="Interactive Guide"></a>
</p>

<sub><b>Q'otro v1.2.0</b> · Complete English Guide</sub>

</div>
