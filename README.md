# Q'otro

Minimalist, fast, self-contained programming language written in pure C with:
- Bytecode VM (Computed Goto)
- Native ARM64 JIT compiler (--jit)

## Build & Run

make
./qotro examples/bench.qo
./qotro --jit examples/bench.qo
