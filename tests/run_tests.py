#!/usr/bin/env python3
import os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(ROOT, "qotro")

CASES = [
    ("str_out", 'i = "arbuz"\nout i\n', "arbuz\n"),
    ("str_concat", 'i = "arbuz"\nout i + " " + str(2)\n', "arbuz 2\n"),
    ("str_plus_int", 'i = "arbuz"\nout i + 2\nout 2 + i\n', "arbuz2\n2arbuz\n"),
    ("str_of_str", 'out str("arbuz") + str("nevh")\n', "arbuznevh\n"),
    ("str_eq", 'out "arbuz" == "arbuz"\nout "arbuz" == "melon"\nout "arbuz" != "melon"\n', "1\n0\n1\n"),
    ("arr_out", 'a = [10, 20, 30]\nout a\n', "[10, 20, 30]\n"),
    ("str_arr_out", 'p = split("a,b,c", ",")\nout p\nout p[1]\n', '["a", "b", "c"]\nb\n'),
    ("pipe_str", '"Hello Python" |> replace("Python", "Q\'otro") |> out\n', "Hello Q'otro\n"),
    ("pipe_int", 'fn dbl(x) { return x * 2 }\n5 |> dbl |> out\n', "10\n"),
    ("fn_str_param", 'fn greet(s: str) { out "Hi, " + s }\ngreet("Q\'otro")\n', "Hi, Q'otro\n"),
    ("recursion_fib", 'fn fib(n) {\n  if n <= 1 { return n }\n  return fib(n - 1) + fib(n - 2)\n}\nout fib(10)\n', "55\n"),
    ("div_mod_zero", 'out 10 / 0\nout 10 % 0\nout 10 % 3\n', "0\n0\n1\n"),
    ("json_esc_test", r'out json_esc("a\"b\nc")' + "\n", r'a\"b\nc' + "\n"),
    ("json_nested", 'j = "{\\"u\\":{\\"n\\":\\"Q\\",\\"v\\":7}}"\nj |> json_get("u.n") |> out\nout json_num(j, "u.v")\n', "Q\n7\n"),
    ("file_io", 'write_file("t_io.txt", "ok123")\nout file_exists("t_io.txt")\nread_file("t_io.txt") |> out\n', "1\nok123\n"),
    ("math_ops", 'out abs(-9)\nout min(4, 2)\nout max(4, 2)\nout clamp(50, 0, 10)\nout sqrt(81)\n', "9\n2\n4\n10\n9\n"),
]

ERR_CASES = [
    ("err_str_minus_int", 'i = "arbuz"\nout i - 2\n', "Type error"),
    ("err_str_cmp_int", 'out "a" == 1\n', "Type error"),
    ("err_wrong_argc", 'fn add(a, b) { return a + b }\nout add(1)\n', "expects 2 arg"),
    ("err_unclosed_str", 's = "oops\n', "unterminated string"),
    ("err_arr_type", 'a = [1, 2]\na[0] = "x"\n', "Type error"),
    ("err_undeclared", 'i = str(arbuz)\n', "undefined variable"),
]

def run(code, jit):
    with tempfile.NamedTemporaryFile("w", suffix=".qo", delete=False, encoding="utf-8") as f:
        f.write(code)
        p = f.name
    try:
        cmd = [BIN, "--jit", p] if jit else [BIN, "--vm", p]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=5, cwd=ROOT)
        return r.returncode, r.stdout, r.stderr
    finally:
        os.unlink(p)

failed = 0
for name, code, exp in CASES:
    for mode, jit in [("VM", False), ("JIT", True)]:
        rc, out, err = run(code, jit)
        if rc != 0 or out != exp:
            print(f"FAIL [{name} / {mode}]: rc={rc} out={out!r} err={err!r} expected={exp!r}")
            failed += 1
        else:
            print(f"OK   [{name} / {mode}]")

for name, code, needle in ERR_CASES:
    rc, out, err = run(code, True)
    if rc == 0 or needle not in err:
        print(f"FAIL [{name}]: rc={rc} err={err!r} expected needle={needle!r}")
        failed += 1
    else:
        print(f"OK   [{name}] -> {err.strip()}")

if os.path.exists(os.path.join(ROOT, "t_io.txt")):
    os.unlink(os.path.join(ROOT, "t_io.txt"))

print(f"\nTotal: {len(CASES)*2 + len(ERR_CASES) - failed}/{len(CASES)*2 + len(ERR_CASES)} passed")
sys.exit(1 if failed else 0)
