// ferrum_parse.h — portable Ferrum / KMBox ASCII command parser.
//
// Spec: https://docs.xferrum.dev/print.html (formerly ferrumllc.github.io).
//
// Wire format:
//   km.move(1, 2)\r\n            any combination of \r / \n terminates a line
//   km.left(); km.right()        ';' separates several commands on one line
//   m(1, 2)                      alias for km.move;  km.axis is an alias for km.axes
//
// Before parsing, every character other than letters, digits and +-_.,()[];=
// is removed (spec "Ignored Characters"), so spacing and quotes don't matter.
//
// This library is syntax and validation only. It turns bytes into
// ferrum_cmd_t values and formats reply / callback text into caller buffers.
// It never performs I/O, allocates, or keeps global state, so each firmware
// (or host tool) keeps its own action layer and transport:
//
//     static ferrum_line_t lb;        ferrum_line_reset(&lb);
//     static ferrum_parser_t ps;      // holds the normalized line
//     const char *line; uint16_t len;
//     if (ferrum_line_feed(&lb, byte, now_ms, &line, &len) &&
//         ferrum_parse_begin(&ps, line, len) == FERRUM_PARSE_OK) {
//         echo(line, len);            // Software API only
//         ferrum_cmd_t cmd; ferrum_parse_status_t st;
//         while (ferrum_parse_next(&ps, &cmd, &st))
//             if (st == FERRUM_PARSE_OK) my_dispatch(&cmd);
//         prompt();                   // Software API only
//     }
//
// Statuses, per the spec:
//   JUNK      the whole line is invalid: discard it, send nothing back.
//   UNKNOWN   an unsupported km.* / device.* command: echo it, no effect.
//   BAD_ARGS  a known command with arguments it ignores: echo it, no effect.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FERRUM_PARSE_VERSION "0.3.0"

// Ferrum API version reported by ferrum.version() (the version the spec
// examples show). Override at compile time if a consumer tracks a newer spec.
#ifndef FERRUM_API_VERSION
#define FERRUM_API_VERSION "2.0.5"
#endif

// Longest accepted line, including the NUL. Longer lines are dropped whole.
// mouse_proxy.modify() of a full 240-slot window needs about 8 KB; consumers
// that implement the Mouse Proxy API should raise this (max 65535).
#ifndef FERRUM_LINE_MAX
#define FERRUM_LINE_MAX 256
#endif
// Most keys accepted by one km.multidown / multiup / multipress.
#ifndef FERRUM_MAX_MULTI
#define FERRUM_MAX_MULTI 32
#endif

#define FERRUM_IDLE_GAP_MS   25u     // partial line dropped after this much silence
#define FERRUM_CATCH_MAX_MS  1000u   // also the default when no duration is given
#define FERRUM_HUMAN_MAX     3u
#define FERRUM_SERIAL_MAX    126u    // longest spoofed USB serial
#define FERRUM_HOLD_DEFAULT  20u     // km.controller override hold, ms
#define FERRUM_PROXY_MIN     3u      // mouse_proxy.start window, microframes
#define FERRUM_PROXY_MAX     240u

// Decimal settings (scales, move multiplier) are fixed point in millionths.
#define FERRUM_DEC_ONE       1000000u
#define FERRUM_SCALE_MAX     (16u * FERRUM_DEC_ONE)

// Mouse button bits (HID boot-protocol order).
#define FERRUM_BTN_LEFT   0x01u
#define FERRUM_BTN_RIGHT  0x02u
#define FERRUM_BTN_MIDDLE 0x04u
#define FERRUM_BTN_SIDE1  0x08u
#define FERRUM_BTN_SIDE2  0x10u

// The input prompt. Callbacks always end with it, even with echo disabled.
#define FERRUM_PROMPT     ">>> "
#define FERRUM_PROMPT_LEN 4u

// ---------------------------------------------------------------------------
// Line accumulator
// ---------------------------------------------------------------------------

typedef struct {
	char     buf[FERRUM_LINE_MAX];
	uint16_t pos;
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
                      const char **line, uint16_t *len);

// Apply the idle-gap rule without a new byte (optional, for poll loops).
void ferrum_line_tick(ferrum_line_t *lb, uint32_t now_ms);

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

