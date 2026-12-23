<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="./assets/logo-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="./assets/logo.png">
  <img src="./assets/logo.png" width="190" alt="Q'otro Logo">
</picture>

# Q'otro

**An unusual, general-purpose standalone programming language.**<br>
Portal functions (`q'`) · Attributed signal I/O (`~>>` / `<<~`) · Computed Goto VM + Native ARM64 & x86-64 JIT · True Multithreading · C FFI · WebSockets · Audio/PNG/GUI · Package Manager.

<p>
  <a href="https://github.com/qetryz-q/qotro/releases/tag/v1.4.0"><img src="https://img.shields.io/badge/Release-v1.4.0-f4f4f5?style=for-the-badge&labelColor=18181b&logo=github&logoColor=white" alt="Release v1.4.0"></a>
  <a href="https://github.com/qetryz-q/qotro/actions/workflows/build-windows.yml"><img src="https://img.shields.io/github/actions/workflow/status/qetryz-q/qotro/build-windows.yml?branch=main&label=Windows%20Build&style=for-the-badge&labelColor=18181b&color=52525b&logo=windows&logoColor=white" alt="Windows Build"></a>
  <a href="https://github.com/qetryz-q/qotro/actions/workflows/benchmarks.yml"><img src="https://img.shields.io/badge/Benchmarks-CI_Verified-3f3f46?style=for-the-badge&labelColor=18181b&logo=speedtest&logoColor=white" alt="Benchmarks CI"></a>
  <img src="https://img.shields.io/badge/Zero_Deps-Standalone_Runtime-52525b?style=for-the-badge&labelColor=18181b&logo=c&logoColor=white" alt="Zero Dependencies">
  <img src="https://img.shields.io/badge/JIT-ARM64_%2B_Tier--2_x86--64-52525b?style=for-the-badge&labelColor=18181b" alt="ARM64 + Tier-2 x86-64 JIT">
  <img src="https://img.shields.io/badge/Tests-140%2F140_Passing-27272a?style=for-the-badge&labelColor=18181b" alt="Tests 140/140 Passing">
</p>

<p>
  <a href="./GUIDE_EN.md"><img src="https://img.shields.io/badge/EN_Complete_Guide-English-3f3f46?style=for-the-badge&labelColor=18181b" alt="English Guide"></a>
  <a href="./GUIDE_RU.md"><img src="https://img.shields.io/badge/RU_Полный_гайд-Русский-3f3f46?style=for-the-badge&labelColor=18181b" alt="Русский гайд"></a>
  <a href="https://qetryz-q.github.io/qotro/"><img src="https://img.shields.io/badge/WEB_Interactive_UI-Live_Web_Guide-f4f4f5?style=for-the-badge&labelColor=18181b" alt="Interactive Web Guide"></a>
  <a href="https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip"><img src="https://img.shields.io/badge/↓_Download-Windows_ZIP-f4f4f5?style=for-the-badge&labelColor=18181b&logo=windows&logoColor=white" alt="Download Windows ZIP"></a>
</p>

<table>
  <tr>
    <td align="center" width="25%"><b><code>3.78 ms</code></b><br><sub><code>float_loop</code> 5M · ≈ C <code>-O3</code></sub></td>
    <td align="center" width="25%"><b><code>1.09B it/s</code></b><br><sub>JIT integer loop (10M)</sub></td>
    <td align="center" width="25%"><b><code>30.5 ms</code></b><br><sub><code>fib(34)</code> · 1.6× faster than V8</sub></td>
    <td align="center" width="25%"><b><code>67.1×</code></b><br><sub>Peak speedup vs v1.3.0</sub></td>
  </tr>
</table>

</div>

---

Q'otro v1.4 is a self-contained, general-purpose programming language with **zero external dependencies**. It pairs an unmistakable portal syntax with full-stack systems engineering: a 64-bit tagged `QVal` runtime with Mark-and-Sweep GC, Computed Goto VM with hot-code auto-promotion to native **ARM64 and tiered x86-64 JIT** (Tier-2 unboxed register-based pass + Tier-1 inline caches for globals and form fields), isolated OS threads with channels and `select`, mutable `Bytes` buffers and C FFI (`dlopen`/`LoadLibrary`), raw TCP/UDP sockets, RFC 6455 WebSockets, dynamic TLS, subprocess pipes, Thompson NFA regex, native Deflate/Gzip/ZIP, zero-deps Audio/SFX synthesis, PNG/BMP codecs, Immediate-Mode GUI (`std/ui.qo`), clipboard & file dialogs, static type checking (`qotro check`), profiler (`qotro profile`), package manager (`qotro pkg`), built-in LSP (`qotro lsp`), and single-binary **QVFS** bundling.

