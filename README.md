# Q'otro

Компактный язык программирования на чистом C с байткод-VM (Computed Goto) и собственным ARM64 JIT-компилятором без сторонних зависимостей.

## Установка и обновление

Termux (Android), Linux и macOS (нужны `git` и `clang`/`gcc`):

```sh
curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh
```

Обновление до последней версии:

```sh
qotro update
```

## Использование

```sh
qotro app.qo          # запуск (ARM64 JIT по умолчанию на aarch64)
qotro --vm app.qo     # запуск на байткод-VM
qotro --version       # версия и режим
qotro-studio          # локальная веб-среда и справочник (http://127.0.0.1:8765)
```

## Возможности

- Переменные, арифметика (`+`, `-`, `*`, `/`, `%`), сравнения (`==`, `!=`, `<`, `>`, `<=`, `>=`), логика (`and`, `or`, `not`)
- `if` / `else if` / `else`, цикл `loop`, функции `fn` / `return` (рекурсия, опциональные типы `s: str`)
- Конвейер `|>` (`5 |> double |> out`), универсальный `out`, ввод `in`, автосклейка `"a" + 2`
- Динамические массивы: `[1, 2, 3]`, `arr(n)`, `push(a, v)`, `len(a)`, `a[i]`
- Строки: `cat`, `str`, `num`, `slen`, `contains`, `replace`, `split`
- Встроенные утилиты: `read_file`, `write_file`, `file_exists`, `json_get`, `json_num`, `http_get`, `exec`, `time_ms`, `sleep`, `rand`, `abs`, `min`, `max`, `clamp`, `sqrt`

## Сборка из исходников

```sh
make && make test && make install
```