typedef enum {
	FERRUM_CMD_NONE = 0,
	// Keyboard and Mouse API (km.*)
	FERRUM_CMD_VERSION,       // km.version()
	FERRUM_CMD_MOVE,          // km.move(x, y) / m(x, y)
	FERRUM_CMD_BUTTON,        // km.left/right/middle/side1/side2([0|1])
	FERRUM_CMD_CLICK,         // km.click(0..4)
	FERRUM_CMD_WHEEL,         // km.wheel(n)
	FERRUM_CMD_LOCK,          // km.lock_ml/mr/mm/ms1/ms2/mx/my/mw[+|-]([0|1])
	FERRUM_CMD_SCALE,         // km.scale_mx/my/mw[+|-]([0..16])
	FERRUM_CMD_CATCH_XY,      // km.catch_xy([ms], [true|false])
	FERRUM_CMD_KB_DOWN,       // km.down(key)
	FERRUM_CMD_KB_UP,         // km.up(key)
	FERRUM_CMD_KB_PRESS,      // km.press(key)
	FERRUM_CMD_KB_MULTIDOWN,  // km.multidown(k1, k2, ...)
	FERRUM_CMD_KB_MULTIUP,    // km.multiup(k1, k2, ...)
	FERRUM_CMD_KB_MULTIPRESS, // km.multipress(k1, k2, ...)
	FERRUM_CMD_KB_ISDOWN,     // km.isdown([key])         — always a query
	FERRUM_CMD_KB_MASK,       // km.mask(key, [0|1])
	FERRUM_CMD_INIT,          // km.init()                — clears key masks
	FERRUM_CMD_CB_BUTTONS,    // km.buttons([0|1])
	FERRUM_CMD_CB_AXES,       // km.axes([0|1]) / km.axis
	FERRUM_CMD_CB_KEYS,       // km.keys([0|1])
	FERRUM_CMD_CB_CTRL_AXES,  // km.controller_axes([0|1])
	FERRUM_CMD_CB_CTRL_BUTTONS, // km.controller_buttons([0|1])
	FERRUM_CMD_ECHO,          // km.echo([0|1])
	FERRUM_CMD_HAS_DEVICE,    // km.has_mouse/has_keyboard/has_controller()
	FERRUM_CMD_DEVICE_ID,     // device.VID() / device.PID()
	FERRUM_CMD_CONTROLLER,    // km.controller() / km.controller(name=value, ...)
	FERRUM_CMD_BAUD,          // km.baud(n > 0)           — Legacy API
	FERRUM_CMD_HUMAN,         // km.human(level)          — Hurra extension
	// Ferrum API (ferrum.*)
	FERRUM_CMD_FERRUM_VERSION,  // ferrum.version()
	FERRUM_CMD_OUTPUT,          // ferrum.output([0|1])
	FERRUM_CMD_TWEAK,           // ferrum.move_multiplier/mouse_rendering/...
	FERRUM_CMD_SETTINGS_LOCKED, // ferrum.settings_locked() — read only
	FERRUM_CMD_SERIAL,          // ferrum.serial_<dev>(["serial"]) / _reset()
	// Mouse Proxy API (mouse_proxy.*)
	FERRUM_CMD_PROXY_START,     // mouse_proxy.start(3..240)
	FERRUM_CMD_PROXY_FETCH,     // mouse_proxy.fetch()
	FERRUM_CMD_PROXY_MODIFY,    // mouse_proxy.modify([(x, y, scroll, buttons), ...])
	FERRUM_CMD_PROXY_STOP,      // mouse_proxy.stop()
	FERRUM_CMD__COUNT
} ferrum_cmd_kind_t;

// Lock targets. The order of the first seven is stable (lock bitmaps).
typedef enum {
	FERRUM_LOCK_ML = 0,
	FERRUM_LOCK_MR,
	FERRUM_LOCK_MM,
	FERRUM_LOCK_MS1,
	FERRUM_LOCK_MS2,
	FERRUM_LOCK_MX,
	FERRUM_LOCK_MY,
	FERRUM_LOCK_MW,
	FERRUM_LOCK__COUNT
} ferrum_lock_t;