## At a Glance

```qotro
link "std/math.qo"

;; Portal function: params & <attributes> on the left, name AT THE END
q'(n: int) <memo, pure> {
    | n <= 1 => ^ n
    | _      => ^ fib(n - 1) + fib(n - 2)
} => fib

;; Parallel worker thread communicating through a FIFO channel
ch := chan()
worker := go(q'(c, n) {
    send(c, fib(n))
}, ch, 32)
await(worker)

result := recv(ch) |> q'(v) => v + gcd(48, 18)
~>> <tag: "SIGNAL", color: "cyan", time: true> "Result = ${result}"
```

## Install & Update

### Linux & macOS

Requires `git` and `clang` or `gcc`:

```sh
curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh
```

Update anytime to the latest release:

```sh
qotro update
```

### Windows (PowerShell — no admin rights needed)

```powershell
$dir = "$env:LOCALAPPDATA\qotro"
New-Item -ItemType Directory -Force $dir | Out-Null
Invoke-WebRequest -Uri "https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip" -OutFile "$dir\qotro-windows.zip"
Expand-Archive -Path "$dir\qotro-windows.zip" -DestinationPath $dir -Force
Remove-Item "$dir\qotro-windows.zip"
$userPath = [Environment]::GetEnvironmentVariable("Path", "User")
if ($userPath -notlike "*$dir*") { [Environment]::SetEnvironmentVariable("Path", "$userPath;$dir", "User") }
$env:Path += ";$dir"
qotro --version
```

