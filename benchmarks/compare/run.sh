#!/bin/sh
# benchmarks/compare/run.sh — Reproducible Linux/macOS benchmark runner
# Usage: RUNS=3 QOTRO_BIN=../../qotro OUT_MD=bench.md sh benchmarks/compare/run.sh
set -eu

DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
RUNS="${RUNS:-3}"
QOTRO_BIN="${QOTRO_BIN:-}"
OUT_MD="${OUT_MD:-}"

if [ -z "$QOTRO_BIN" ]; then
    if [ -x "$DIR/../../qotro" ]; then
        QOTRO_BIN="$DIR/../../qotro"
    elif command -v qotro >/dev/null 2>&1; then
        QOTRO_BIN="$(command -v qotro)"
    else
        echo "Error: could not locate qotro binary; set QOTRO_BIN=<path>." >&2
        exit 1
    fi
fi

C_BIN="$DIR/bench_c"
trap 'rm -f "$C_BIN"' EXIT

if command -v gcc >/dev/null 2>&1; then
    gcc -O3 "$DIR/bench.c" -o "$C_BIN" -lm
fi

python3 - "$DIR" "$RUNS" "$QOTRO_BIN" "$C_BIN" "$OUT_MD" <<'PYEOF'
import os
import platform
import shutil
import statistics
import subprocess
import sys

dir_path, runs_s, qotro_bin, c_bin, out_md = sys.argv[1:6]
runs = int(runs_s)

benches = [
    ("int_while", "`int_while` (20M)"),
    ("int_range", "`int_range` (20M)"),
    ("fib", "`fib(34)` (recursive)"),
    ("float_loop", "`float_loop` (5M)"),
    ("arr_bench", "`arr_bench` (1M)"),
    ("form_bench", "`form_bench` (2M)"),
]

def run_cmd(cmd):
    samples = {k: [] for k, _ in benches}
    for i in range(runs):
        res = subprocess.run(cmd, check=True, capture_output=True, text=True)
        for line in res.stdout.splitlines():
            parts = line.strip().split("|")
            if len(parts) == 3 and parts[0] in samples:
                samples[parts[0]].append(float(parts[1]))
    med = {}
    for k, _ in benches:
        if len(samples[k]) != runs:
            raise RuntimeError(f"{cmd} missing output for {k} ({len(samples[k])}/{runs})")
        med[k] = statistics.median(samples[k])
    return med

def fmt_ms(ms):
    return f"{ms:.2f} ms" if ms < 10.0 else f"{ms:.1f} ms"

def get_cpu():
    if os.path.exists("/proc/cpuinfo"):
        with open("/proc/cpuinfo", "r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                if line.lower().startswith("model name"):
                    return line.split(":", 1)[1].strip()
    if shutil.which("sysctl"):
        r = subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip():
            return r.stdout.strip()
    return platform.processor() or platform.machine()

def get_ram():
    if os.path.exists("/proc/meminfo"):
        with open("/proc/meminfo", "r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                if line.startswith("MemTotal:"):
                    kb = float(line.split()[1])
                    return f"{kb / (1024 * 1024):.1f} GB"
    if shutil.which("sysctl"):
        r = subprocess.run(["sysctl", "-n", "hw.memsize"], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip().isdigit():
            return f"{int(r.stdout.strip()) / (1024 ** 3):.1f} GB"
    return "unknown"

q_ver = subprocess.run([qotro_bin, "--version"], capture_output=True, text=True, check=True).stdout.strip()
cols = []
results = {}
specs = [f"{platform.system()} {platform.release()} {platform.machine()}", f"CPU: {get_cpu()}", f"RAM: {get_ram()}", q_ver]

q_col = f"**{q_ver}**"
cols.append(q_col)
results[q_col] = run_cmd([qotro_bin, os.path.join(dir_path, "bench.qo")])

if shutil.which("node"):
    n_ver = subprocess.run(["node", "--version"], capture_output=True, text=True, check=True).stdout.strip()
    col = f"Node.js {n_ver} (V8)"
    cols.append(col)
    results[col] = run_cmd(["node", os.path.join(dir_path, "bench.js")])
    specs.append(f"Node.js {n_ver}")

py_ver = f"Python {platform.python_version()}"
cols.append(py_ver)
results[py_ver] = run_cmd([sys.executable, os.path.join(dir_path, "bench.py")])
specs.append(py_ver)

if os.path.exists(c_bin) and os.access(c_bin, os.X_OK):
    g_line = subprocess.run(["gcc", "--version"], capture_output=True, text=True).stdout.splitlines()[0].strip()
    g_ver = g_line.split()[-1] if g_line else ""
    col = f"C (gcc {g_ver} -O3)"
    cols.append(col)
    results[col] = run_cmd([c_bin])
    specs.append(f"GCC {g_ver} (-O3)")

lines = [
    f"> **Test Machine (median of {runs} runs):** " + " | ".join(specs),
    "",
    "| Benchmark | " + " | ".join(cols) + " |",
    "| :--- | " + " | ".join(["---:"] * len(cols)) + " |",
]
for key, label in benches:
    row = [label]
    for c in cols:
        v = fmt_ms(results[c][key])
        if c == q_col:
            v = f"**{v}**"
        row.append(v)
    lines.append("| " + " | ".join(row) + " |")

md = "\n".join(lines) + "\n"
print(md, end="")
if out_md:
    with open(out_md, "w", encoding="utf-8") as f:
        f.write(md)
PYEOF