// Direction of an axis lock or scale. Buttons always use BOTH.
typedef enum {
	FERRUM_DIR_BOTH = 0,
	FERRUM_DIR_POS,     // '+': right / down / scroll up
	FERRUM_DIR_NEG,     // '-': left / up / scroll down
} ferrum_dir_t;

typedef enum { FERRUM_AXIS_X = 0, FERRUM_AXIS_Y, FERRUM_AXIS_W } ferrum_axis_t;
typedef enum { FERRUM_DEV_MOUSE = 0, FERRUM_DEV_KEYBOARD, FERRUM_DEV_CONTROLLER } ferrum_dev_t;

typedef enum {
	FERRUM_TWEAK_MOVE_MULTIPLIER = 0,  // decimal 0..1
	FERRUM_TWEAK_MOUSE_RENDERING,      // 0|1
	FERRUM_TWEAK_NO_BASELINE_FRAME,    // 0|1
	FERRUM_TWEAK_NO_BUTTON_RELEASE,    // 0|1
} ferrum_tweak_t;

typedef enum { FERRUM_SERIAL_QUERY = 0, FERRUM_SERIAL_SET, FERRUM_SERIAL_RESET } ferrum_serial_op_t;

// Controller axes, in reply / callback order.
typedef enum {
	FERRUM_CAXIS_LT = 0, FERRUM_CAXIS_RT, FERRUM_CAXIS_LX, FERRUM_CAXIS_LY,
	FERRUM_CAXIS_RX, FERRUM_CAXIS_RY, FERRUM_CAXIS__COUNT
} ferrum_caxis_t;

// Controller button bits (spec "Controller > Buttons").
#define FERRUM_CBTN_UP     (1u << 0)
#define FERRUM_CBTN_RIGHT  (1u << 1)
#define FERRUM_CBTN_DOWN   (1u << 2)
#define FERRUM_CBTN_LEFT   (1u << 3)
#define FERRUM_CBTN_Y      (1u << 4)
#define FERRUM_CBTN_B      (1u << 5)
#define FERRUM_CBTN_A      (1u << 6)
#define FERRUM_CBTN_X      (1u << 7)
#define FERRUM_CBTN_LS     (1u << 8)
#define FERRUM_CBTN_RS     (1u << 9)
#define FERRUM_CBTN_LB     (1u << 10)
#define FERRUM_CBTN_RB     (1u << 11)
#define FERRUM_CBTN_VIEW   (1u << 12)
#define FERRUM_CBTN_MENU   (1u << 13)
#define FERRUM_CBTN_SHARE  (1u << 14)
#define FERRUM_CBTN_HOME   (1u << 15)
#define FERRUM_CBTN_MUTE   (1u << 16)
#define FERRUM_CBTN_ALL    0x1FFFFu

typedef struct {
	ferrum_cmd_kind_t kind;
	// Query form: issued without its value argument; the host expects a reply.
	bool query;
	union {
		struct { int32_t x, y; }                      move;    // raw, unclamped
		struct { uint8_t mask, state; }               button;  // state valid when !query
		struct { uint8_t button; }                    click;   // 0-based wire index 0..4
		struct { int32_t amount; }                    wheel;   // raw; spec clamps to int8
		struct { ferrum_lock_t which; ferrum_dir_t dir; uint8_t state; } lock;
		struct { ferrum_axis_t axis; ferrum_dir_t dir; uint32_t value; } scale; // millionths
		struct { uint16_t dur_ms; bool include_sw; }  catch_xy; // clamped 0..1000
		struct { uint8_t key; bool valid; }           key;     // valid=false only for isdown
		struct { uint8_t count; uint8_t keys[FERRUM_MAX_MULTI]; } multi;
		struct { uint8_t key, state; }                mask;    // state valid when !query
		struct { uint8_t enable; }                    cb;      // callbacks, echo, output
		struct { ferrum_dev_t dev; }                  has;
		struct { bool pid; }                          device_id;
		struct {
			uint8_t  axis_set;     // bit i: axis i (ferrum_caxis_t) overridden
			uint8_t  axis_clear;   // bit i: axis i given as None (end override)
			int32_t  axis[FERRUM_CAXIS__COUNT];
			uint32_t btn_set;      // FERRUM_CBTN_* overridden
			uint32_t btn_value;    // pressed state for bits in btn_set
			uint32_t btn_clear;    // FERRUM_CBTN_* given as None
			uint8_t  hold_ms;      // default FERRUM_HOLD_DEFAULT
		} controller;
		struct { uint32_t baud; }                     baud;
		struct { uint8_t level; }                     human;   // clamped 0..3
		struct { ferrum_tweak_t which; uint32_t value; } tweak; // 0/1, or millionths
		struct {
			ferrum_dev_t       dev;
			ferrum_serial_op_t op;
			const char        *str;   // SET: points into the raw line (no quotes)
			uint8_t            len;   // SET: 1..FERRUM_SERIAL_MAX
		} serial;
		struct { uint8_t window; }                    proxy_start;
		struct { const char *list; uint16_t len; uint16_t count; } proxy_modify;
	} u;
} ferrum_cmd_t;

