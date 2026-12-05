// ferrum_parse.h — portable Ferrum / KMBox ASCII command parser.
//
// Wire format (https://ferrumllc.github.io/print.html):
//   km.<name>(<args>)\r\n     (a bare \n also terminates)
//   m(x, y)\r\n               (alias for km.move)
//
// This library is syntax and validation only. It turns bytes into
// ferrum_cmd_t values and formats reply / callback text into caller buffers.
// It never performs I/O, allocates, or keeps global state, so each firmware
// (or host tool) keeps its own action layer and transport:
//
//     ferrum_line_t lb;  ferrum_line_reset(&lb);
//     ...
//     const char *line; uint8_t len;
//     if (ferrum_line_feed(&lb, byte, now_ms, &line, &len)) {
//         ferrum_cmd_t cmd;
//         if (ferrum_parse_line(line, len, &cmd) == FERRUM_PARSE_OK)
//             my_dispatch(&cmd);
//     }
//
// Value policy: the parser rejects malformed or out-of-domain arguments
// (FERRUM_PARSE_BAD_ARGS). Move and wheel amounts are returned as raw int32 so
// each consumer can choose to clamp or reject; durations and levels that the
// reference firmware clamps are clamped here.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FERRUM_PARSE_VERSION "0.2.0"

#ifndef FERRUM_LINE_MAX
#define FERRUM_LINE_MAX 128        // includes the NUL; longer lines are dropped
#endif
#define FERRUM_MAX_ARGS    8
#define FERRUM_MAX_KEYS    6       // multidown/multiup/multipress
#define FERRUM_IDLE_GAP_MS 25u     // partial line dropped after this much silence
#define FERRUM_CATCH_MAX_MS 1000u
#define FERRUM_HUMAN_MAX   3u

// Mouse button bits (HID boot-protocol order).
#define FERRUM_BTN_LEFT   0x01u
#define FERRUM_BTN_RIGHT  0x02u
#define FERRUM_BTN_MIDDLE 0x04u
#define FERRUM_BTN_SIDE1  0x08u
#define FERRUM_BTN_SIDE2  0x10u

// ---------------------------------------------------------------------------
// Line accumulator
// ---------------------------------------------------------------------------

typedef struct {
	char     buf[FERRUM_LINE_MAX];
	uint8_t  pos;
	bool     overflow;
	uint32_t last_ms;
} ferrum_line_t;

void ferrum_line_reset(ferrum_line_t *lb);

// Feed one byte. now_ms is any free-running millisecond counter (wraps fine).
// Returns true when a complete, non-empty, non-overflowed line is ready;
// *line then points at a NUL-terminated copy inside lb (valid until the next
// feed) and *len is its length without the terminator.
//
// A partial line is discarded when the gap since the previous byte exceeds
// FERRUM_IDLE_GAP_MS, so a wrong-baud garbage burst cannot prefix the first
// valid command after the host reopens the port.
bool ferrum_line_feed(ferrum_line_t *lb, uint8_t b, uint32_t now_ms,
                      const char **line, uint8_t *len);

// Apply the idle-gap rule without a new byte: drops a partial line once
// FERRUM_IDLE_GAP_MS has passed since its last byte. Optional; call from a
// poll loop if partial lines should not linger until the next byte arrives.
void ferrum_line_tick(ferrum_line_t *lb, uint32_t now_ms);

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

typedef enum {
	FERRUM_CMD_NONE = 0,
	FERRUM_CMD_VERSION,      // km.version()
	FERRUM_CMD_MOVE,         // km.move(x, y) / m(x, y)
	FERRUM_CMD_BUTTON,       // km.left/right/middle/side1/side2([0|1])
	FERRUM_CMD_CLICK,        // km.click(0..4)
	FERRUM_CMD_WHEEL,        // km.wheel(n)
	FERRUM_CMD_CATCH_XY,     // km.catch_xy(ms[, true|false])  (bool in any case)
	FERRUM_CMD_KB_DOWN,      // km.down(key)
	FERRUM_CMD_KB_UP,        // km.up(key)
	FERRUM_CMD_KB_PRESS,     // km.press(key)
	FERRUM_CMD_KB_MULTIDOWN, // km.multidown(k1..k6)
	FERRUM_CMD_KB_MULTIUP,   // km.multiup(k1..k6)
	FERRUM_CMD_KB_MULTIPRESS,// km.multipress(k1..k6)
	FERRUM_CMD_KB_ISDOWN,    // km.isdown(key)          — always a query
	FERRUM_CMD_KB_MASK,      // km.mask(key[, mode])
	FERRUM_CMD_INIT,         // km.init()
	FERRUM_CMD_CB_BUTTONS,   // km.buttons([0|1])
	FERRUM_CMD_CB_AXES,      // km.axes([0|1])
	FERRUM_CMD_CB_KEYS,      // km.keys([0|1])
	FERRUM_CMD_BAUD,         // km.baud(n > 0)
	FERRUM_CMD_HUMAN,        // km.human(level)         — Hurra extension
	FERRUM_CMD_LOCK,         // km.lock_ml/mr/mm/ms1/ms2/mx/my([0|1])
	FERRUM_CMD__COUNT
} ferrum_cmd_kind_t;

