#!/usr/bin/env sh
# Local device benchmark runner (run directly on your phone/PC terminal)
set -e

echo "=== Q'otro Native Benchmark ==="
./qotro --jit benchmarks/bench.qo

if command -v python3 >/dev/null 2>&1; then
    echo ""
    echo "=== Side-by-side local run (same 10M loop + fib(32) + 128x128 matmul) ==="
    python3 - << 'PYEOF'
import time

t0 = time.perf_counter()
s = 0
for i in range(10_000_000):
    s += (i * 3 + 1) % 97
dt_loop = (time.perf_counter() - t0) * 1000.0

def fib(n):
    return n if n <= 1 else fib(n - 1) + fib(n - 2)

t0 = time.perf_counter()
f32 = fib(32)
dt_fib = (time.perf_counter() - t0) * 1000.0

A = [[float((i + j) % 7) for j in range(128)] for i in range(128)]
B = [[float((i * 3 + j) % 11) for j in range(128)] for i in range(128)]
t0 = time.perf_counter()
C = [[sum(A[i][k] * B[k][j] for k in range(128)) for j in range(128)] for i in range(128)]
dt_mm = (time.perf_counter() - t0) * 1000.0

print(f"Python3 (pure) | Loop 10M: {dt_loop:.1f} ms | fib(32): {dt_fib:.1f} ms (val={f32}) | MatMul 128x128: {dt_mm:.1f} ms")
PYEOF
fi