typedef enum {
	FERRUM_PARSE_OK = 0,
	FERRUM_PARSE_EMPTY,     // blank line: nothing to do, nothing to echo
	FERRUM_PARSE_JUNK,      // invalid line: discard, send nothing back
	FERRUM_PARSE_UNKNOWN,   // unsupported km.* / device.* command: echo, no effect
	FERRUM_PARSE_BAD_ARGS,  // known command, arguments ignored: echo, no effect
	FERRUM_PARSE_MULTI,     // ferrum_parse_line() only: the line holds several commands
} ferrum_parse_status_t;

// Parser state for one line: the normalized text and the iteration cursor.
// Pointers in yielded commands (serial, proxy_modify) stay valid until the
// next ferrum_parse_begin() on this parser and while the raw line is alive.
typedef struct {
	char        norm[FERRUM_LINE_MAX];
	uint16_t    len;
	uint16_t    pos;
	const char *raw;
	uint16_t    raw_len;
	bool        serial_line;   // the whole raw line is one quoted serial set
	uint8_t     count;         // commands on the line
} ferrum_parser_t;

// Validate a line. Returns OK when the line holds at least one command (the
// caller echoes it in Software API mode), EMPTY, or JUNK (discard silently).
ferrum_parse_status_t ferrum_parse_begin(ferrum_parser_t *ps, const char *line, size_t len);

// Yield the line's commands in order. *st is OK, UNKNOWN or BAD_ARGS; for
// anything but OK, cmd->kind is FERRUM_CMD_NONE. Returns false when done.
bool ferrum_parse_next(ferrum_parser_t *ps, ferrum_cmd_t *cmd, ferrum_parse_status_t *st);

// Restart iteration of the current line (e.g. after a has_result pre-scan).
void ferrum_parse_rewind(ferrum_parser_t *ps);

// Convenience for a line holding a single command (terminator stripped; need
// not be NUL-terminated). Returns FERRUM_PARSE_MULTI if it holds more than one.
// For a quoted serial set, u.serial.str points into line. For
// mouse_proxy.modify the frame list is not available (list == NULL): use
// ferrum_parse_begin / ferrum_parse_next to handle modify.
ferrum_parse_status_t ferrum_parse_line(const char *line, size_t len, ferrum_cmd_t *out);

// Whether a command normally sends a result (queries, version, catch_xy,
// fetch, ...). On a line with several commands only the result of the last
// command that produces one is sent; pre-scan with this to find it.
bool ferrum_cmd_has_result(const ferrum_cmd_t *cmd);

// Wire name of a command ("km.move", "km.lock_mx+", "ferrum.version", ...);
// NULL for NONE.
const char *ferrum_cmd_name(const ferrum_cmd_t *cmd);

// Mouse Proxy modify frames.
typedef struct { int16_t x, y; int8_t scroll; uint8_t buttons; } ferrum_frame_t;
typedef struct { const char *p, *end; } ferrum_frame_iter_t;
void ferrum_frames_begin(ferrum_frame_iter_t *it, const ferrum_cmd_t *cmd);
// Next frame, clamped per spec (x/y to int16, scroll to int8, buttons & 0x1F).
bool ferrum_frames_next(ferrum_frame_iter_t *it, ferrum_frame_t *f);

// ---------------------------------------------------------------------------
// Low-level helpers (exposed for consumers with extra vendor commands)
// ---------------------------------------------------------------------------