typedef enum {
	FERRUM_LOCK_ML = 0,
	FERRUM_LOCK_MR,
	FERRUM_LOCK_MM,
	FERRUM_LOCK_MS1,
	FERRUM_LOCK_MS2,
	FERRUM_LOCK_MX,
	FERRUM_LOCK_MY,
	FERRUM_LOCK__COUNT
} ferrum_lock_t;

typedef struct {
	ferrum_cmd_kind_t kind;
	// Query form: the command was issued without its value argument and the
	// host expects a reply (button state, callback enable, lock, mask, isdown).
	bool query;
	union {
		struct { int32_t x, y; }               move;     // raw, unclamped
		struct { uint8_t mask, state; }        button;   // state valid when !query
		struct { uint8_t button; }             click;    // 0-based wire index 0..4
		struct { int32_t amount; }             wheel;    // raw, unclamped
		struct { uint16_t dur_ms; bool has_flag, flag; } catch_xy; // clamped 0..1000
		struct { uint8_t key; }                key;      // down/up/press/isdown
		struct { uint8_t count; uint8_t keys[FERRUM_MAX_KEYS]; } multi;
		struct { uint8_t key, mode; }          mask;     // mode valid when !query
		struct { uint8_t enable; }             cb;       // valid when !query
		struct { uint32_t baud; }              baud;
		struct { uint8_t level; }              human;    // clamped 0..3
		struct { ferrum_lock_t which; uint8_t state; } lock; // state valid when !query
	} u;
} ferrum_cmd_t;

typedef enum {
	FERRUM_PARSE_OK = 0,
	FERRUM_PARSE_EMPTY,     // blank / whitespace-only line
	FERRUM_PARSE_JUNK,      // not km.<name>(...) or m(...) syntax
	FERRUM_PARSE_UNKNOWN,   // well-formed but unrecognized command name
	FERRUM_PARSE_BAD_ARGS,  // recognized command, invalid argument list
} ferrum_parse_status_t;

// Parse one line (terminator already stripped; need not be NUL-terminated).
// On anything but FERRUM_PARSE_OK, *out->kind is FERRUM_CMD_NONE.
ferrum_parse_status_t ferrum_parse_line(const char *line, size_t len,
                                        ferrum_cmd_t *out);

// Wire name of a command kind ("move", "left", "lock_ml", ...); NULL for NONE.
// For BUTTON / LOCK pass the command so the specific name is returned.
const char *ferrum_cmd_name(const ferrum_cmd_t *cmd);

// ---------------------------------------------------------------------------
// Low-level helpers (exposed for consumers with extra vendor commands)
// ---------------------------------------------------------------------------

// Strict signed decimal: optional +/-, digits only, no whitespace, int32 range.
bool ferrum_parse_int(const char *s, size_t len, int32_t *out);

// ---------------------------------------------------------------------------
// Reply / callback formatters. Each writes into buf and returns the byte
// count (no NUL). buf must hold at least FERRUM_FMT_MAX bytes.
// ---------------------------------------------------------------------------

#define FERRUM_FMT_MAX 48

size_t ferrum_format_int(int32_t v, char *buf);                 // needs 11 bytes
size_t ferrum_fmt_version(char *buf);                           // "kmbox: Ferrum\r\n"
size_t ferrum_fmt_bool(char *buf, bool v);                      // "0\r\n" / "1\r\n"
size_t ferrum_fmt_pair(char *buf, int32_t x, int32_t y);        // "(x, y)\r\n"
size_t ferrum_fmt_buttons_cb(char *buf, uint8_t bitmap);        // "km.<raw byte>\r\n"
size_t ferrum_fmt_axes_cb(char *buf, int32_t dx, int32_t dy, int32_t scroll); // "Axes(dx, dy, s)\r\n"
// "Keys(k1, k2, ...)\r\n": ascending, zero slots skipped. keys need not be sorted.
size_t ferrum_fmt_keys_cb(char *buf, const uint8_t keys[6]);

// Ascending insertion sort of a 6-key HID array (for keys-callback dedup).
void ferrum_sort_keys(const uint8_t in[6], uint8_t out[6]);

#ifdef __cplusplus
}
#endif
