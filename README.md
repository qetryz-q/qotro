# Q'otro

A compact standalone programming language written in pure C with a Computed Goto bytecode VM, a native ARM64 JIT compiler, built-in 2D graphics, persistent storage, and single-binary app bundling — zero external libraries and zero Python dependencies.

## Install & Update

Works on Termux (Android), Linux, and macOS (requires `git` and `clang`/`gcc`):

```sh
curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh
```

Update to the latest version (Linux, macOS, Termux, and Windows):

```sh
qotro update
```

### Windows (PowerShell One-Liner — No Admin Rights)

Installs `qotro`, `qotro-studio`, user `PATH`, and automatic `.qo` syntax highlighting for **Visual Studio**, **VS Code**, **Notepad++**, **Cursor**, **VSCodium**, and **Sublime Text**:

```powershell
$d="$env:LOCALAPPDATA\qotro"; mkdir $d -Force | Out-Null; curl.exe -kfsSL https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip -o "$d\q.zip"; Expand-Archive "$d\q.zip" $d -Force; rm "$d\q.zip"; $p=[Environment]::GetEnvironmentVariable("Path","User"); if($p -notlike "*$d*"){[Environment]::SetEnvironmentVariable("Path","$p;$d","User")}; $env:Path+=";$d"; $vs="$env:USERPROFILE\.vs\Extensions\qotro"; $vc="$env:USERPROFILE\.vscode\extensions\qotro"; $np="$env:APPDATA\Notepad++\userDefineLangs"; mkdir $vs,$vc,$np -Force | Out-Null; cp -Recurse "$d\editors\vscode\*" $vs -Force; cp -Recurse "$d\editors\vscode\*" $vc -Force; cp "$d\editors\notepadpp\qotro.xml" $np -Force; qotro --version
```

If `curl.exe` is blocked by a firewall or proxy, download `qotro-windows.zip` in your browser from [GitHub Releases](https://github.com/qetryz-q/qotro/releases/latest) and run (automatically picks the newest `qotro-windows*.zip` in `Downloads`):

```powershell
$d="$env:LOCALAPPDATA\qotro"; mkdir $d -Force | Out-Null; $z=(ls "$env:USERPROFILE\Downloads\qotro-windows*.zip" | sort LastWriteTime -Desc | select -First 1).FullName; Expand-Archive $z $d -Force; $p=[Environment]::GetEnvironmentVariable("Path","User"); if($p -notlike "*$d*"){[Environment]::SetEnvironmentVariable("Path","$p;$d","User")}; $env:Path+=";$d"; $vs="$env:USERPROFILE\.vs\Extensions\qotro"; $vc="$env:USERPROFILE\.vscode\extensions\qotro"; $np="$env:APPDATA\Notepad++\userDefineLangs"; mkdir $vs,$vc,$np -Force | Out-Null; cp -Recurse "$d\editors\vscode\*" $vs -Force; cp -Recurse "$d\editors\vscode\*" $vc -Force; cp "$d\editors\notepadpp\qotro.xml" $np -Force; qotro --version
```

After initial installation, update anytime with:

```powershell
qotro update
```

(`qotro update` downloads the latest release using the Windows system proxy, or automatically falls back to the newest `qotro-windows*.zip` in your `Downloads` folder, updates `qotro.exe` and editor syntax highlighting for Visual Studio, VS Code, Notepad++, Cursor, VSCodium, and Sublime Text, and prints the new version. Restart your editor after updating. For JetBrains IDEs, add `%LOCALAPPDATA%\qotro\editors\vscode` in Settings -> Editor -> TextMate Bundles.)

## Usage

```sh
qotro app.qo [args...]         # run (ARM64 JIT by default on aarch64)
qotro --vm app.qo              # run on bytecode VM
qotro build app.qo [-o app]    # compile into a single standalone executable (.exe on Windows)
qotro                          # start interactive REPL (or qotro --repl)
qotro --version                # print version and backend
qotro update                   # update to the latest GitHub release
qotro-studio                   # launch pure Q'otro web IDE (http://127.0.0.1:8765)
```

Executable scripts work via shebang:

```sh
#!/usr/bin/env qotro
out "Hello, Q'otro!"
```

## Features

- **Core**: `struct` definitions with typed fields & dot notation (`p.pos.x`), `try` / `catch` / `throw`, per-function local scopes, `if` / `else if` / `else`, `loop`, `for x in arr`, `break` / `continue`, `true` / `false`, `fn` / `return`, modules (`import "lib.qo"`), line-numbered errors
- **Pipelines & I/O**: pipeline operator `|>` (`5 |> double |> out`), universal `out` (ints, floats, strings, arrays, maps, structs), `in`, auto `"a" + 2` concatenation
- **Arrays & Hash Maps**: `[1, 2, 3]`, `arr`, `push`, `pop`, `slice`, `sort`, `len`, `map()`, `m["k"] = v`, `mget`, `mset`, `mhas`, `mdel`, `mlen`, `mkeys`
- **Strings**: `cat`, `str`, `num`, `slen`, `contains`, `replace`, `split`, `substr`, `index_of`, `trim`, `lower`, `upper`, `join`
- **Files, Binary I/O, KV DB, JSON & HTTP**: `read_file`, `write_file`, `file_exists`, `read_bytes`, `write_bytes`, `list_dir`, `mkdir`, `rm`, `is_dir`, persistent on-disk database (`kv_open`, `kv_set`, `kv_get`, `kv_has`, `kv_del`, `kv_keys`), `json_get`, `json_num`, `json_float`, `json_esc`, `http_get`, `http_post`, built-in HTTP server (`http_listen`, `http_accept`, `http_method`, `http_path`, `http_body`, `http_send`, `http_send_status`)
- **Floats, Trig & Mesorithm**: IEEE-754 `float` literals & arrays, pure-C math (`sin`, `cos`, `atan2`, `pow`, `floor`, `ceil`, `round`, `sqrt`, `abs`, `min`, `max`, `clamp`), mesorithm `mes(a, b, t)`, antimesorithm `ames(a, b, x)`, and midpoint operator `a ~> b`
- **2D Window, Graphics & Desktop Apps**: native flicker-free 2D framebuffer window (`win_open`, `win_poll`, `win_clear`, `win_color`, `win_pixel`, `win_rect`, `win_circle`, `win_line`, `win_text`, `win_present`, `win_save`, `rgb`), keyboard & mouse input (`key_down`, `mouse_x`, `mouse_y`, `mouse_down`), frameless web-app shell (`app_window`), and single-file bundler (`qotro build`)
- **Concurrency & System**: async background OS threads (`spawn`, `task_done`, `task_wait`), `args`, `env`, `exec`, `mem_mark`, `mem_reset`, `time_ms`, `sleep`, `rand`
- **Editor Support**: Automatic syntax highlighting for Visual Studio, VS Code, Notepad++, Cursor, VSCodium, Sublime Text, and JetBrains TextMate Bundles (`editors/`)

## Build & Test

```sh
make && make test && make install
```