// Strict signed decimal: optional +/-, digits only, no whitespace, int32 range.
bool ferrum_parse_int(const char *s, size_t len, int32_t *out);
// Non-negative decimal ("0.5", "1", ".25") to millionths, at most max.
bool ferrum_parse_decimal(const char *s, size_t len, uint32_t max, uint32_t *out);
// Key number 0..255 or case-insensitive key string ("space", "shift-l").
bool ferrum_parse_key(const char *s, size_t len, uint8_t *key);
// Remove ignored characters; returns the new length. out may equal in.
size_t ferrum_normalize(const char *in, size_t len, char *out);

// ---------------------------------------------------------------------------
// Reply / callback formatters. Each writes into buf and returns the byte
// count (no NUL). buf must hold at least FERRUM_FMT_MAX bytes. Reply lines
// end in "\r\n"; callback lines end in "\r\n>>> " (spec: callbacks always
// carry the prompt).
// ---------------------------------------------------------------------------

#define FERRUM_FMT_MAX 160

size_t ferrum_format_int(int32_t v, char *buf);                 // needs 11 bytes
size_t ferrum_fmt_version(char *buf);                           // "kmbox: Ferrum\r\n"
size_t ferrum_fmt_version_legacy(char *buf);                    // "kmbox: 2.0.0 Aug 31 2020 21:49:51\r\n"
size_t ferrum_fmt_ferrum_version(char *buf);                    // "v2.0.5\r\n"
size_t ferrum_fmt_bool(char *buf, bool v);                      // "0\r\n" / "1\r\n"
size_t ferrum_fmt_pair(char *buf, int32_t x, int32_t y);        // "(x, y)\r\n"
size_t ferrum_fmt_decimal(char *buf, uint32_t millionths);      // "0.25\r\n", "1.0\r\n"
size_t ferrum_fmt_scale_pair(char *buf, uint32_t pos, uint32_t neg); // "(1.0, 0.25)\r\n"
size_t ferrum_fmt_device_id(char *buf, bool pid, uint16_t id);  // "VID=046d\r\n"
size_t ferrum_fmt_serial(char *buf, const char *s, size_t len); // "\"serial\"\r\n"
// "(buttons, lt, rt, lx, ly, rx, ry)\r\n"
size_t ferrum_fmt_controller(char *buf, uint32_t buttons, const int32_t axes[FERRUM_CAXIS__COUNT]);

size_t ferrum_fmt_buttons_cb(char *buf, uint8_t bitmap);        // "km.<raw byte>\r\n>>> "
size_t ferrum_fmt_axes_cb(char *buf, int32_t dx, int32_t dy, int32_t scroll); // "Axes(dx, dy, s)\r\n>>> "
// "Keys(k1, k2, ...)\r\n>>> ": ascending, zero slots skipped. keys need not be sorted.
size_t ferrum_fmt_keys_cb(char *buf, const uint8_t keys[6]);
size_t ferrum_fmt_ctrl_axes_cb(char *buf, const int32_t axes[FERRUM_CAXIS__COUNT]); // "ControllerAxes(...)\r\n>>> "
size_t ferrum_fmt_ctrl_buttons_cb(char *buf, uint32_t buttons); // "ControllerButtons(n)\r\n>>> "

// mouse_proxy.fetch() reply, streamed: begin, one call per frame, end.
//   "[ (1, 2, 0, 0), (0, 1, 0, 0) ]\r\n"     empty: "[  ]\r\n"
size_t ferrum_fmt_fetch_begin(char *buf);
size_t ferrum_fmt_fetch_frame(char *buf, bool first, int32_t x, int32_t y, int32_t scroll, uint8_t buttons);
size_t ferrum_fmt_fetch_end(char *buf);
// ferrum.output line, streamed the same way:
//   "MouseOutput(seq, [(frame, x, y, scroll, buttons), ...])\r\n>>> "
size_t ferrum_fmt_output_begin(char *buf, uint8_t seq);
size_t ferrum_fmt_output_frame(char *buf, bool first, uint32_t frame, int32_t x, int32_t y, int32_t scroll, uint8_t buttons);
size_t ferrum_fmt_output_end(char *buf);

// Ascending insertion sort of a 6-key HID array (for keys-callback dedup).
void ferrum_sort_keys(const uint8_t in[6], uint8_t out[6]);

#ifdef __cplusplus
}
#endif
