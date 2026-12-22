# Q'otro

A compact standalone programming language written in pure C with a Computed Goto bytecode VM and a native ARM64 JIT compiler — zero external libraries and zero Python dependencies.

## Install & Update

Works on Termux (Android), Linux, and macOS (requires `git` and `clang`/`gcc`):

```sh
curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh
```

Update to the latest version:

```sh
qotro update
```


### Windows (PowerShell One-Liner — No Admin Rights)

Install `qotro` and `qotro-studio` into your user `PATH`:

```powershell
$d="$env:LOCALAPPDATA\qotro"; mkdir $d -Force | Out-Null; curl.exe -kfsSL https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip -o "$d\q.zip"; Expand-Archive "$d\q.zip" $d -Force; rm "$d\q.zip"; $p=[Environment]::GetEnvironmentVariable("Path","User"); if($p -notlike "*$d*"){[Environment]::SetEnvironmentVariable("Path","$p;$d","User")}; $env:Path+=";$d"; qotro --version
```

Or download manually from [GitHub Releases](https://github.com/qetryz-q/qotro/releases/latest) (`qotro.exe` or `qotro-windows.zip`).

If `curl.exe` is blocked by a firewall, download `qotro-windows.zip` from [GitHub Releases](https://github.com/qetryz-q/qotro/releases/latest) in your browser and run in PowerShell:

```powershell
$d="$env:LOCALAPPDATA\qotro"; mkdir $d -Force | Out-Null; Expand-Archive "$env:USERPROFILE\Downloads\qotro-windows.zip" $d -Force; $p=[Environment]::GetEnvironmentVariable("Path","User"); if($p -notlike "*$d*"){[Environment]::SetEnvironmentVariable("Path","$p;$d","User")}; $env:Path+=";$d"; qotro --version
```

## Usage

```sh
qotro app.qo [args...]  # run (ARM64 JIT by default on aarch64)
qotro --vm app.qo       # run on bytecode VM
qotro                   # start interactive REPL (or qotro --repl)
qotro --version         # print version and backend
qotro-studio            # launch pure Q'otro web IDE (http://127.0.0.1:8765)
```

Executable scripts work via shebang:

```sh
#!/usr/bin/env qotro
out "Hello, Q'otro!"
```

## Features

- **Core**: per-function local scopes, `if` / `else if` / `else`, `loop`, `for x in arr`, `break` / `continue`, `true` / `false`, `fn` / `return` (recursion, optional typed params `s: str`, `m: map`), modules (`import "lib.qo"`), line-numbered syntax and type errors
- **Pipelines & I/O**: pipeline operator `|>` (`5 |> double |> out`), universal `out` (ints, strings, arrays, maps), `in`, auto `"a" + 2` concatenation
- **Arrays & Hash Maps**: `[1, 2, 3]`, `arr(n)`, `push(a, v)`, `len(a)`, `a[i]`, `map()`, `m["k"] = v`, `mget`, `mset`, `mhas`, `mdel`, `mlen`, `mkeys`
- **Strings**: `cat`, `str`, `num`, `slen`, `contains`, `replace`, `split`
- **Files, JSON & HTTP**: `read_file`, `write_file`, `file_exists`, `json_get`, `json_num`, `json_esc`, `http_get`, `http_post`, built-in HTTP server (`http_listen`, `http_accept`, `http_method`, `http_path`, `http_body`, `http_send`, `http_send_status`)
- **Floats & Mesorithm**: IEEE-754 `float` literals & arrays (`3.14`, `float`, `int`, `fnum`, `json_float`), mesorithm `mes(a, b, t)`, antimesorithm `ames(a, b, x)`, and midpoint operator `a ~> b`
- **System, Math & Memory**: `args`, `env`, `exec`, `mem_mark`, `mem_reset`, `time_ms`, `sleep`, `rand`, `abs`, `min`, `max`, `clamp`, `sqrt`

## Build & Test

```sh
make && make test && make install
```
