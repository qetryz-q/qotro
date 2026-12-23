/* benchmarks/compare/bench.c — Reproducible cross-language benchmark suite (C / gcc -O3)
 * Output format: NAME|MS|RES
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static double now_ms(void) {
    static LARGE_INTEGER freq;
    LARGE_INTEGER c;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;
}
#else
#include <time.h>
static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}
#endif

#if defined(__x86_64__) || defined(_M_X64)
#define Q_BARRIER_F(v) __asm__ volatile("" : "+x"(v))
#elif defined(__aarch64__)
#define Q_BARRIER_F(v) __asm__ volatile("" : "+w"(v))
#else
#define Q_BARRIER_F(v) __asm__ volatile("" : "+g"(v))
#endif
#define Q_BARRIER_I(v) __asm__ volatile("" : "+r"(v))

__attribute__((noinline))
static int64_t int_while(int64_t n) {
    int64_t s = 0, i = 0;
    while (i < n) {
        s += (i * 3 + 1) % 97;
        i += 1;
        Q_BARRIER_I(s);
    }
    return s;
}

__attribute__((noinline))
static int64_t int_range(int64_t n) {
    int64_t s = 0;
    for (int64_t i = 0; i < n; i++) {
        s += (i * 3 + 1) % 97;
        Q_BARRIER_I(s);
    }
    return s;
}

__attribute__((noinline))
static int64_t fib(int64_t n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

__attribute__((noinline))
static double float_loop(int64_t n) {
    double s = 0.0, x = 1.0;
    for (int64_t i = 0; i < n; i++) {
        s = s + x * 0.5;
        x = x + 0.0001;
        Q_BARRIER_F(s);
        Q_BARRIER_F(x);
    }
    return s;
}

__attribute__((noinline))
static int64_t arr_bench(int64_t n) {
    int64_t cap = 0, len = 0;
    int64_t *arr = NULL;
    for (int64_t i = 0; i < n; i++) {
        if (len >= cap) {
            cap = cap < 8 ? 8 : cap * 2;
            arr = (int64_t *)realloc(arr, (size_t)cap * sizeof(int64_t));
            if (!arr) { perror("realloc"); exit(1); }
        }
        arr[len++] = i % 97;
    }
    int64_t s = 0;
    for (int64_t i = 0; i < n; i++) {
        arr[i] = arr[i] + 1;
        s += arr[i];
    }
    free(arr);
    return s;
}

typedef struct {
    double x, y, vx, vy;
} Body;

__attribute__((noinline))
static double form_bench(int64_t iters) {
    Body b = { 1.0, 2.0, 1.5, -0.5 };
    for (int64_t i = 0; i < iters; i++) {
        b.x = b.x + b.vx;
        b.y = b.y + b.vy;
        Q_BARRIER_F(b.x);
        Q_BARRIER_F(b.y);
    }
    return b.x + b.y;
}

int main(void) {
    volatile int64_t n_int = 20000000;
    volatile int64_t n_fib = 34;
    volatile int64_t n_flt = 5000000;
    volatile int64_t n_arr = 1000000;
    volatile int64_t n_frm = 2000000;

    /* Uniform tiny warmup */
    (void)int_while(10);
    (void)int_range(10);
    (void)fib(10);
    (void)float_loop(10);
    (void)arr_bench(10);
    (void)form_bench(10);

    double t0 = now_ms(); int64_t r1 = int_while(n_int); double d1 = now_ms() - t0;
    t0 = now_ms(); int64_t r2 = int_range(n_int); double d2 = now_ms() - t0;
    t0 = now_ms(); int64_t r3 = fib(n_fib); double d3 = now_ms() - t0;
    t0 = now_ms(); double  r4 = float_loop(n_flt); double d4 = now_ms() - t0;
    t0 = now_ms(); int64_t r5 = arr_bench(n_arr); double d5 = now_ms() - t0;
    t0 = now_ms(); double  r6 = form_bench(n_frm); double d6 = now_ms() - t0;

    if (r1 != 959999639LL) { fprintf(stderr, "bad int_while: %lld\n", (long long)r1); return 1; }
    if (r2 != 959999639LL) { fprintf(stderr, "bad int_range: %lld\n", (long long)r2); return 1; }
    if (r3 != 5702887LL)   { fprintf(stderr, "bad fib: %lld\n", (long long)r3); return 1; }
    if (fabs(r4 - 627499874.975) > 0.1) { fprintf(stderr, "bad float_loop: %.6f\n", r4); return 1; }
    if (r5 != 48999055LL)  { fprintf(stderr, "bad arr_bench: %lld\n", (long long)r5); return 1; }
    if (fabs(r6 - 2000003.0) > 0.01) { fprintf(stderr, "bad form_bench: %.6f\n", r6); return 1; }

    printf("int_while|%.4f|%lld\n", d1, (long long)r1);
    printf("int_range|%.4f|%lld\n", d2, (long long)r2);
    printf("fib|%.4f|%lld\n", d3, (long long)r3);
    printf("float_loop|%.4f|%.3f\n", d4, r4);
    printf("arr_bench|%.4f|%lld\n", d5, (long long)r5);
    printf("form_bench|%.4f|%.3f\n", d6, r6);
    return 0;
}
