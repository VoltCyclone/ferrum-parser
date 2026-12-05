# ferrum-parser

A portable C11 parser for the Ferrum / KMBox ASCII command protocol
(`km.<name>(<args>)\r\n`, plus the `m(x, y)` alias), shared by the Hurra firmware family
and its host tools.

It only handles syntax, argument validation and formatting. It does no I/O, allocates
nothing, keeps no global state, and doesn't use printf or atoi. Each consumer keeps its
own action layer and transport. It compiles to about 2.3 KB of code on Cortex-M7 (`-Os`).

## API

| Piece | What it does |
|---|---|
| `ferrum_line_t`, `ferrum_line_feed()`, `ferrum_line_tick()` | Byte-to-line framing. Handles CR/LF, drops overflowed lines (127 chars max), and drops a partial line after 25 ms of idle so garbage from a wrong-baud burst doesn't prefix the next command. |
| `ferrum_parse_line()` → `ferrum_cmd_t` | A tagged union of the parsed command. Status is `OK` / `EMPTY` / `JUNK` / `UNKNOWN` / `BAD_ARGS`. |
| `ferrum_fmt_*()` | Reply and callback text: `0/1`, `(x, y)`, `kmbox: Ferrum`, `km.<byte>`, `Axes(...)`, `Keys(...)`. |
| `ferrum_parse_int()`, `ferrum_sort_keys()` | Helpers for consumers that add their own commands. |

```c
static ferrum_line_t lb;              // ferrum_line_reset(&lb) at init
const char *line; uint8_t len;
if (ferrum_line_feed(&lb, byte, millis(), &line, &len)) {
    ferrum_cmd_t c;
    if (ferrum_parse_line(line, len, &c) == FERRUM_PARSE_OK)
        dispatch(&c);                 // switch (c.kind) { ... }
}
```

## Commands

`version`, `move`/`m`, `left`, `right`, `middle`, `side1`, `side2`, `click`, `wheel`,
`catch_xy`, `down`, `up`, `press`, `multidown`, `multiup`, `multipress`, `isdown`, `mask`,
`init`, `buttons`, `axes`, `keys`, `baud`, `human` (a Hurra extension), and
`lock_ml`/`mr`/`mm`/`ms1`/`ms2`/`mx`/`my`.

Commands such as `km.left()` that take an optional value set `cmd.query = true` when called
without it.

## Value policy

- **Rejected (`BAD_ARGS`):** malformed integers, values outside int32, button/callback/lock
  states other than 0 or 1, click index outside 0–4, key codes and mask modes outside
  0–255, `baud <= 0`, more than 6 multi-keys, and too many arguments.
- **Clamped by the parser:** `catch_xy` duration to 0–1000 ms and `human` level to 0–3.
- **Raw int32, left to the consumer:** `move` x/y and `wheel` amount. Each firmware clamps
  or rejects them to fit its own report format.
- Commands that take no arguments (`version`, `init`) ignore any arguments given.

## Using it

Makefile firmware: compile `ferrum_parse.c` and add this directory to the include path.
CMake: `add_subdirectory(...)` and link `ferrum_parser`.

## Tests

```
make test        # host tests under ASan/UBSan, including a mutation fuzz
make check-arm   # cross-compile and size check with arm-none-eabi-gcc
```

The behavior matches Hurra-v2's `src/ferrum.c`. A differential run fed 1 million random
lines to both the original and the ported firmware and their outputs matched exactly, once
the deliberate key-range check was applied to the original.