> [!TIP]
> Prefer a manual download? Grab [`qotro-windows.zip`](https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip) or standalone [`qotro.exe`](https://github.com/qetryz-q/qotro/releases/latest/download/qotro.exe) from the [Releases page](https://github.com/qetryz-q/qotro/releases/tag/latest). Launch `qotro-studio.bat` inside the extracted folder for the visual Web IDE and built-in interactive guide.

## CLI Usage

```sh
qotro app.qo [args...]                          # run (VM default + auto-JIT on hot functions)
qotro --vm app.qo                               # run on Computed Goto bytecode VM
qotro --jit app.qo                              # force eager native ARM64 / x86-64 JIT
qotro check app.qo                              # static type & syntax check without running
qotro profile app.qo [args...]                  # run with function-level latency & tier profiler
qotro pkg <init|add|install|list|remove>        # zero-deps package manager (qotro.toml + GitHub)
qotro lsp                                       # built-in JSON-RPC 2.0 Language Server
qotro build app.qo [-o app] [--asset data.txt]  # bundle link/std modules + assets into 1 executable
qotro                                           # interactive multi-line REPL (q'~>)
qotro --version                                 # print version and backend
qotro-studio                                    # launch Q'otro Studio IDE + /guide (127.0.0.1:8765)
```

## 6-Glyph Quick-Start Cheat Sheet

Q'otro replaces common keywords with 6 compact symbols — once you know them, any `.qo` file is easy to read:

| Glyph / Feature | Q'otro v1.3 Syntax |
| :--- | :--- |
| Comments | `;; line comment` and nested `;* block *;` |
| Bindings | `x := 10` (mutable), `PI ::= 3.14` (const), `x: int := 1`, `(a, b) := (1, 2)` |
| **1. Portal Functions (`q'`)** | `q'(n: int) <memo> { \| n <= 1 => ^ n \| _ => ^ fib(n - 1) + fib(n - 2) } => fib` |
| Short / Lambda | `q'(x) => x * 2 => dbl` and `inc := q'(x) => x + 1` |
| **2. Signal I/O (`~>>` / `<<~`)** | `~>> <tag: "OK", color: "cyan", time: true> "Ready"` and `<<~ <prompt: "> ", as: "int">` |
| **3. Branching (`?` / `?!` / `!`)** | `? cond { ... } ?! other { ... } ! { ... }` |
| **4. Pattern Matching (`??`)** | `?? v { \| 0 => "zero" \| 1 \| 2 => "tiny" \| 3..=9 => "digit" \| (a, b) => "${a}:${b}" \| _ => "other" }` |
| **5. Orbits / Loops (`@`)** | `@ cond { ... }`, `@ x <- 0..10 { ... }`, `@ (k, v) <- m { ... }`, `stop`, `skip` |
| **6. Pipelines (`\|>` / `<\|` / `>>`)** | `5 \|> dbl \|> inc`, `dbl <\| 5`, `h := dbl >> inc` |
| Forms & Methods | `form Vec2 { x: float = 0.0, y: float = 0.0 }` and `q'(self: Vec2 :: dx) { self.x += dx } => Vec2::move` |
| Multithreading & Channels | `ch := chan()`, `t := go(fn, ch, x)`, `send(ch, v)`, `recv(ch)`, `select([c1, c2], ms)`, `await(t)` |
| Bytes & C FFI | `b := bytes(16)`, `bytes_set_u32_le(b, 0, 0xCAFE)`, `lib := ffi_open(...)`, `ffi_bind(...)` |
| Structured Errors | `guard { fault "boom" } trap e { ~>> e }` |
| Modules & Stdlib | `link "std/math.qo"`, `link "std/collections.qo"`, `link "std/crypto.qo"`, `link "std/test.qo"` |

## Function Attributes `<...>` & Signal Channels

Attach declarative superpowers directly after `q'(...)`:

| Attribute | Effect |
| :--- | :--- |
| `<memo>` | Automatic argument-keyed memoization cache |
| `<pure>` | Blocks I/O, network, files, `rand`, `sleep`, and outer mutations (throws catchable `fault`) |
| `<trace>` | Prints live indented call/return traces (`~> fn(...)` / `<= fn => res`) |
| `<once>` | Computes the body once and caches the result forever |
| `<retry: N>` | Automatically retries on `fault` up to `N` times before propagating |
| `<state: x = 0>` / `<state(a = 0, b = "ok")>` | Persistent private state cells attached to the closure |

Signal channel attributes:
- **`~>>` output**: `tag`, `color` (`red`/`green`/`yellow`/`blue`/`magenta`/`cyan`/`white`/`gray`/`bold`), `end`, `sep`, `to` (`"out"`, `"err"`, `"file:path"`, `"file!:path"`), `time`, `repeat`, `json`, `pad`
- **`<<~` input**: `prompt`, `as` (`"str"`, `"int"`, `"float"`), `default`

## Standard Library (`std/`)

| Module | Exports |
| :--- | :--- |
| [`std/math.qo`](./std/math.qo) | `PI`, `TAU`, `E`, `PHI`, `deg2rad`, `rad2deg`, `lerp`, `inv_lerp`, `remap`, `smoothstep`, `gcd`, `lcm`, `is_prime`, `factorial`, `sum`, `mean`, `median`, `vec2_dot`, `vec2_dist` |
| [`std/collections.qo`](./std/collections.qo) | `reverse`, `unique`, `flatten`, `chunk`, `take`, `drop`, `count_by`, `group_by`, `range_step`, `merge_maps`, `entries`, `from_entries` |
| [`std/crypto.qo`](./std/crypto.qo) | `fnv1a`, `djb2`, `hex_encode`, `hex_decode`, `base64_encode`, `base64_decode`, `xor_cipher` |
| [`std/test.qo`](./std/test.qo) | `assert_eq`, `assert_true`, `assert_fault`, `test_summary` |
| [`std/regex.qo`](./std/regex.qo) | `regex_compile`, `Regex::test`, `Regex::find`, `Regex::find_all`, `regex_replace`, `regex_split`, `regex_full_match` |
| [`std/time.qo`](./std/time.qo) | `now_unix`, `now_ms`, `now_ns`, `format_iso_utc`, `is_leap_year`, `days_in_month`, `format_duration`, `stopwatch_start` |
| [`std/ui.qo`](./std/ui.qo) | `ui_ctx`, `ui_begin`, `ui_end`, `ui_panel`, `ui_label`, `ui_button`, `ui_checkbox`, `ui_slider`, `ui_progress`, `ui_textbox` |

---

## Benchmarks (v1.4.0)

Reproducible cross-language suite in [`benchmarks/compare/`](./benchmarks/compare/) — identical algorithms, uniform tiny warmup (10 iters / `fib(10)`), strict output verification, anti-folding barriers in C, **median of 3 runs**:

> [!NOTE]
> **Test Machine:** Windows 11 Pro x86_64 · **CPU:** AMD Ryzen 5 5600G with Radeon Graphics · **RAM:** 13.9 GB  
> **Runtimes:** Q'otro `1.4.0` (x86_64 JIT) · Baseline: Q'otro `1.3.0` (x86_64 JIT) · Node.js `v24.16.0` (V8) · Python `3.13.17` · GCC `16.2.0` (`-O3`)

| Benchmark | Q'otro v1.3.0 | **Q'otro v1.4.0** | Node.js v24.16 (V8) | Python 3.13.17 | C (`gcc 16.2 -O3`) | Speedup vs v1.3.0 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| `int_while` (20M) | 685.5 ms | **19.4 ms** | 26.0 ms | 1456.0 ms | 15.1 ms | **35.3×** |
| `int_range` (20M) | 493.0 ms | **18.2 ms** | 25.1 ms | 1219.1 ms | 15.0 ms | **27.1×** |
| `fib(34)` (recursive) | 1194.4 ms | **30.5 ms** | 49.7 ms | 723.3 ms | 14.7 ms | **39.2×** |
| `float_loop` (5M) | 253.7 ms | **3.78 ms** | 4.86 ms | 278.2 ms | 3.69 ms | **67.1×** |
| `arr_bench` (1M) | 104.6 ms | **17.7 ms** | 13.2 ms | 91.3 ms | 4.18 ms | **5.9×** |
| `form_bench` (2M) | 197.4 ms | **18.3 ms** | 5.92 ms | 104.8 ms | 1.36 ms | **10.8×** |

```text
Relative speed — shorter bar is faster (Q'otro v1.4.0 vs Node.js V8 vs Q'otro v1.3.0)

float_loop (5M)  v1.4.0  █                     3.78 ms  (≈ C gcc -O3: 3.69 ms)
                 V8      █▊                    4.86 ms
                 v1.3.0  ████████████████████  253.7 ms

fib(34)          v1.4.0  ██▍                   30.5 ms
                 V8      ███▉                  49.7 ms
                 v1.3.0  ████████████████████  1194.4 ms

int_range (20M)  v1.4.0  █▍                    18.2 ms
                 V8      ██                    25.1 ms
                 v1.3.0  ████████████████████  493.0 ms
```

*Methodology:* `int_while`, `int_range`, `fib`, and `float_loop` use explicit `: int` / `: float` annotations and execute on the **Tier-2 unboxed register-based x86-64 JIT**; `arr_bench` and `form_bench` run on the **Tier-1 JIT** with inline caches (`QFieldIC` / `QGlobalIC`) and inline array `push`/indexing.

<details>
<summary><b>Built-in Suite Output — <code>benchmarks/bench.qo</code> (v1.4.0)</b></summary>

| Benchmark | Time | Metric |
| :--- | ---: | :--- |
| JIT Loop (10M iters) | `9.2 ms` | **`1091.2 M it/s`** |
| JIT Recursive `fib(32)` | `12.0 ms` | `val=2178309` |
| Tensor MatMul 128×128 | `0.3 ms` | **`12.19 GFLOPS`** |
| Solve 32×32 + FFT 1024 | `<1 ms` | `dim=32` |
| MLP XOR Train (400 ep) | `6.9 ms` | `loss=0.0001` |
| Vision + QR + PNG | `0.6 ms` | `3521 B PNG` |

</details>

Reproduce locally or run independently on GitHub-hosted runners ([`benchmarks.yml`](./.github/workflows/benchmarks.yml)):

```sh
pwsh benchmarks/compare/run.ps1 -Runs 3   # Windows
sh benchmarks/compare/run.sh              # Linux / macOS
```

---

## Build & Test

```sh
make clean && make && make test
```

Verified on `aarch64` and `x86_64` (Linux, macOS, Windows) with **140/140 tests passing** (full VM + ARM64/x86-64 JIT parity).

---

## Complete Programming Guides

Ready to master Q'otro from your very first signal to multithreaded servers? Pick your preferred guide right here:

| Guide | Language | Format | Description |
| :--- | :--- | :--- | :--- |
| **[`GUIDE_EN.md`](./GUIDE_EN.md)** | English | Markdown | Full 17-chapter beginner-friendly manual with tables, tips, and 3 complete mini-projects |
| **[`GUIDE_RU.md`](./GUIDE_RU.md)** | Русский | Markdown | Подробное руководство с нуля (17 глав) с таблицами, советами и 3 готовыми мини-проектами |
| **[Interactive Web Guide (Online)](https://qetryz-q.github.io/qotro/)** | EN / RU | Live Web UI | Searchable dark/light web guide with instant EN/RU switch, syntax highlighting & copy buttons (offline copy: [`docs/index.html`](./docs/index.html), local `qotro-studio` → `http://127.0.0.1:8765/guide`) |

<p align="center">
  <a href="./GUIDE_EN.md"><img src="./assets/logo-icon-dark.png" width="32" alt="Q'otro"></a><br>
  <a href="./GUIDE_EN.md"><img src="https://img.shields.io/badge/Read_GUIDE__EN.md-English_Manual-3f3f46?style=for-the-badge&labelColor=18181b" alt="Read GUIDE_EN.md"></a>
  <a href="./GUIDE_RU.md"><img src="https://img.shields.io/badge/Читать_GUIDE__RU.md-Русское_руководство-3f3f46?style=for-the-badge&labelColor=18181b" alt="Читать GUIDE_RU.md"></a>
  <a href="https://qetryz-q.github.io/qotro/"><img src="https://img.shields.io/badge/Open_Live_Web_Guide-Online-f4f4f5?style=for-the-badge&labelColor=18181b" alt="Open Web Guide"></a>
</p>

<div align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="./assets/logo-dark.png">
    <source media="(prefers-color-scheme: light)" srcset="./assets/logo.png">
    <img src="./assets/logo.png" width="64" alt="Q'otro Emblem">
  </picture>
  <br>
  <sub><b>Q'otro v1.4.0</b> — Q'otro Programming Language / Язык программирования Q'otro · Standalone general-purpose language & runtime. · <a href="https://qetryz-q.github.io/qotro/llms.txt">llms.txt</a> · <a href="https://qetryz-q.github.io/qotro/sitemap.xml">sitemap.xml</a></sub>
</div>


## Built-in Standard Ecosystem (v1.4)

Everything works out of the box with zero external packages:

| Domain | Modules & Tools | Highlights |
|---|---|---|
| **Tensors & Numerical Computing** | `std/np.qo`, native `tensor_*` | Dense N-D tensors, `matmul`, `transpose`, `softmax`, linear solver `solve`, radix-2 `fft`, correlation & linear regression |
| **DataFrames & Analytics** | `std/df.qo` | CSV/JSON parsing & export, `select`, `filter`, `sort_by`, `with_col`, `group_by`, `agg`, `describe`, ASCII tables |
| **Charts & Visualization** | `std/plot.qo` | Vector SVG charts (`plot_line_svg`, `plot_bar_svg`, `plot_scatter_svg`) and direct PNG rendering |
| **Neural Networks** | `std/nn.qo` | Multi-layer perceptron (`nn_mlp`), `tanh`/`sigmoid`, MSE loss, Adam optimizer (`nn_fit`, `nn_predict`) |
| **CLI, Paths & Utilities** | `std/rich.qo`, `std/tqdm.qo`, `std/path.qo`, `std/uuid.qo`, `std/iter.qo` | ANSI styling, panels, tables, progress bars, retries, cross-platform paths, UUID v4, counters, deques, iterators |
| **Testing & Formatting** | `std/faker.qo`, `std/mock.qo`, `qotro fmt` | Seeded synthetic data, time freezing, HTTP mocking, and built-in code formatter (`qotro fmt [--check]`) |
| **Web, Scraping, Queues & Bots** | `std/httpx.qo`, `std/scrape.qo`, `std/queue.qo`, `std/bot.qo` | Concurrent HTTP client, HTML parser & CSS-lite selectors, parallel OS-thread task queues, Telegram Bot dispatcher |
| **Imaging, Vision & QR** | `std/img.qo`, native `img_*` | Bilinear resize, crop, rotate, flip, grayscale, blur, Sobel edge detection, threshold, and native QR code generator |
