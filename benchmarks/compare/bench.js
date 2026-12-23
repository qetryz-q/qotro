// benchmarks/compare/bench.js — Reproducible cross-language benchmark suite (Node.js / V8)
// Output format: NAME|MS|RES

const now = () => Number(process.hrtime.bigint()) / 1e6;

function int_while(n) {
    let s = 0, i = 0;
    while (i < n) {
        s += (i * 3 + 1) % 97;
        i += 1;
    }
    return s;
}

function int_range(n) {
    let s = 0;
    for (let i = 0; i < n; i++) {
        s += (i * 3 + 1) % 97;
    }
    return s;
}

function fib(n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

function float_loop(n) {
    let s = 0.0, x = 1.0, i = 0;
    while (i < n) {
        s = s + x * 0.5;
        x = x + 0.0001;
        i += 1;
    }
    return s;
}

function arr_bench(n) {
    const arr = [];
    for (let i = 0; i < n; i++) arr.push(i % 97);
    let s = 0;
    for (let i = 0; i < n; i++) {
        arr[i] = arr[i] + 1;
        s += arr[i];
    }
    return s;
}

function form_bench(iters) {
    const b = { x: 1.0, y: 2.0, vx: 1.5, vy: -0.5 };
    for (let i = 0; i < iters; i++) {
        b.x = b.x + b.vx;
        b.y = b.y + b.vy;
    }
    return b.x + b.y;
}

// Uniform tiny warmup
int_while(10);
int_range(10);
fib(10);
float_loop(10);
arr_bench(10);
form_bench(10);

let t0 = now(); const r1 = int_while(20_000_000); const d1 = now() - t0;
t0 = now(); const r2 = int_range(20_000_000); const d2 = now() - t0;
t0 = now(); const r3 = fib(34); const d3 = now() - t0;
t0 = now(); const r4 = float_loop(5_000_000); const d4 = now() - t0;
t0 = now(); const r5 = arr_bench(1_000_000); const d5 = now() - t0;
t0 = now(); const r6 = form_bench(2_000_000); const d6 = now() - t0;

if (r1 !== 959999639) throw new Error(`bad int_while: ${r1}`);
if (r2 !== 959999639) throw new Error(`bad int_range: ${r2}`);
if (r3 !== 5702887) throw new Error(`bad fib: ${r3}`);
if (Math.abs(r4 - 627499874.975) > 0.1) throw new Error(`bad float_loop: ${r4}`);
if (r5 !== 48999055) throw new Error(`bad arr_bench: ${r5}`);
if (Math.abs(r6 - 2000003.0) > 0.01) throw new Error(`bad form_bench: ${r6}`);

console.log(`int_while|${d1.toFixed(4)}|${r1}`);
console.log(`int_range|${d2.toFixed(4)}|${r2}`);
console.log(`fib|${d3.toFixed(4)}|${r3}`);
console.log(`float_loop|${d4.toFixed(4)}|${r4}`);
console.log(`arr_bench|${d5.toFixed(4)}|${r5}`);
console.log(`form_bench|${d6.toFixed(4)}|${r6}`);
