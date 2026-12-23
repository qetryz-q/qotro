# benchmarks/compare/bench.py — Reproducible cross-language benchmark suite (Python)
# Output format: NAME|MS|RES

import time


def int_while(n):
    s = 0
    i = 0
    while i < n:
        s += (i * 3 + 1) % 97
        i += 1
    return s


def int_range(n):
    s = 0
    for i in range(n):
        s += (i * 3 + 1) % 97
    return s


def fib(n):
    if n <= 1:
        return n
    return fib(n - 1) + fib(n - 2)


def float_loop(n):
    s = 0.0
    x = 1.0
    i = 0
    while i < n:
        s = s + x * 0.5
        x = x + 0.0001
        i += 1
    return s


def arr_bench(n):
    arr = []
    for i in range(n):
        arr.append(i % 97)
    s = 0
    for i in range(n):
        arr[i] = arr[i] + 1
        s += arr[i]
    return s


class Body:
    __slots__ = ("x", "y", "vx", "vy")

    def __init__(self, x, y, vx, vy):
        self.x, self.y, self.vx, self.vy = x, y, vx, vy


def form_bench(iters):
    b = Body(1.0, 2.0, 1.5, -0.5)
    for _ in range(iters):
        b.x = b.x + b.vx
        b.y = b.y + b.vy
    return b.x + b.y


# Uniform tiny warmup
int_while(10)
int_range(10)
fib(10)
float_loop(10)
arr_bench(10)
form_bench(10)

t0 = time.perf_counter(); r1 = int_while(20_000_000); d1 = (time.perf_counter() - t0) * 1000.0
t0 = time.perf_counter(); r2 = int_range(20_000_000); d2 = (time.perf_counter() - t0) * 1000.0
t0 = time.perf_counter(); r3 = fib(34); d3 = (time.perf_counter() - t0) * 1000.0
t0 = time.perf_counter(); r4 = float_loop(5_000_000); d4 = (time.perf_counter() - t0) * 1000.0
t0 = time.perf_counter(); r5 = arr_bench(1_000_000); d5 = (time.perf_counter() - t0) * 1000.0
t0 = time.perf_counter(); r6 = form_bench(2_000_000); d6 = (time.perf_counter() - t0) * 1000.0

assert r1 == 959999639, f"bad int_while: {r1}"
assert r2 == 959999639, f"bad int_range: {r2}"
assert r3 == 5702887, f"bad fib: {r3}"
assert abs(r4 - 627499874.975) < 0.1, f"bad float_loop: {r4}"
assert r5 == 48999055, f"bad arr_bench: {r5}"
assert abs(r6 - 2000003.0) < 0.01, f"bad form_bench: {r6}"

print(f"int_while|{d1:.4f}|{r1}")
print(f"int_range|{d2:.4f}|{r2}")
print(f"fib|{d3:.4f}|{r3}")
print(f"float_loop|{d4:.4f}|{r4}")
print(f"arr_bench|{d5:.4f}|{r5}")
print(f"form_bench|{d6:.4f}|{r6}")
