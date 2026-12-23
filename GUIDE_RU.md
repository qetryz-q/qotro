<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="./assets/logo-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="./assets/logo.png">
  <img src="./assets/logo.png" width="130" alt="Логотип Q'otro">
</picture>

# Q'otro v1.2 — Полное руководство по программированию

<p>
  <a href="./README.md"><img src="https://img.shields.io/badge/←_README-Главная-3f3f46?style=for-the-badge&labelColor=18181b" alt="README"></a>
  <a href="./GUIDE_EN.md"><img src="https://img.shields.io/badge/EN_English-Переключить-3f3f46?style=for-the-badge&labelColor=18181b" alt="English"></a>
  <a href="./GUIDE_RU.md"><img src="https://img.shields.io/badge/RU_Русский-Активен-f4f4f5?style=for-the-badge&labelColor=18181b" alt="Русский"></a>
  <a href="https://github.com/qetryz-q/qotro/releases/tag/latest"><img src="https://img.shields.io/badge/Release-v1.2.0-f4f4f5?style=for-the-badge&labelColor=18181b&logo=github&logoColor=white" alt="Release v1.2.0"></a>
  <a href="https://qetryz-q.github.io/qotro/"><img src="https://img.shields.io/badge/WEB_Интерактивный_UI-Онлайн--гайд-f4f4f5?style=for-the-badge&labelColor=18181b" alt="Interactive Web Guide"></a>
</p>

**От первого портального сигнала до многопоточности с каналами, статической проверки типов, LSP и автономных бинарников.**

</div>

---

## Содержание

