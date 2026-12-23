# Q'otro v1.4.0 — Complete Guide from Scratch

> **Q'otro** (`.qo`) is an unusual, general-purpose programming language with zero external dependencies and a complete built-in standard library.

> 🌐 [Interactive Web Guide](https://qetryz-q.github.io/qotro/) · 🇷🇺 [Русское руководство (`GUIDE_RU.md`)](./GUIDE_RU.md) · 📦 [GitHub Repository](https://github.com/qetryz-q/qotro)

## Table of Contents

- [01. What is Q'otro, Installation & Your First Program](#start)
- [02. Variables, Constants, Types & Operators](#basics)
- [03. Output (~>>) & User Input (<<~)](#io)
- [04. Functions (q'), Return (^), Guard Arms & Lambdas](#functions)
- [05. Conditions (?, ?!, !) & Pattern Matching (??)](#control)
- [06. Loops (@), Ranges, stop & skip](#loops)
- [07. Arrays, Tuples, Maps & String Builtins](#collections)
- [08. Structs (form) & Methods](#forms)
- [09. Error Handling (guard, trap, fault)](#errors)
- [10. Function Attributes (<...>) & Pipelines (|>, <|, >>)](#attrs_pipes)
- [11. Modules (link), Standard Library & Package Manager](#modules)
- [12. Multithreading, Channels & select](#threads)
- [13. Binary Data (Bytes) & C FFI](#bytes_ffi)
- [14. Files, JSON, KV Database, Regex, Time & ZIP](#storage_sys)
- [15. Networking (HTTP, TCP/UDP, WebSockets) & Subprocesses](#net_proc)
- [16. 2D Graphics, Audio/SFX, PNG/BMP & GUI (std/ui.qo)](#graphics_audio)
- [17. CLI Tools, JIT, Single-Binary Builds & 3 Complete Projects](#tools_projects)
- [18. Built-in Ecosystem: Tensors, DataFrames, Charts, ML, Web, Vision & Formatter](#ecosystem)
- [19. Tier-2 x86-64 JIT, Performance & Benchmarks (v1.4)](#benchmarks)

<a id="start"></a>

## 01. What is Q'otro, Installation & Your First Program

**Q'otro** (`.qo`) is an unusual, general-purpose programming language with **zero external dependencies**. You can use it for CLI tools, scripts, multithreaded network servers, binary protocols, 2D games, desktop utilities, and single-file executables.

Its syntax uses short, expressive symbols instead of verbose keywords. Once you learn **6 core symbols**, reading and writing Q'otro becomes fast and predictable.

### Core Syntax Cheat Sheet

| Concept | Description | Q'otro (.qo) |
| :--- | :--- | :--- |
| Comment | Single-line & nested block notes | `;; comment` (block: `;* ... *;`) |
| Create variable | Declare mutable binding | `x := 10` (reassign later with `x = 20`) |
| Constant | Immutable binding | `PI ::= 3.14` |
| Print output | Send formatted text or JSON | `~>> "Hi ${x}"` |
| Read user input | Prompt with optional type & default | `<<~ <prompt: "Name: ">` |
| If / Else if / Else | Conditional branching | `? cond { } ?! other { } ! { }` |
| Loop | Condition, range, array, or map | `@ i <- 0..5 { }` / `@ c { }` |
| Function & return | Parameters left, name right, `^` returns | `q'(a, b) { ^ a + b } => add` |
| Error handling | Structured exception capture | `guard { ... } trap e { ... }` |

### Installation

**Linux and macOS**:

**Terminal (Linux / macOS)**
```sh
curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh
qotro --version
```

**Windows (PowerShell, no admin rights required)**:

**PowerShell (Windows)**
```sh
$dir = "$env:LOCALAPPDATA\qotro"
New-Item -ItemType Directory -Force $dir | Out-Null
Invoke-WebRequest -Uri "https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip" -OutFile "$dir\qotro-windows.zip"
Expand-Archive -Path "$dir\qotro-windows.zip" -DestinationPath $dir -Force
Remove-Item "$dir\qotro-windows.zip"
& "$dir\qotro.exe" --version
```

### Your first program

Create a file named `hello.qo`. Notice that Q'otro does **not** require a `main()` function or semicolons at the end of lines — code runs from top to bottom:

**hello.qo**
```qotro
;; Single-line comments start with two semicolons
;* Block comments can span multiple lines
   and even ;* be nested inside each other *; *;

name := "World"
~>> "Hello, ${name}!"
~>> "2 + 2 = ${2 + 2}"
```
*Output:*
```text
Hello, World!
2 + 2 = 4
```

Run it from your terminal:

**Run**
```sh
qotro hello.qo
```

> [!TIP]
> **Interactive playground (REPL):** Run `qotro` with no arguments to open the interactive REPL (`q'~>`). Type any expression or multi-line block and press Enter to test ideas immediately.

<a id="basics"></a>

## 02. Variables, Constants, Types & Operators

In Q'otro, **creating** a variable and **changing** an existing variable use different operators. This prevents accidental typos from silently creating new variables.

- `x := 10` — **declare** a new mutable variable `x`.
- `x = 20` — **reassign** an already declared variable `x`.
- `PI ::= 3.14159` — **declare a constant** (cannot be reassigned later).

**variables.qo**
```qotro
score := 0          ;; create variable
score = score + 10  ;; update it
score += 5          ;; shorthand update (+=, -=, *=, /=)

MAX_HP ::= 100      ;; constant

;; Optional type annotations (checked by `qotro check`)
level: int := 3
ratio: float := 0.75
active: bool := true

;; Destructuring: unpack a tuple or array into multiple variables
(x, y) := (10, 20)
~>> "score=${score}, max=${MAX_HP}, pos=(${x}, ${y})"
```
*Output:*
```text
score=15, max=100, pos=(10, 20)
```

> [!WARNING]
> **Common Mistake:** Writing `x = 10` without first declaring `x := ...` causes an error (`undefined variable`), and reassigning a `::=` constant also causes an error.

### Built-in Data Types

| Type | Example | Description |
| :--- | :--- | :--- |
| `int` | `42`, `-7`, `0xFF`, `0b1010` | 64-bit signed integer (supports hex `0x` and binary `0b`) |
| `float` | `3.14`, `-0.5` | 64-bit floating-point number |
| `bool` | `true`, `false` | Boolean truth value |
| `str` | `"hello"`, `"sum=${a+b}"` | UTF-8 string with `${...}` interpolation |
| `nil` | `nil` | Absence of a value (empty / absent value) |
| `array` | `[1, 2, 3]` | Ordered, mutable dynamic list |
| `tuple` | `(10, "ok")` | Lightweight fixed group of values |
| `map` | `{ "a": 1, "b": 2 }` | Key-value dictionary / hash map |
| `Bytes` | `bytes(16)` | Mutable raw binary byte buffer |

### String Interpolation & Type Conversion

Any expression inside `${...}` inside double quotes is evaluated and inserted into the string. Use `int()`, `float()`, `str()`, `bool()`, and `typeof()` to convert or inspect values.

**types_ops.qo**
```qotro
a := 7
b := 2
~>> "div=${a / b}, mod=${a % b}, pow=${pow(2, 8)}"
~>> "hex=${0xFF}, bin=${0b1010}"

raw := "42"
num := int(raw) + 8
~>> "num=${num}, type=${typeof(num)}"

;; Logic operators: && (and), || (or), ! (not)
is_valid := num > 40 && !(a == b)
~>> "valid=${is_valid}"
```
*Output:*
```text
div=3.5, mod=1, pow=256
hex=255, bin=10
num=50, type=int
valid=true
```

<a id="io"></a>

## 03. Output (~>>) & User Input (<<~)

Think of `~>>` as **sending data out** (printing to the terminal or a file), and `<<~` as **pulling data in** (reading from the user). Both accept optional formatting attributes inside `<...>`.

### Printing with ~>>

**output.qo**
```qotro
;; Basic print (adds a newline automatically)
~>> "Simple message"

;; Multiple values separated by a custom separator
~>> <sep: " | "> ["Alice", 24, true]

;; Styled log with tag, color, and timestamp
~>> <tag: "INFO", color: "cyan", time: true> "Server started"

;; Print as JSON or write directly to a file
~>> <json: true> { "user": "alex", "ok": true }
~>> <to: "file:app.log", tag: "LOG"> "Saved a line"
~>> <repeat: 20, end: "\n"> "-"
```
*Output:*
```text
Simple message
Alice | 24 | true
[12:30:05] [INFO] Server started
{"user":"alex","ok":true}
--------------------
```

| Attribute on ~>> | What it does |
| :--- | :--- |
| `tag: "OK"` | Prefixes output with `[OK]` |
| `color: "cyan"` | ANSI color: `red`, `green`, `yellow`, `blue`, `magenta`, `cyan`, `white`, `gray`, `bold` |
| `time: true` | Prepends current `[HH:MM:SS]` timestamp |
| `sep: ", "` | Separator between multiple arguments (default: space) |
| `end: ""` | Ending string instead of newline `\n` |
| `json: true` | Formats maps/arrays as JSON text |
| `repeat: N` | Repeats the output N times |
| `pad: N` | Pads output width to N characters |
| `to: "..."` | `"out"`, `"err"`, `"file:path"` (append), `"file!:path"` (overwrite) |

### Reading Input with <<~

Use `<<~` to read a line from the keyboard. You can show a prompt, automatically convert to `int` or `float`, and provide a `default` fallback if the user presses Enter on an empty line:

**input.qo**
```qotro
name := <<~ <prompt: "Your name: ", default: "Guest">
age  := <<~ <prompt: "Your age: ", as: "int", default: 18>

~>> <color: "green"> "Welcome, ${name}! In 5 years you will be ${age + 5}."
```
*Output:*
```text
Your name: Alex
Your age: 20
Welcome, Alex! In 5 years you will be 25.
```

<a id="functions"></a>

## 04. Functions (q'), Return (^), Guard Arms & Lambdas

Functions are the most distinctive part of Q'otro. Instead of putting the name at the beginning (`def add(a, b)`), Q'otro puts the **parameters on the left**, the **body in the middle**, and the **function name at the end after `=>`**:

`q'(params) { body } => function_name` — read it left-to-right as: *"Take these inputs, run this block, and bind the result as `function_name`."*

To return a value from a block function, use the caret symbol **`^`** (just like `return` in other languages).

**functions.qo**
```qotro
;; 1. Standard multi-line function
q'(a: int, b: int) : int {
    sum := a + b
    ^ sum
} => add

;; 2. Short one-line function (no braces, no ^ needed)
q'(x) => x * 2 => double

;; 3. Default parameter values
q'(name: str, greeting: str = "Hello") {
    ^ "${greeting}, ${name}!"
} => greet

~>> add(3, 4)
~>> double(15)
~>> greet("Sam")
~>> greet("Sam", "Hi")
```
*Output:*
```text
7
30
Hello, Sam!
Hi, Sam!
```

> [!WARNING]
> **Common Mistake: Forgetting ^:** Inside `{ ... }`, you must write `^ value` to return a result. If you leave out `^`, the function returns `nil`. Only short arrow functions (`q'(x) => expr => name`) return automatically.

### Guard Arms Inside Functions

When a function chooses between several cases (like recursion or grading), you can write clean **guard arms** starting with `|` directly inside `{ ... }`. Use `_` as the default fallback case:

**guards.qo**
```qotro
q'(score: int) : str {
    | score >= 90 => ^ "A"
    | score >= 75 => ^ "B"
    | score >= 60 => ^ "C"
    | _           => ^ "F"
} => letter_grade

;; Recursive factorial with guard arms
q'(n: int) : int {
    | n <= 1 => ^ 1
    | _      => ^ n * fact(n - 1)
} => fact

~>> "Grade: ${letter_grade(82)}, 5! = ${fact(5)}"
```
*Output:*
```text
Grade: B, 5! = 120
```

### Anonymous Functions (Lambdas) & Closures

Omit `=> name` to create a lambda value that you can store in a variable or pass directly to `map`, `filter`, or `go`:

**lambdas.qo**
```qotro
square := q'(x) => x * x

;; Closure capturing an outer variable
q'(factor: int) {
    ^ q'(x) => x * factor
} => make_multiplier

triple := make_multiplier(3)
~>> "square(6)=${square(6)}, triple(7)=${triple(7)}"
```
*Output:*
```text
square(6)=36, triple(7)=21
```

<a id="control"></a>

## 05. Conditions (?, ?!, !) & Pattern Matching (??)

Instead of `if`, `elif`, and `else`, Q'otro uses three intuitive punctuation marks:

- `? condition { ... }` — **if** (ask a question)
- `?! other_condition { ... }` — **else if** (otherwise ask another question)
- `! { ... }` — **else** (fallback when none matched)

**conditions.qo**
```qotro
temp := 18

? temp >= 25 {
    ~>> "Warm"
} ?! temp >= 12 {
    ~>> "Mild"
} ! {
    ~>> "Cold"
}
```
*Output:*
```text
Mild
```

> [!WARNING]
> **Common Mistake:** Always put `{ ... }` braces around the body of `?`, `?!`, and `!`. Also note that else-if is `?!`, not `elif`.

### Pattern Matching with ??

When you want to compare one value against many possibilities, use **`??`**. It supports exact values, multiple options (`1 | 2`), inclusive ranges (`3..=9`), tuple unpacking (`(x, 0)`), extra conditions (`?`), and the wildcard `_`.

Best of all, `??` returns a value, so you can assign it straight to a variable:

**match.qo**
```qotro
q'(code: int) : str {
    label := ?? code {
        | 200          => "OK"
        | 301 | 302    => "Redirect"
        | 400..=499    => "Client Error"
        | 500..=599    => "Server Error"
        | _            => "Unknown"
    }
    ^ label
} => http_label

;; Matching tuples with guards
point := (0, 5)
desc := ?? point {
    | (0, 0)         => "origin"
    | (0, y) ? y > 0 => "positive Y axis (${y})"
    | (x, y)         => "point (${x}, ${y})"
}

~>> http_label(404)
~>> desc
```
*Output:*
```text
Client Error
positive Y axis (5)
```

<a id="loops"></a>

## 06. Loops (@), Ranges, stop & skip

Q'otro uses a single loop symbol **`@`** for both `while` loops and `for` loops. You can also exit a loop early with **`stop`** (break) or jump to the next iteration with **`skip`** (continue).

### All 4 Loop Patterns

**loops.qo**
```qotro
;; 1. While-style loop (runs while condition is true)
n := 3
@ n > 0 {
    ~>> "Countdown: ${n}"
    n -= 1
}

;; 2. Range loop: 0..4 excludes 4 (0,1,2,3); 1..=4 includes 4 (1,2,3,4)
sum := 0
@ i <- 1..=5 {
    sum += i
}
~>> "Sum 1..=5 = ${sum}"

;; 3. Iterating an array with skip and stop
nums := [2, 5, 8, 11, 14]
@ v <- nums {
    ? v % 2 != 0 { skip }   ;; skip odd numbers
    ? v > 10     { stop }   ;; stop once > 10
    ~>> "Even <= 10: ${v}"
}

;; 4. Iterating a map with (key, value)
prices := { "apple": 3, "bread": 5 }
@ (item, price) <- prices {
    ~>> "${item}: $${price}"
}
```
*Output:*
```text
Countdown: 3
Countdown: 2
Countdown: 1
Sum 1..=5 = 15
Even <= 10: 2
Even <= 10: 8
apple: $3
bread: $5
```

> [!TIP]
> **Remember `..` vs `..=`:** `0..5` produces `0, 1, 2, 3, 4` (handy for 0-based array indices `0..len(arr)`). `1..=5` produces `1, 2, 3, 4, 5` (includes the right endpoint).

<a id="collections"></a>

## 07. Arrays, Tuples, Maps & String Builtins

Q'otro includes dynamic **arrays**, lightweight **tuples**, and hash **maps** with a full set of built-in helper functions.

### Arrays

**arrays.qo**
```qotro
nums := [10, 20, 30]
push(nums, 40)
~>> "first=${nums[0]}, len=${len(nums)}, slice=${nums[1..3]}"

;; Functional helpers: map, filter, reduce
doubled := map(nums, q'(x) => x * 2)
big     := filter(doubled, q'(x) => x >= 50)
total   := reduce(big, 0, q'(acc, x) => acc + x)
~>> "doubled=${doubled}, big=${big}, total=${total}"
```
*Output:*
```text
first=10, len=4, slice=[20, 30]
doubled=[20, 40, 60, 80], big=[60, 80], total=140
```

### Maps (Dictionaries) & Strings

**maps_strings.qo**
```qotro
user := { "name": "Maya", "role": "dev" }
user["level"] = 5
~>> "has role? ${mhas(user, "role")}, keys=${mkeys(user)}"

;; Common string helpers
text := "  Hello, Q'otro!  "
clean := trim(text)
parts := split(clean, ", ")
~>> "upper=${upper(clean)}, parts=${parts}, joined=${join(parts, " - ")}"
```
*Output:*
```text
has role? true, keys=["name", "role", "level"]
upper=HELLO, Q'OTRO!, parts=["Hello", "Q'otro!"], joined=Hello - Q'otro!
```

> [!WARNING]
> **Watch out for `{ ... }`:** A standalone `{ ... }` expression is always a **map literal**, not a standalone code block. Use `{ ... }` as a block only after `q'(...)`, `?`, `?!`, `!`, `@`, `guard`, `trap`, or `form`.

<a id="forms"></a>

## 08. Structs (form) & Methods

Use **`form`** to define your own structured data types (structured record types with fields and methods). You can give fields types and default values.

To attach a method to a `form`, write `self: FormName` before `::` in the parameter list, and name the function `FormName::method_name` at the end.

**forms.qo**
```qotro
form Account {
    owner: str = "Anonymous"
    balance: float = 0.0
}

;; Attach methods using `self: Account :: ...` and `=> Account::name`
q'(self: Account :: amount: float) {
    self.balance += amount
} => Account::deposit

q'(self: Account :: amount: float) : bool {
    ? amount > self.balance {
        ^ false
    }
    self.balance -= amount
    ^ true
} => Account::withdraw

q'(self: Account) : str {
    ^ "${self.owner}: $${self.balance}"
} => Account::summary

acc := Account("Alex", 100.0)
acc.deposit(50.0)
ok := acc.withdraw(30.0)
~>> "ok=${ok} -> ${acc.summary()}"
```
*Output:*
```text
ok=true -> Alex: $120
```

> [!TIP]
> **When a method takes no extra arguments:** If a method only needs `self`, write `q'(self: Account) { ... } => Account::summary` without `::`.

<a id="errors"></a>

## 09. Error Handling (guard, trap, fault)

Errors in Q'otro work like `try` / `catch` / `throw`, using three clear words:

- `fault "reason"` — raise an error immediately.
- `guard { ... }` — run code that might fail.
- `trap e { ... }` — catch the error into variable `e` and recover cleanly.

**errors.qo**
```qotro
q'(a: float, b: float) : float {
    ? b == 0.0 {
        fault "Division by zero"
    }
    ^ a / b
} => safe_div

guard {
    ~>> safe_div(10.0, 2.0)
    ~>> safe_div(10.0, 0.0)   ;; triggers fault
    ~>> "This line is skipped"
} trap err {
    ~>> <tag: "ERR", color: "red"> "Caught: ${err}"
}

~>> "Program continues normally!"
```
*Output:*
```text
5
[ERR] Caught: Division by zero
Program continues normally!
```

> [!TIP]
> **Works everywhere (VM and JIT):** `guard` / `trap` catches both your own `fault` errors and runtime errors (such as missing files, invalid JSON, or network timeouts) identically in both the VM and native ARM64/x86-64 JIT.

<a id="attrs_pipes"></a>

## 10. Function Attributes (<...>) & Pipelines (|>, <|, >>)

You can attach declarative **attributes** right after `q'(...)` to add caching, purity checks, call tracing, retries, or private persistent state — without writing boilerplate code.

| Attribute | What it does |
| :--- | :--- |
| `<memo>` | Caches return values by arguments (makes recursion like Fibonacci instant) |
| `<pure>` | Blocks I/O, files, network, `rand`, `sleep`, and outer mutations (throws `fault`) |
| `<trace>` | Prints indented call & return logs automatically for debugging |
| `<once>` | Runs the body only once and returns the cached result on every later call |
| `<retry: N>` | Automatically retries on `fault` up to `N` times before failing |
| `<state: x = 0>` | Attaches a persistent private variable (`x`) to the function across calls |

**attributes.qo**
```qotro
;; <memo> caches results; <pure> guarantees no side effects
q'(n: int) <memo, pure> {
    | n <= 1 => ^ n
    | _      => ^ fib(n - 1) + fib(n - 2)
} => fib

;; <state> keeps a private counter without global variables
q'() <state: count = 0> {
    count += 1
    ^ count
} => next_id

;; <retry: 3> retries automatically if a fault happens
q'() <retry: 3, state: tries = 0> {
    tries += 1
    ? tries < 3 { fault "temporary glitch" }
    ^ "Succeeded on try #${tries}"
} => fetch_reliable

~>> "fib(35) = ${fib(35)}"
~>> "ids: ${next_id()}, ${next_id()}, ${next_id()}"
~>> fetch_reliable()
```
*Output:*
```text
fib(35) = 9227465
ids: 1, 2, 3
Succeeded on try #3
```

### Pipelines (|>, <|, >>)

Instead of deeply nested calls like `format(inc(double(5)))`, use **`|>`** to pass a value left-to-right through a chain of functions, **`<|`** for right-to-left application, and **`>>`** to combine two functions into a new one:

**pipelines.qo**
```qotro
q'(x) => x * 2 => double
q'(x) => x + 1 => inc

;; Forward pipeline: 5 -> double (10) -> inc (11)
a := 5 |> double |> inc

;; Compose two functions into a reusable pipeline
double_then_inc := double >> inc
b := double_then_inc(10)

~>> "a=${a}, b=${b}"
```
*Output:*
```text
a=11, b=21
```

<a id="modules"></a>

## 11. Modules (link), Standard Library & Package Manager

Split large programs into multiple `.qo` files and connect them with **`link`**. Each file is loaded once, even if linked from several places.

**app.qo**
```qotro
link "std/math.qo"
link "std/collections.qo"
link "std/crypto.qo"

~>> "gcd(48, 18) = ${gcd(48, 18)}"
~>> "unique = ${unique([1, 2, 2, 3, 1])}"
~>> "base64 = ${base64_encode("Q'otro v1.3")}"
```
*Output:*
```text
gcd(48, 18) = 6
unique = [1, 2, 3]
base64 = USdvdHJvIHYxLjI=
```

### Standard Library Modules (`std/`)

| Module | Key Functions |
| :--- | :--- |
| `std/math.qo` | `PI`, `TAU`, `lerp`, `remap`, `gcd`, `lcm`, `is_prime`, `factorial`, `sum`, `mean`, `median`, `vec2_dot`, `vec2_dist` |
| `std/collections.qo` | `reverse`, `unique`, `flatten`, `chunk`, `take`, `drop`, `count_by`, `group_by`, `merge_maps`, `entries` |
| `std/crypto.qo` | `fnv1a`, `djb2`, `hex_encode`, `hex_decode`, `base64_encode`, `base64_decode`, `xor_cipher` |
| `std/test.qo` | `assert_eq`, `assert_true`, `assert_fault`, `test_summary` |
| `std/regex.qo` | `regex_compile`, `Regex::test`, `Regex::find`, `Regex::find_all`, `regex_replace`, `regex_split` |
| `std/time.qo` | `now_unix`, `now_ms`, `format_iso_utc`, `is_leap_year`, `days_in_month`, `format_duration`, `stopwatch_start` |
| `std/ui.qo` | `ui_ctx`, `ui_begin`, `ui_end`, `ui_panel`, `ui_label`, `ui_button`, `ui_checkbox`, `ui_slider`, `ui_textbox` |

### Built-in Package Manager (`qotro pkg`)

Manage external GitHub packages via `qotro.toml`. Installed packages live in `qotro_modules/` and resolve automatically with `link "pkg_name"`:

**Terminal**
```sh
qotro pkg init my_app
qotro pkg add qetryz-q/qotro-sample
qotro pkg install
qotro pkg list
```

<a id="threads"></a>

## 12. Multithreading, Channels & select

Q'otro supports real OS threads (POSIX threads on Linux/macOS, Win32 threads on Windows). Each thread runs in an isolated VM and communicates safely through **FIFO channels** (`chan`, `send`, `recv`) — no manual mutexes needed.

**threads.qo**
```qotro
ch1 := chan()
ch2 := chan()

t1 := go(q'(c) {
    sleep(30)
    send(c, "from worker 1")
}, ch1)

t2 := go(q'(c) {
    sleep(10)
    send(c, "from worker 2")
}, ch2)

;; select waits for whichever channel delivers first (or timeout in ms)
res := select([ch1, ch2], 500)
~>> "First ready: index=${res["index"]}, value=${res["value"]}"

await(t1)
await(t2)
~>> "Remaining from ch1: ${recv(ch1)}"
```
*Output:*
```text
First ready: index=1, value=from worker 2
Remaining from ch1: from worker 1
```

> [!TIP]
> **Non-blocking receive:** Use `try_recv(ch)` when you want to check a channel without blocking (returns `nil` if empty), and `close_chan(ch)` to signal that no more items will be sent.

<a id="bytes_ffi"></a>

## 13. Binary Data (Bytes) & C FFI

**`Bytes`** is a mutable raw binary buffer for file formats, network packets, cryptography, and native C interop.

**bytes_demo.qo**
```qotro
buf := bytes(8)
bytes_set_u32_le(buf, 0, 0x12345678)
bytes_set_u16_be(buf, 4, 0xABCD)
buf[6] = 0xFF

~>> "hex = ${bytes_to_hex(buf)}"
~>> "u32_le = ${bytes_get_u32_le(buf, 0)}, u16_be = ${bytes_get_u16_be(buf, 4)}"

msg := bytes("Hello")
~>> "len=${len(msg)}, text=${bytes_to_str(msg)}"
```
*Output:*
```text
hex = 78563412abcdff00
u32_le = 305419896, u16_be = 43981
len=5, text=Hello
```

### Calling C Libraries Directly (C FFI)

Load any `.so`, `.dylib`, or `.dll` at runtime with `ffi_open` and bind C functions by signature (`i32`, `i64`, `f64`, `str`, `ptr`, `void`) — zero external dependencies required:

**ffi_demo.qo**
```qotro
;; Load standard math library (libm.so.6 on Linux, libSystem on macOS, msvcrt.dll on Windows)
lib := ffi_open("libm.so")
c_sqrt := ffi_bind(lib, "sqrt", "f64", ["f64"])
~>> "C sqrt(81.0) = ${c_sqrt(81.0)}"
ffi_close(lib)
```
*Output:*
```text
C sqrt(81.0) = 9
```

<a id="storage_sys"></a>

## 14. Files, JSON, KV Database, Regex, Time & ZIP

Everything you need for everyday scripts and backend tools is built directly into the runtime.

**files_json_kv.qo**
```qotro
;; 1. Files & JSON
data := { "app": "qotro", "version": "1.3.0", "tags": ["c", "jit"] }
write_file("config.json", json_stringify(data))
loaded := json_parse(read_file("config.json"))
~>> "Loaded app: ${loaded["app"]} v${loaded["version"]}"

;; 2. Built-in persistent Key-Value database
db := kv_open("notes.qkv")
kv_set(db, "todo:1", "Finish Q'otro app")
~>> "From KV: ${kv_get(db, "todo:1")}"
```
*Output:*
```text
Loaded app: qotro v1.3.0
From KV: Finish Q'otro app
```

### Regex, Time & ZIP Archives

**regex_time_zip.qo**
```qotro
link "std/regex.qo"
link "std/time.qo"

;; Regular expressions (linear-time NFA engine)
rx := regex_compile("[a-z]+@[a-z]+\.[a-z]+")
~>> "Found email: ${rx.find("Contact: dev@qotro.org now")}"

;; Time & formatting
~>> "UTC now: ${format_iso_utc(now_unix())}"

;; Native ZIP archive creation & extraction
z := zip_create({ "hello.txt": "Inside ZIP!" })
bytes_write_file("archive.zip", z)
~>> "Extracted: ${bytes_to_str(zip_extract(z, "hello.txt"))}"
```
*Output:*
```text
Found email: dev@qotro.org
UTC now: 2026-12-23T08:00:00Z
Extracted: Inside ZIP!
```

<a id="net_proc"></a>

## 15. Networking (HTTP, TCP/UDP, WebSockets) & Subprocesses

Q'otro includes HTTP/HTTPS clients & servers, raw TCP/UDP sockets, RFC 6455 WebSockets, dynamic TLS, and full subprocess pipes.

**http_server.qo**
```qotro
;; Minimal JSON API server on port 8080
srv := http_listen("127.0.0.1", 8080)
~>> "Listening on http://127.0.0.1:8080"
@ true {
    req := http_accept(srv)
    ? http_path(req) == "/ping" {
        http_send(req, "application/json", json_stringify({ "pong": true }))
    } ! {
        http_send_status(req, 404, "text/plain", "Not Found")
    }
}
```

### TCP Sockets, WebSockets & Subprocesses

**net_and_proc.qo**
```qotro
;; Run an external command and capture stdout, stderr, and exit code
res := proc_run("echo", ["Hello from subprocess"])
~>> "exit=${res["code"]}, out=${trim(res["stdout"])}"

;; WebSocket client example (connect -> send -> receive)
;; ws := ws_connect("ws://127.0.0.1:9000/chat")
;; ws_send(ws, "Hello!")
;; ~>> ws_recv(ws)
;; ws_close(ws)
```
*Output:*
```text
exit=0, out=Hello from subprocess
```

<a id="graphics_audio"></a>

## 16. 2D Graphics, Audio/SFX, PNG/BMP & GUI (std/ui.qo)

Build interactive 2D games and desktop tools with zero external frameworks. Q'otro includes a 2D window framebuffer, smooth `frame_begin`/`delta_time`/`fps` loop, keyboard/mouse state, native PNG/BMP image loading, a sound effects synthesizer (`sfx_tone`), clipboard/file dialogs, and Immediate-Mode GUI widgets in `std/ui.qo`.

**gui_demo.qo**
```qotro
link "std/ui.qo"

win_open(640, 400, "Q'otro App")
ui := ui_ctx()
volume := 0.5
muted := false

@ win_poll() {
    dt := frame_begin(60)
    win_clear(rgb(24, 24, 28))
    ui_begin(ui)

    ui_panel(ui, 20, 20, 300, 220, "Audio Controls")
    ui_label(ui, 36, 62, "FPS: ${int(fps())}  dt=${dt}")
    volume = ui_slider(ui, 36, 95, 240, "Volume", volume, 0.0, 1.0)
    muted  = ui_checkbox(ui, 36, 138, "Mute audio", muted)

    ? ui_button(ui, 36, 175, 140, 34, "Test Beep") && !muted {
        audio_play(sfx_tone("sine", 440.0, 150.0, volume), 44100, 1)
    }

    ui_end(ui)
    win_present()
}
win_close()
```

<a id="tools_projects"></a>

## 17. CLI Tools, JIT, Single-Binary Builds & 3 Complete Projects

By default, `qotro app.qo` starts instantly on the bytecode VM and automatically compiles hot functions to native **ARM64** or **x86-64** machine code.

| Command | Purpose |
| :--- | :--- |
| `qotro app.qo [args]` | Run with bytecode VM + automatic hot-code JIT |
| `qotro --vm app.qo` | Force pure bytecode VM mode |
| `qotro --jit app.qo` | Force eager native ARM64 / x86-64 JIT |
| `qotro check app.qo` | Static type & syntax check without running |
| `qotro profile app.qo` | Measure per-function call count, time, and JIT tier |
| `qotro build app.qo -o app --asset data.txt` | Pack code, `std/` modules & assets into 1 executable |
| `qotro lsp` | Built-in JSON-RPC 2.0 Language Server for editors |
| `qotro update` | Self-update to the latest release |

### Project 1: Persistent CLI Task Manager

**tasks.qo**
```qotro
db := kv_open("tasks.qkv")

q'(title: str) {
    id := "task:${len(kv_keys(db)) + 1}"
    kv_set(db, id, title)
    ~>> <tag: "ADD", color: "green"> "${id} -> ${title}"
} => add_task

q'() {
    @ k <- kv_keys(db) {
        ~>> "- [${k}] ${kv_get(db, k)}"
    }
} => list_tasks

add_task("Learn Q'otro syntax")
add_task("Build first CLI tool")
list_tasks()
```
*Output:*
```text
[ADD] task:1 -> Learn Q'otro syntax
[ADD] task:2 -> Build first CLI tool
- [task:1] Learn Q'otro syntax
- [task:2] Build first CLI tool
```

### Project 2: Parallel Worker Pool with Channels

**pool.qo**
```qotro
link "std/math.qo"

results := chan()
tasks := [10007, 10009, 10037, 10039]
workers := []

@ n <- tasks {
    t := go(q'(ch, num) {
        send(ch, (num, is_prime(num)))
    }, results, n)
    push(workers, t)
}

@ t <- workers { await(t) }

@ _ <- 0..len(tasks) {
    (num, prime) := recv(results)
    ~>> "${num} -> prime=${prime}"
}
```
*Output:*
```text
10007 -> prime=true
10009 -> prime=true
10037 -> prime=true
10039 -> prime=true
```

### Project 3: Mini Expression Calculator with Error Handling

**calc.qo**
```qotro
q'(op: str, a: float, b: float) : float {
    ? op == "/" && b == 0.0 { fault "cannot divide by zero" }
    res := ?? op {
        | "+" => a + b
        | "-" => a - b
        | "*" => a * b
        | "/" => a / b
        | _   => nil
    }
    ? res == nil { fault "unknown operator: ${op}" }
    ^ res
} => calc

guard {
    ~>> "12 * 4 = ${calc("*", 12.0, 4.0)}"
    ~>> "10 / 0 = ${calc("/", 10.0, 0.0)}"
} trap err {
    ~>> <tag: "CALC", color: "yellow"> "Error: ${err}"
}
```
*Output:*
```text
12 * 4 = 48
[CALC] Error: cannot divide by zero
```

---

## 18. Built-in Ecosystem: Tensors, DataFrames, Charts, ML, Web, Vision & Formatter

Q'otro v1.4 bundles a full suite of standard modules ready to use with `link`:

- **Tensors & Math (`std/np.qo`)**: `np_array`, `np_matmul`, `np_T`, `np_softmax`, `np_solve`, `np_fft`, `np_corr`, `np_linreg`.
- **DataFrames (`std/df.qo`)**: `df_parse_csv`, `df_read_csv`, `df_filter`, `df_sort_by`, `df_with_col`, `df_agg`, `df_describe`, `df_format`.
- **Charts (`std/plot.qo`)**: `plot_line_svg`, `plot_bar_svg`, `plot_scatter_svg`, `plot_line_png`, `plot_save_png`.
- **Neural Networks (`std/nn.qo`)**: `nn_mlp`, `nn_forward`, `nn_fit` (Adam optimizer), `nn_predict`.
- **CLI & Utilities (`std/rich.qo`, `std/tqdm.qo`, `std/path.qo`, `std/uuid.qo`, `std/iter.qo`)**: styled panels & tables, progress bars, retries, paths, UUID v4, counters, deques.
- **Testing & Formatter (`std/faker.qo`, `std/mock.qo`, `qotro fmt`)**: deterministic test data, time freezing, HTTP mocks, and `qotro fmt [--check] <file.qo>`.
- **Web, Scraping, Queues & Bots (`std/httpx.qo`, `std/scrape.qo`, `std/queue.qo`, `std/bot.qo`)**: concurrent HTTP client, HTML parser/selectors, parallel task queues, Telegram Bot dispatcher.
- **Imaging & QR (`std/img.qo`)**: `img_resize`, `img_crop`, `img_rotate`, `img_grayscale`, `img_blur`, `img_edges`, `img_threshold`, `img_qr`, `img_qr_save`.

---

## 19. Tier-2 x86-64 JIT, Performance & Benchmarks (v1.4)

Q'otro v1.4 introduces a **Tier-2 unboxed register-based x86-64 JIT pass** for typed `: int` / `: float` functions (including direct `call rel32` self-recursion with depth checks), paired with **Tier-1 inline caches** (`QGlobalIC` / `QFieldIC`), inline array `push`/indexing, constant magic-multiply division/modulo, and a Windows 1 ms frame timer.

> **Test Machine (median of 3 runs):** Windows 11 Pro x86_64 | CPU: AMD Ryzen 5 5600G with Radeon Graphics | RAM: 13.9 GB | Q'otro 1.4.0 (x86_64 JIT) | Baseline: Q'otro 1.3.0 (x86_64 JIT) | Node.js v24.16.0 (V8) | Python 3.13.17 | GCC 16.2.0 (`-O3`)

| Benchmark | Q'otro v1.3.0 | **Q'otro v1.4.0** | Node.js v24.16 (V8) | Python 3.13.17 | C (`gcc 16.2 -O3`) | Speedup vs v1.3.0 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| `int_while` (20M) | 685.5 ms | **19.4 ms** | 26.0 ms | 1456.0 ms | 15.1 ms | **35.3x** |
| `int_range` (20M) | 493.0 ms | **18.2 ms** | 25.1 ms | 1219.1 ms | 15.0 ms | **27.1x** |
| `fib(34)` (recursive) | 1194.4 ms | **30.5 ms** | 49.7 ms | 723.3 ms | 14.7 ms | **39.2x** |
| `float_loop` (5M) | 253.7 ms | **3.78 ms** | 4.86 ms | 278.2 ms | 3.69 ms | **67.1x** |
| `arr_bench` (1M) | 104.6 ms | **17.7 ms** | 13.2 ms | 91.3 ms | 4.18 ms | **5.9x** |
| `form_bench` (2M) | 197.4 ms | **18.3 ms** | 5.92 ms | 104.8 ms | 1.36 ms | **10.8x** |

Reproduce locally:

```sh
pwsh benchmarks/compare/run.ps1 -Runs 3   # Windows
sh benchmarks/compare/run.sh              # Linux / macOS
```
