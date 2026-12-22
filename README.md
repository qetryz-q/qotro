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

Installs or updates `qotro`, `qotro-studio`, user `PATH`, and automatic syntax highlighting for **Visual Studio** and **VS Code**:

```powershell
$d="$env:LOCALAPPDATA\qotro"; mkdir $d -Force | Out-Null; curl.exe -kfsSL https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip -o "$d\q.zip"; Expand-Archive "$d\q.zip" $d -Force; rm "$d\q.zip"; $p=[Environment]::GetEnvironmentVariable("Path","User"); if($p -notlike "*$d*"){[Environment]::SetEnvironmentVariable("Path","$p;$d","User")}; $env:Path+=";$d"; $vs="$env:USERPROFILE\.vs\Extensions\qotro"; $vc="$env:USERPROFILE\.vscode\extensions\qotro"; mkdir $vs,$vc -Force | Out-Null; cp -Recurse "$d\editors\vscode\*" $vs -Force; cp -Recurse "$d\editors\vscode\*" $vc -Force; qotro --version
```

If `curl.exe` is blocked by a firewall or proxy, download `qotro-windows.zip` in your browser from [GitHub Releases](https://github.com/qetryz-q/qotro/releases/latest) and run:

```powershell
$d="$env:LOCALAPPDATA\qotro"; mkdir $d -Force | Out-Null; Expand-Archive "$env:USERPROFILE\Downloads\qotro-windows.zip" $d -Force; $p=[Environment]::GetEnvironmentVariable("Path","User"); if($p -notlike "*$d*"){[Environment]::SetEnvironmentVariable("Path","$p;$d","User")}; $env:Path+=";$d"; $vs="$env:USERPROFILE\.vs\Extensions\qotro"; $vc="$env:USERPROFILE\.vscode\extensions\qotro"; mkdir $vs,$vc -Force | Out-Null; cp -Recurse "$d\editors\vscode\*" $vs -Force; cp -Recurse "$d\editors\vscode\*" $vc -Force; qotro --version
```

Restart Visual Studio or VS Code after installing to enable `.qo` syntax highlighting. To update later, re-run the same command.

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
- **Editor Support**: TextMate syntax highlighting for Visual Studio and VS Code (`editors/vscode/`)

## Build & Test

```sh
make && make test && make install
```