1. [Философия, установка и первая программа](#1-философия-установка-и-первая-программа)
2. [Комментарии, типы, преобразования и интерполяция строк](#2-комментарии-типы-преобразования-и-интерполяция-строк)
3. [Переменные, константы и деструктуризация](#3-переменные-константы-и-деструктуризация)
4. [Портальные функции (`q'`)](#4-портальные-функции-q)
5. [Атрибуты функций (`<...>`)](#5-атрибуты-функций-)
6. [Сигнальные каналы: вывод (`~>>`) и ввод (`<<~`)](#6-сигнальные-каналы-вывод---и-ввод-)
7. [Операторы, мезоритм, диапазоны, конвейеры и композиция](#7-операторы-мезоритм-диапазоны-конвейеры-и-композиция)
8. [Управление потоком: ветвления (`?`), сопоставление (`??`) и орбиты (`@`)](#8-управление-потоком-ветвления--сопоставление--и-орбиты-)
9. [Коллекции и строки](#9-коллекции-и-строки)
10. [Формы (структуры) и методы](#10-формы-структуры-и-методы)
11. [Обработка ошибок (`guard` / `trap` / `fault`)](#11-обработка-ошибок-guard--trap--fault)
12. [Честная многопоточность и каналы](#12-честная-многопоточность-и-каналы)
13. [Модули (`link`) и стандартная библиотека (`std/`)](#13-модули-link-и-стандартная-библиотека-std)
14. [Всё из коробки: файлы, JSON, HTTP, KV БД, математика, 2D графика и GC](#14-всё-из-коробки-файлы-json-http-kv-бд-математика-2d-графика-и-gc)
15. [Инструменты разработки и сборка в один бинарник](#15-инструменты-разработки-и-сборка-в-один-бинарник)
16. [Три готовых мини-проекта от начала до конца](#16-три-готовых-мини-проекта-от-начала-до-конца)

---

## 1. Философия, установка и первая программа

Q'otro — **независимый язык программирования на 100% чистом C без Python и внешних библиотек**. Его синтаксис намеренно отличается от Python (`def`, `print`, отступы):

- **Функции-порталы (`q'`)**: параметры и атрибуты указываются слева, логика — внутри `{ ... }`, а имя функции стоит **в самом конце** после `=>`.
- **Сигнальный ввод-вывод (`~>>` / `<<~`)** с атрибутами каналов вместо скучного `print()` / `input()`.
- **Геометрические глифы** вместо громоздких ключевых слов: `?`, `?!`, `!`, `??`, `@`, `|>`, `<|`, `>>`.
- **Серьёзный движок внутри**: байткод-VM с Computed Goto, нативный ARM64 JIT, 64-битный `QVal` + Mark-and-Sweep GC и упаковка проектов в один исполняемый файл (QVFS).

### Установка

**Termux (Android), Linux и macOS:**
```sh
curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh
qotro --version
```

**Windows (PowerShell — без прав администратора):**
```powershell
$dir = "$env:LOCALAPPDATA\qotro"
New-Item -ItemType Directory -Force $dir | Out-Null
Invoke-WebRequest -Uri "https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip" -OutFile "$dir\qotro-windows.zip"
Expand-Archive -Path "$dir\qotro-windows.zip" -DestinationPath $dir -Force
Remove-Item "$dir\qotro-windows.zip"
qotro --version
```

### Первая программа (`hello.qo`)

```qotro
;; hello.qo — первый сигнал на Q'otro
name ::= "Путник"
~>> <tag: "BOOT", color: "cyan", time: true> "Добро пожаловать, ${name}!"
```

Запуск:
```sh
qotro hello.qo
```

### Интерактивный REPL и Studio Web IDE

```sh
qotro          # запускает многострочный REPL (приглашение: q'~>)
qotro-studio   # поднимает IDE на чистом Q'otro: http://127.0.0.1:8765
               # интерактивный веб-гайд доступен по адресу: http://127.0.0.1:8765/guide
```

> [!TIP]
> На Termux/Linux/macOS добавь `#!/usr/bin/env qotro` в первую строку и выполни `chmod +x script.qo`, чтобы запускать скрипт напрямую.

---

## 2. Комментарии, типы, преобразования и интерполяция строк

### Комментарии

```qotro
;; Однострочный комментарий

;*
   Многострочный комментарий.
   ;* Поддерживается произвольная вложенность! *;
   Всё внутри игнорируется.
*;
```

### Базовые типы данных

| Тип | Примеры | `typeof(v)` |
| :--- | :--- | :--- |
| Целое число (64-бит) | `0`, `42`, `-17` | `"int"` |
| Дробное (IEEE 754) | `3.14`, `-0.5`, `1.0` | `"float"` |
| Логический | `true`, `false` | `"bool"` |
| Строка (UTF-8) | `"Q'otro"`, `"строка 1\nстрока 2"` | `"str"` |
| Пустое значение | `nil` | `"nil"` |
| Массив | `[1, 2, 3]` | `"arr"` |
| Кортеж | `(10, 20)` | `"tuple"` |
| Словарь (Map) | `{ name: "Q'otro", ver: 1 }` | `"map"` |
| Функция / замыкание | `q'(x) => x + 1` | `"fn"` |
| Экземпляр формы | `Vec2(1.0, 2.0)` | `"form"` (или имя формы) |

### Преобразование и проверка типов

```qotro
~>> typeof(42)          ;; "int"
~>> typeof(3.14)        ;; "float"
~>> typeof("hi")        ;; "str"
~>> int("123") + 7      ;; 130
~>> float(5) / 2.0      ;; 2.5
~>> str(42) + " ед."    ;; "42 ед."
~>> bool(0)             ;; false
~>> bool("не пусто")    ;; true
```

### Интерполяция строк

Вставляй любые выражения прямо внутрь строки в двойных кавычках через `${...}`:

```qotro
lang := "Q'otro"
ver := 1.1
~>> "Работает ${lang} v${ver} -> следующая крупная версия: ${int(ver) + 1}"
```

> [!NOTE]
> Экранирование: `\"` (кавычка), `\\` (слэш), `\n` (перенос строки), `\t` (табуляция), `\$` (буквальный знак доллара).

---

## 3. Переменные, константы и деструктуризация

| Синтаксис | Смысл | Пример |
| :--- | :--- | :--- |
| `:=` | Изменяемая переменная | `score := 0` |
| `::=` | Константа (нельзя менять) | `TAU ::= 6.283185` |
| `: Type :=` | Переменная с аннотацией типа | `count: int := 10` |
| `=` | Переприсваивание | `score = 42` |
| `+= -= *= /= %=` | Составное присваивание | `score += 8` |
| `(a, b) := expr` | Деструктуризация | `(x, y) := (10, 20)` |

```qotro
PI ::= 3.14159265
radius: float := 4.0
area := PI * radius * radius
~>> "площадь = ${area}"

;; Составные операции
hp := 100
hp -= 25
hp *= 2
~>> "hp = ${hp}" ;; 150

;; Деструктуризация кортежей и массивов через (...)
(lat, lon) := (55.75, 37.61)
(first, second) := ["альфа", "бета"]
~>> "${lat},${lon} :: ${first}/${second}"
```

> [!WARNING]
> Константы `::=` защищены от перезаписи — используй их для настроек, математических констант и справочных таблиц.

---

## 4. Портальные функции (`q'`)

Главная визитная карточка Q'otro — **функции-порталы**. Вход и атрибуты находятся слева, тело с ветками-стражами — посередине, а **имя объявляется в самом конце** после `=>`:

```qotro
q'(параметры...) <атрибуты> : ТипВозврата {
    | условие => ^ значение
    | _       => ^ значение_по_умолчанию
} => имя_функции
```

### Обычный портал с ветками и возвратом `^`

```qotro
q'(n: int) : str {
    | n < 0  => ^ "отрицательное"
    | n == 0 => ^ "ноль"
    | _      => ^ "положительное"
} => sign_label

~>> [sign_label(-5), sign_label(0), sign_label(9)]
```

### Значения по умолчанию и короткая форма

```qotro
q'(name: str, greeting: str = "Сигнал принят") => "${greeting}, ${name}!" => greet

~>> greet("Пилот")
~>> greet("Нова", "Стыковка разрешена")
```

### Лямбды и замыкания

Убери `=> имя` в конце — получишь анонимную функцию-значение:

```qotro
make_adder := q'(base: int) {
    ^ q'(x: int) => base + x
}

add10 := make_adder(10)
~>> add10(32) ;; 42
```

### Взаимная рекурсия

```qotro
q'(n: int) {
    | n == 0 => ^ true
    | _      => ^ is_odd(n - 1)
} => is_even

q'(n: int) {
    | n == 0 => ^ false
    | _      => ^ is_even(n - 1)
} => is_odd

~>> (is_even(10), is_odd(10)) ;; (true, false)
```

> [!TIP]
> В ветках `| условие => выражение` символ `^` необязателен для одиночного выражения: записи `| n <= 1 => n` и `| n <= 1 => ^ n` полностью равноценны.

---

## 5. Атрибуты функций (`<...>`)

Прямо после списка параметров `q'(...)` можно навесить суперсилы и комбинировать их через запятую (`<memo, pure>`):

| Атрибут | Поведение |
| :--- | :--- |
| `<memo>` | Автоматическая мемоизация (кэш результатов по аргументам) |
| `<pure>` | Защита чистоты: блокирует I/O, файлы, HTTP, `rand`, `sleep` и изменение внешних переменных (бросает ловимый `fault`) |
| `<trace>` | Живая трассировка вызовов с отступами (`~> fn(...)` и `<= fn => res`) |
| `<once>` | Вычисляет тело ровно один раз и навсегда кэширует результат |
| `<retry: N>` | Автоматически повторяет вызов до `N` раз при возникновении `fault` |
| `<state: x = 0>` | Встроенная приватная ячейка памяти внутри самой функции |
| `<state(a = 0, b = "ok")>` | Несколько приватных ячеек состояния внутри замыкания |

### `<memo>` + `<pure>`

```qotro
q'(n: int) <memo, pure> {
    | n <= 1 => ^ n
    | _      => ^ fib(n - 1) + fib(n - 2)
} => fib

~>> fib(40) ;; мгновенно!
```

### `<state>` — собственная память функции

```qotro
q'(step: int = 1) <state(total = 0, calls = 0)> {
    total += step
    calls += 1
    ^ (calls, total)
} => odometer

~>> odometer(10) ;; (1, 10)
~>> odometer(5)  ;; (2, 15)
~>> odometer()   ;; (3, 16)
```

### `<retry: N>`, `<once>` и `<trace>`

```qotro
attempts := 0
q'() <retry: 3> {
    attempts += 1
    ? attempts < 3 { fault "временный сбой #${attempts}" }
    ^ "подключено с попытки ${attempts}"
} => connect

q'() <once> {
    ~>> "Загрузка конфигурации выполняется один раз..."
    ^ "CFG-V11"
} => load_cfg

q'(x: int) <trace> {
    | x <= 0 => ^ 0
    | _      => ^ x + tri(x - 1)
} => tri

~>> connect()
~>> (load_cfg(), load_cfg())
~>> tri(3)
```

---

## 6. Сигнальные каналы: вывод (`~>>`) и ввод (`<<~`)

### Излучатель вывода (`~>>`)

`~>>` отправляет данные через настраиваемый канал с атрибутами `<ключ: значение, ...>`:

| Атрибут | Значения / тип | Действие |
| :--- | :--- | :--- |
| `tag` | `str` | Добавляет метку `[TAG]` перед сообщением |
| `color` | `"red"`, `"green"`, `"yellow"`, `"blue"`, `"magenta"`, `"cyan"`, `"white"`, `"gray"`, `"bold"` | Подсветка ANSI-цветом |
| `end` | `str` | Окончание строки (по умолчанию `"\n"`) |
| `sep` | `str` | Разделитель элементов (по умолчанию `" "`) |
| `to` | `"out"`, `"err"`, `"file:path"`, `"file!:path"` | Куда писать (`file:` дописывает, `file!:` перезаписывает) |
| `time` | `bool` | Добавляет временную метку |
| `repeat` | `int` | Повторяет вывод `N` раз |
| `json` | `bool` | Выводит значение в формате JSON |
| `pad` | `int` | Дополняет строку до минимальной ширины |

```qotro
~>> <tag: "OK", color: "green", time: true> "Реактор онлайн"
~>> <sep: " -> "> ("земля", "орбита", "qotro")
~>> <json: true> { lang: "Q'otro", version: 1.1, fast: true }
~>> <tag: "LOG", to: "file:session.log"> "Событие сохранено"
~>> <end: " | ", repeat: 3> "*"
~>> ""
```

### Приёмник ввода (`<<~`)

| Атрибут | Значения / тип | Действие |
| :--- | :--- | :--- |
| `prompt` | `str` | Текст приглашения перед вводом |
| `as` | `"str"`, `"int"`, `"float"` | Автоматическое преобразование типа |
| `default` | любое | Значение по умолчанию при пустом вводе |

```qotro
name := <<~ <prompt: "Позывной: ", default: "Пилот">
age  := <<~ <prompt: "Возраст: ", as: "int", default: 18>
gain := <<~ <prompt: "Коэффициент (0.0-1.0): ", as: "float", default: 0.5>
~>> "Привет, ${name}! age=${age}, gain=${gain}"
```

---

## 7. Операторы, мезоритм, диапазоны, конвейеры и композиция

### Арифметика, сравнения и логика

- Арифметика: `+`, `-`, `*`, `/`, `%`
- Сравнения: `==`, `!=`, `<`, `<=`, `>`, `>=`
- Логика (с ленивым вычислением): `&&`, `||`, `!`

### Мезоритм (`~>`, `mes`, `ames`)

Встроенная интерполяция значений:
- `a ~> b` — середина между `a` и `b` (`(a + b) / 2`)
- `mes(a, b, t)` — линейная интерполяция `a + (b - a) * t`
- `ames(a, b, x)` — обратная интерполяция `(x - a) / (b - a)`

```qotro
~>> 10 ~> 20          ;; 15.0
~>> mes(0, 100, 0.25) ;; 25.0
~>> ames(0, 100, 75)  ;; 0.75
```

### Диапазоны (`..` и `..=`)

- `0..5` — не включая правую границу: `0, 1, 2, 3, 4`
- `0..=5` — включая правую границу: `0, 1, 2, 3, 4, 5`

### Конвейеры (`|>`, `<|`) и композиция (`>>`)

```qotro
q'(x) => x * 2 => dbl
q'(x) => x + 3 => add3

;; Прямой конвейер
~>> 5 |> dbl |> add3         ;; 13

;; Обратное применение
~>> add3 <| (dbl <| 5)       ;; 13

;; Композиция функций слева направо
transform := dbl >> add3
~>> transform(5)             ;; 13
```

---

## 8. Управление потоком: ветвления (`?`), сопоставление (`??`) и орбиты (`@`)

### Условия (`?` / `?!` / `!`)

```qotro
temp := 32
? temp > 30 {
    ~>> "Жарко"
} ?! temp > 15 {
    ~>> "Комфортно"
} ! {
    ~>> "Холодно"
}
```

### Сопоставление с образцом (`??`)

`??` работает и как выражение, и как оператор. Поддерживаются литералы, ИЛИ-шаблоны (`|`), диапазоны, деструктуризация кортежей, стражи (`?`) и шаблон по умолчанию (`_`):

```qotro
q'(code) => ?? code {
    | 200 | 201         => "успех"
    | 300..=399         => "редирект"
    | 404               => "не найдено"
    | 500..=599         => "ошибка сервера"
    | _                 => "другое"
} => http_label

q'(pt) => ?? pt {
    | (0, 0)            => "центр"
    | (x, y) ? x == y   => "диагональ (${x})"
    | (1 | 2, y)        => "рядом с осью y=${y}"
    | (x, y)            => "точка (${x}, ${y})"
} => describe

~>> http_label(201)
~>> [describe((0, 0)), describe((4, 4)), describe((2, 9)), describe((7, 3))]
```

### Орбиты / циклы (`@`)

```qotro
;; Бесконечная орбита со stop и skip
n := 0
@ {
    n += 1
    ? n == 3 { skip }
    ? n > 5  { stop }
    ~>> "тик ${n}"
}

;; Цикл по условию
k := 3
@ k > 0 {
    ~>> "T-${k}"
    k -= 1
}

;; Обход диапазона, массива, строки и словаря
@ i <- 0..=4 { ~>> i }
@ (idx, ch) <- "Q'OTRO" { ~>> "${idx}:${ch}" }
@ (key, val) <- { a: 1, b: 2 } { ~>> "${key}=${val}" }
```

---

## 9. Коллекции и строки

### Массивы, кортежи и словари

```qotro
arr := [10, 20, 30]
push(arr, 40)
last := pop(arr)
~>> (arr, last, len(arr), slice(arr, 0, 2))

tup := (1, "два", true)
~>> tup[1] ;; "два"

cfg := { host: "127.0.0.1", port: 8765 }
mset(cfg, "debug", true)
~>> (mget(cfg, "host"), mhas(cfg, "debug"), mkeys(cfg), mvals(cfg))
mdel(cfg, "debug")
```

### Функции высшего порядка

```qotro
nums := [5, 2, 8, 1, 9, 4]
evens := nums |> filter(q'(x) => x % 2 == 0)
squared := map(evens, q'(x) => x * x)
total := reduce(squared, 0, q'(acc, x) => acc + x)
~>> (evens, squared, total)

~>> any(nums, q'(x) => x > 8)    ;; true
~>> all(nums, q'(x) => x > 0)    ;; true
~>> find(nums, q'(x) => x > 6)   ;; 8
~>> zip(["a", "b"], [1, 2])      ;; [("a", 1), ("b", 2)]
sort(nums)
each(nums, q'(x) => x)
```

### Встроенные функции строк

| Функция | Назначение |
| :--- | :--- |
| `slen(s)` | Длина строки |
| `contains(s, sub)` | Проверка вхождения подстроки / элемента |
| `replace(s, old, new)` | Замена подстрок |
| `split(s, delim)` | Разделение строки в массив |
| `join(arr, delim)` | Склейка массива в строку |
| `substr(s, start, len)` | Вырезание подстроки |
| `index_of(s, sub)` | Индекс первого вхождения или `-1` |
| `trim(s)` | Удаление пробелов по краям |
| `lower(s)` / `upper(s)` | Нижний / верхний регистр |

---

## 10. Формы (структуры) и методы

Объявляй структуры данных через `form`, а методы привязывай через `::`:

```qotro
form Vec2 {
    x: float = 0.0,
    y: float = 0.0
}

q'(self: Vec2 :: dx: float, dy: float) {
    self.x += dx
    self.y += dy
} => Vec2::translate

q'(self: Vec2) : float {
    ^ sqrt(self.x * self.x + self.y * self.y)
} => Vec2::length

v := Vec2(3.0, 4.0)
~>> v.length()         ;; 5.0
v.translate(3.0, 4.0)
~>> (v.x, v.y, v.length())
```

---

## 11. Обработка ошибок (`guard` / `trap` / `fault`)

Исключения поддерживаются нативно **и в байткод-VM, и в ARM64 JIT**:

```qotro
q'(a: float, b: float) : float {
    | b == 0.0 => { fault "деление на ноль" }
    | _        => ^ a / b
} => safe_div

guard {
    ~>> safe_div(10.0, 2.0)
    ~>> safe_div(10.0, 0.0)
} trap err {
    ~>> <tag: "TRAPPED", color: "red"> err
}
```

> [!IMPORTANT]
> Нарушение чистоты внутри `<pure>`-функции также вызывает ловимый `fault`. Атрибут `<retry: N>` автоматически перехватывает ошибки до `N` попыток перед тем, как передать их во внешний `guard`/`trap`.

---

## 12. Честная многопоточность и каналы

Q'otro v1.2 запускает **настоящие потоки ОС** с изолированными VM/ARM64 JIT и потокобезопасными FIFO-каналами.

| Функция | Назначение |
| :--- | :--- |
| `go(fn, args...)` | Запускает `fn(args...)` в отдельном потоке ОС; возвращает дескриптор задачи |
| `await(task)` | Дожидается завершения потока и возвращает результат |
| `chan()` | Создаёт потокобезопасный FIFO-канал |
| `send(ch, val)` | Отправляет значение в канал |
| `recv(ch)` | Блокируется до получения значения (`nil`, если канал закрыт и пуст) |
| `try_recv(ch)` | Неблокирующее чтение |
| `close_chan(ch)` | Закрывает канал и пробуждает ожидающих читателей |
| `spawn(cmd)` / `task_done(h)` / `task_wait(h)` | Асинхронный запуск системных команд |

```qotro
q'(ch, id: int, n: int) {
    sum := 0
    @ i <- 1..=n { sum += i }
    send(ch, { worker: id, sum: sum })
    ^ sum
} => worker_sum

ch := chan()
t1 := go(worker_sum, ch, 1, 1000)
t2 := go(worker_sum, ch, 2, 2000)

r1 := await(t1)
r2 := await(t2)
m1 := recv(ch)
m2 := recv(ch)
close_chan(ch)

~>> (r1, r2, m1, m2)
```

> [!NOTE]
> Каждый поток `go` работает в собственной изолированной куче GC — никаких гонок данных. Обмен данными происходит через возврат `await` или сообщения в `chan()`.

---

## 13. Модули (`link`) и стандартная библиотека (`std/`)

Подключай свои файлы или модули стандартной библиотеки через `link`:

```qotro
link "std/math.qo"
link "std/collections.qo"
link "std/crypto.qo"
link "std/test.qo"
```

### Справочник по `std/`

| Модуль | Экспортируемые константы и функции |
| :--- | :--- |
| `std/math.qo` | `PI`, `TAU`, `E`, `PHI`, `deg2rad`, `rad2deg`, `lerp`, `inv_lerp`, `remap`, `smoothstep`, `gcd`, `lcm`, `is_prime`, `factorial`, `sum`, `mean`, `median`, `vec2_dot`, `vec2_dist` |
| `std/collections.qo` | `reverse`, `unique`, `flatten`, `chunk`, `take`, `drop`, `count_by`, `group_by`, `range_step`, `merge_maps`, `entries`, `from_entries` |
| `std/crypto.qo` | `fnv1a`, `djb2`, `hex_encode`, `hex_decode`, `base64_encode`, `base64_decode`, `xor_cipher` |
| `std/test.qo` | `assert_eq`, `assert_true`, `assert_fault`, `test_summary` |
| `std/regex.qo` | `regex_compile`, `Regex::test`, `Regex::find`, `Regex::find_all`, `regex_replace`, `regex_split`, `regex_full_match` |
| `std/time.qo` | `now_unix`, `now_ms`, `now_ns`, `format_iso_utc`, `is_leap_year`, `days_in_month`, `format_duration`, `stopwatch_start` |
| `std/ui.qo` | `ui_ctx`, `ui_begin`, `ui_end`, `ui_panel`, `ui_label`, `ui_button`, `ui_checkbox`, `ui_slider`, `ui_progress`, `ui_textbox` |

```qotro
link "std/crypto.qo"
link "std/test.qo"

encoded := base64_encode("Q'otro v1.2")
assert_eq("b64 roundtrip", base64_decode(encoded), "Q'otro v1.2")
assert_true("fnv1a non-zero", fnv1a("hello") != 0)
assert_fault("trap check", q'() { fault "boom" })
test_summary()
```

---

## 14. Всё из коробки: файлы, JSON, HTTP, KV БД, математика, 2D графика и GC

| Категория | Встроенные функции |
| :--- | :--- |
| **Файловая система** | `read_file`, `write_file`, `append_file`, `file_exists`, `read_bytes`, `write_bytes`, `list_dir`, `mkdir`, `rm`, `is_dir` |
| **JSON** | `json_parse`, `json_stringify`, `json_esc`, `json_get`, `json_num`, `json_float` |
| **HTTP клиент и сервер** | `http_get`, `http_post`, `http_req`, `http_listen`, `http_accept`, `http_method`, `http_path`, `http_body`, `http_send`, `http_send_status` (сокеты на чистом C + **WinHTTP HTTPS** на Windows) |
| **Хранилище KV БД** | `kv_open`, `kv_set`, `kv_get`, `kv_has`, `kv_del`, `kv_keys` |
| **Математика (64-бит C)** | `abs`, `min`, `max`, `clamp`, `sqrt`, `sin`, `cos`, `tan`, `atan2`, `pow`, `exp`, `log`, `floor`, `ceil`, `round`, `mes`, `ames`, `rand` |
| **Биты и байты** | `bit_and`, `bit_or`, `bit_xor`, `bit_not`, `bit_shl`, `bit_shr`, `ord`, `chr`, `str_bytes`, `bytes_str` |
| **2D графика** | `rgb`, `win_open`, `win_poll`, `win_clear`, `win_color`, `win_pixel`, `win_rect`, `win_circle`, `win_line`, `win_text`, `win_present`, `win_save`, `key_down`, `mouse_x`, `mouse_y`, `mouse_down`, `app_window` |
| **Bytes и C FFI** | `bytes`, `bytes_len`, `bytes_push`, `bytes_slice`, `bytes_get/set_u16/u32/i64/f32_le/be`, `bytes_to_hex`, `bytes_ptr`, `ffi_open`, `ffi_sym`, `ffi_bind`, `ffi_call`, `ffi_close` |
| **TCP/UDP, WebSocket и TLS** | `tcp_listen`, `tcp_accept`, `tcp_connect`, `tcp_send`, `tcp_recv`, `udp_bind`, `udp_send_to`, `udp_recv_from`, `ws_listen`, `ws_accept`, `ws_connect`, `ws_send`, `ws_recv`, `tls_available`, `tls_connect` |
| **Подпроцессы, Regex, Time и ZIP** | `proc_spawn`, `proc_write`, `proc_read_stdout`, `proc_read_stderr`, `proc_wait`, `proc_run`, `regex_match`, `regex_find`, `regex_replace`, `time_unix`, `time_utc`, `crc32`, `deflate_*`, `gzip_*`, `zip_*` |
| **Аудио, PNG/BMP, ввод и десктоп** | `sfx_tone`, `sfx_play`, `audio_encode_wav`, `audio_write_wav`, `img_new`, `img_load_png`, `img_save_png`, `img_load_bmp`, `win_blit`, `win_clip`, `win_measure_text`, `frame_begin`, `delta_time`, `fps`, `key_pressed`, `key_char`, `mouse_wheel`, `clipboard_get/set`, `dialog_open_file/save_file` |
| **Система и GC** | `exec`, `args`, `env`, `time_ms`, `sleep`, `select`, `chan_len`, `chan_closed`, `gc_collect`, `gc_stats` |

### Пример JSON + KV БД + GC

```qotro
doc := json_parse("{\"name\":\"Q'otro\",\"tags\":[\"fast\",\"alien\"]}")
~>> doc.name
~>> json_stringify(doc)

db := kv_open(".guide_demo.qkv")
kv_set(db, "mode", "warp")
~>> kv_get(db, "mode")
~>> gc_stats()
```

---

## 15. Инструменты разработки и сборка в один бинарник

### Статическая проверка типов (`qotro check`)

Находи ошибки типов и синтаксиса ещё до запуска программы:

```sh
qotro check app.qo
```

### Встроенный LSP-сервер (`qotro lsp`)

Q'otro включает готовый сервер Language Server Protocol (JSON-RPC 2.0) без сторонних зависимостей. Подключи VS Code, Neovim, Helix или Zed к команде `qotro lsp`. Расширение подсветки для VS Code находится в [`editors/vscode/`](./editors/vscode/).

### Выбор движка: ARM64 JIT или VM

```sh
qotro --jit bench.qo   # нативный машинный код ARM64 JIT (aarch64)
qotro --vm bench.qo    # байткод-VM с Computed Goto (работает везде)
```

### Упаковка в один исполняемый файл (QVFS)

Собери главный скрипт, все подключённые модули (`link` и `std/`) и любые ресурсы в **один автономный бинарник**:

```sh
qotro build app.qo -o my_app --asset config.json
./my_app
```

---

## 16. Три готовых мини-проекта от начала до конца

### Проект A — Параллельный поиск простых чисел (`std/math.qo` + `go` + `chan`)

```qotro
link "std/math.qo"

q'(ch, lo: int, hi: int) {
    primes := []
    @ n <- lo..=hi {
        ? is_prime(n) { push(primes, n) }
    }
    send(ch, (lo, hi, len(primes)))
    ^ len(primes)
} => scan_range

t0 := time_ms()
ch := chan()
w1 := go(scan_range, ch, 2, 2500)
w2 := go(scan_range, ch, 2501, 5000)

c1 := await(w1)
c2 := await(w2)
r1 := recv(ch)
r2 := recv(ch)
close_chan(ch)

elapsed := time_ms() - t0
~>> <tag: "PRIMES", color: "green"> "Найдено ${c1 + c2} простых за ${elapsed} мс"
~>> <tag: "CHUNKS", color: "cyan"> [r1, r2]
```

### Проект B — Менеджер задач (`form`, `<state>`, `??`, `guard`/`trap`, JSON)

```qotro
form Task {
    id: int = 0,
    title: str = "",
    done: bool = false
}

q'() <state(seq = 0)> {
    seq += 1
    ^ seq
} => next_id

q'(self: Task) {
    self.done = true
} => Task::complete

q'(self: Task) : str {
    ^ ?? self.done {
        | true  => "[x] #${self.id} ${self.title}"
        | false => "[ ] #${self.id} ${self.title}"
    }
} => Task::format

q'(title: str) : Task {
    | len(trim(title)) == 0 => { fault "название задачи не может быть пустым" }
    | _                     => ^ Task(next_id(), trim(title), false)
} => create_task

tasks := []
push(tasks, create_task("Добавить логотип Q'otro"))
push(tasks, create_task("Написать полный гайд"))
tasks[0].complete()

guard {
    push(tasks, create_task("   "))
} trap e {
    ~>> <tag: "VALIDATION", color: "yellow"> e
}

@ t <- tasks {
    ~>> t.format()
}

~>> <tag: "JSON", json: true> tasks
```

### Проект C — JSON Micro-API сервер на чистом Q'otro

```qotro
srv := http_listen(8080)
? srv < 0 {
    ~>> <tag: "ERR", color: "red"> "Не удалось занять порт 8080"
} ! {
    ~>> <tag: "API", color: "cyan"> "Сервер запущен: http://127.0.0.1:8080"
    @ {
        req := http_accept(srv)
        ? req >= 0 {
            path := http_path(req)
            ?? path {
                | "/" => {
                    http_send(req, "application/json", json_stringify({
                        service: "Q'otro API",
                        version: "1.2.0",
                        status: "ok"
                    }))
                }
                | "/ping" => {
                    http_send(req, "application/json", json_stringify({ pong: true, ts: time_ms() }))
                }
                | _ => {
                    http_send_status(req, 404, "application/json", json_stringify({ error: "not found" }))
                }
            }
        }
    }
}
```

> [!TIP]
> Проверь Проект C через `curl http://127.0.0.1:8080/ping` — ноль фреймворков, ноль Python, только чистый Q'otro!

---

<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="./assets/logo-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="./assets/logo.png">
  <img src="./assets/logo.png" width="64" alt="Логотип Q'otro">
</picture>

<p>
  <a href="./README.md"><img src="https://img.shields.io/badge/←_Назад_в-README.md-3f3f46?style=for-the-badge&labelColor=18181b" alt="README"></a>
  <a href="./GUIDE_EN.md"><img src="https://img.shields.io/badge/EN_English_Version-GUIDE__EN.md-3f3f46?style=for-the-badge&labelColor=18181b" alt="English Guide"></a>
  <a href="https://qetryz-q.github.io/qotro/"><img src="https://img.shields.io/badge/WEB_Интерактивный_UI-Онлайн--гайд-f4f4f5?style=for-the-badge&labelColor=18181b" alt="Interactive Guide"></a>
</p>

<sub><b>Q'otro v1.2.0</b> · Полное руководство на русском языке</sub>

</div>
