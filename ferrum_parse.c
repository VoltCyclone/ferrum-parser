// ferrum_parse.c — portable Ferrum / KMBox ASCII command parser.
// See ferrum_parse.h. Spec: https://docs.xferrum.dev/print.html
// No printf/sprintf/atoi/malloc: keeps newlib out of firmware images.

#include "ferrum_parse.h"
#include <string.h>

// Internal cap on arguments per command (multi keys, controller kwargs).
#define MAX_ARGS (FERRUM_MAX_MULTI + 8)
// Deepest ( / [ nesting accepted (mouse_proxy.modify needs 3).
#define MAX_DEPTH 8

// ===========================================================================
// Line accumulator
// ===========================================================================

void ferrum_line_reset(ferrum_line_t *lb)
{
	lb->pos = 0;
	lb->overflow = false;
}

void ferrum_line_tick(ferrum_line_t *lb, uint32_t now_ms)
{
	if (lb->pos > 0 && (uint32_t)(now_ms - lb->last_ms) > FERRUM_IDLE_GAP_MS) {
		lb->pos = 0;
		lb->overflow = false;
	}
}

bool ferrum_line_feed(ferrum_line_t *lb, uint8_t b, uint32_t now_ms,
                      const char **line, uint16_t *len)
{
	if (lb->pos > 0 && (uint32_t)(now_ms - lb->last_ms) > FERRUM_IDLE_GAP_MS) {
		lb->pos = 0;
		lb->overflow = false;
	}
	lb->last_ms = now_ms;

	if (b == '\r' || b == '\n') {
		bool ready = lb->pos > 0 && !lb->overflow;
		if (ready) {
			lb->buf[lb->pos] = '\0';
			*line = lb->buf;
			*len = lb->pos;
		}
		lb->pos = 0;
		lb->overflow = false;
		return ready;
	}
	if (lb->pos < FERRUM_LINE_MAX - 1)
		lb->buf[lb->pos++] = (char)b;
	else
		lb->overflow = true;
	return false;
}

// ===========================================================================
// Character helpers
// ===========================================================================

static bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c; }

// Characters kept by the spec's "Ignored Characters" rule.
static bool is_kept(char c)
{
	if (is_alpha(c) || is_digit(c)) return true;
	switch (c) {
	case '+': case '-': case '_': case '.': case ',':
	case '(': case ')': case '[': case ']': case ';': case '=':
		return true;
	default:
		return false;
	}
}

// Characters allowed in a command name.
static bool is_name_char(char c)
{
	return is_alpha(c) || is_digit(c) || c == '_' || c == '.' || c == '+' || c == '-';
}

size_t ferrum_normalize(const char *in, size_t len, char *out)
{
	size_t n = 0;
	for (size_t i = 0; i < len; i++)
		if (is_kept(in[i])) out[n++] = in[i];
	return n;
}

// Case-insensitive compare of s[0..len) against a lowercase literal.
static bool ieq(const char *s, size_t len, const char *lit)
{
	size_t i = 0;
	for (; i < len; i++)
		if (lit[i] == '\0' || lower(s[i]) != lit[i]) return false;
	return lit[i] == '\0';
}

static bool eq(const char *s, size_t len, const char *lit)
{
	return strlen(lit) == len && memcmp(s, lit, len) == 0;
}

static bool starts(const char *s, size_t len, const char *lit)
{
	size_t l = strlen(lit);
	return len >= l && memcmp(s, lit, l) == 0;
}

// ===========================================================================
// Scalar parsers
// ===========================================================================

bool ferrum_parse_int(const char *s, size_t len, int32_t *out)
{
	if (len == 0) return false;
	bool neg = false;
	size_t i = 0;
	if (s[0] == '-') { neg = true; i = 1; }
	else if (s[0] == '+') { i = 1; }
	if (i >= len) return false;
	uint32_t u = 0;
	for (; i < len; i++) {
		char c = s[i];
		if (!is_digit(c)) return false;
		uint32_t d = (uint32_t)(c - '0');
		if (u > (0xFFFFFFFFu - d) / 10u) return false;
		u = u * 10u + d;
	}
	if (neg) {
		if (u > 0x80000000u) return false;
		*out = u == 0x80000000u ? INT32_MIN : -(int32_t)u;
	} else {
		if (u > 0x7FFFFFFFu) return false;
		*out = (int32_t)u;
	}
	return true;
}

bool ferrum_parse_decimal(const char *s, size_t len, uint32_t max, uint32_t *out)
{
	size_t i = 0;
	if (len && s[0] == '+') i = 1;
	uint32_t ip = 0, fp = 0, fdigits = 0;
	bool any = false, dot = false;
	for (; i < len; i++) {
		char c = s[i];
		if (c == '.') {
			if (dot) return false;
			dot = true;
			continue;
		}
		if (!is_digit(c)) return false;
		any = true;
		if (!dot) {
			if (ip > 100000u) return false;          // far above any max
			ip = ip * 10u + (uint32_t)(c - '0');
		} else if (fdigits < 6) {
			fp = fp * 10u + (uint32_t)(c - '0');
			fdigits++;
		}                                             // further digits truncated
	}
	if (!any) return false;
	while (fdigits < 6) { fp *= 10u; fdigits++; }
	uint64_t v = (uint64_t)ip * FERRUM_DEC_ONE + fp;
	if (v > max) return false;
	*out = (uint32_t)v;
	return true;
}

static bool parse_bool_word(const char *s, size_t len, bool *out)
{
	if (ieq(s, len, "true"))  { *out = true;  return true; }
	if (ieq(s, len, "false")) { *out = false; return true; }
	return false;
}

static bool is_none(const char *s, size_t len)
{
	return ieq(s, len, "none");
}

// ===========================================================================
// Key strings (spec "Keys"); case-insensitive, quotes already stripped.
// ===========================================================================

typedef struct { const char *name; uint8_t code; } key_name_t;

static const key_name_t k_keys[] = {
	{"a", 4}, {"b", 5}, {"c", 6}, {"d", 7}, {"e", 8}, {"f", 9}, {"g", 10},
	{"h", 11}, {"i", 12}, {"j", 13}, {"k", 14}, {"l", 15}, {"m", 16}, {"n", 17},
	{"o", 18}, {"p", 19}, {"q", 20}, {"r", 21}, {"s", 22}, {"t", 23}, {"u", 24},
	{"v", 25}, {"w", 26}, {"x", 27}, {"y", 28}, {"z", 29},
	{"enter", 40}, {"esc", 41}, {"back", 42}, {"tab", 43}, {"space", 44},
	{"-", 45}, {".", 55}, {"caps", 57},
	{"f1", 58}, {"f2", 59}, {"f3", 60}, {"f4", 61}, {"f5", 62}, {"f6", 63},
	{"f7", 64}, {"f8", 65}, {"f9", 66}, {"f10", 67}, {"f11", 68}, {"f12", 69},
	{"print", 70}, {"scroll", 71}, {"pause", 72}, {"insert", 73}, {"home", 74},
	{"pgup", 75}, {"del", 76}, {"end", 77}, {"pgdown", 78},
	{"right", 79}, {"left", 80}, {"down", 81}, {"up", 82}, {"aplcat", 101},
	{"f13", 104}, {"f14", 105}, {"f15", 106}, {"f16", 107}, {"f17", 108},
	{"f18", 109}, {"f19", 110}, {"f20", 111},
	{"ctr-l", 224}, {"shift-l", 225}, {"alt-l", 226}, {"gui-l", 227},
	{"ctr-r", 228}, {"shift-r", 229}, {"alt-r", 230}, {"gui-r", 231},
	{"help", 254},
};

// Numbers win over the digit key strings "0".."9": km.down(1) is key 1, as
// in the spec's examples; the digit keys are reachable by number (30..39).
bool ferrum_parse_key(const char *s, size_t len, uint8_t *key)
{
	int32_t v;
	if (ferrum_parse_int(s, len, &v)) {
		if (v < 0 || v > 255) return false;
		*key = (uint8_t)v;
		return true;
	}
	for (size_t i = 0; i < sizeof k_keys / sizeof k_keys[0]; i++)
		if (ieq(s, len, k_keys[i].name)) { *key = k_keys[i].code; return true; }
	return false;
}

// ===========================================================================
// Controller names (spec "Controller")
// ===========================================================================

typedef struct { const char *name; int8_t axis; uint32_t btn; } ctrl_name_t;

static const ctrl_name_t k_ctrl[] = {
	{"lt", FERRUM_CAXIS_LT, 0}, {"l2", FERRUM_CAXIS_LT, 0},
	{"rt", FERRUM_CAXIS_RT, 0}, {"r2", FERRUM_CAXIS_RT, 0},
	{"lx", FERRUM_CAXIS_LX, 0}, {"ly", FERRUM_CAXIS_LY, 0},
	{"rx", FERRUM_CAXIS_RX, 0}, {"ry", FERRUM_CAXIS_RY, 0},
	{"up", -1, FERRUM_CBTN_UP}, {"right", -1, FERRUM_CBTN_RIGHT},
	{"down", -1, FERRUM_CBTN_DOWN}, {"left", -1, FERRUM_CBTN_LEFT},
	{"y", -1, FERRUM_CBTN_Y}, {"triangle", -1, FERRUM_CBTN_Y},
	{"b", -1, FERRUM_CBTN_B}, {"circle", -1, FERRUM_CBTN_B},
	{"a", -1, FERRUM_CBTN_A}, {"cross", -1, FERRUM_CBTN_A},
	{"x", -1, FERRUM_CBTN_X}, {"square", -1, FERRUM_CBTN_X},
	{"ls", -1, FERRUM_CBTN_LS}, {"l3", -1, FERRUM_CBTN_LS},
	{"rs", -1, FERRUM_CBTN_RS}, {"r3", -1, FERRUM_CBTN_RS},
	{"lb", -1, FERRUM_CBTN_LB}, {"l1", -1, FERRUM_CBTN_LB},
	{"rb", -1, FERRUM_CBTN_RB}, {"r1", -1, FERRUM_CBTN_RB},
	{"view", -1, FERRUM_CBTN_VIEW}, {"back", -1, FERRUM_CBTN_VIEW}, {"create", -1, FERRUM_CBTN_VIEW},
	{"menu", -1, FERRUM_CBTN_MENU}, {"start", -1, FERRUM_CBTN_MENU}, {"options", -1, FERRUM_CBTN_MENU},
	{"share", -1, FERRUM_CBTN_SHARE}, {"touchpad", -1, FERRUM_CBTN_SHARE},
	{"home", -1, FERRUM_CBTN_HOME}, {"guide", -1, FERRUM_CBTN_HOME}, {"ps", -1, FERRUM_CBTN_HOME},
	{"mute", -1, FERRUM_CBTN_MUTE},
};

// ===========================================================================
// Argument splitting (depth-aware, so "[(1,2),(3,4)]" is one argument)
// ===========================================================================

typedef struct { const char *p; uint16_t len; } span_t;

// Split body s[0..n) at top-level commas. "()" is zero args; one trailing
// comma is allowed, as in Python. Returns MAX_ARGS + 1 if there are too many.
static uint16_t split_args(const char *s, uint16_t n, span_t *args)
{
	if (n == 0) return 0;
	if (s[n - 1] == ',') n--;          // Python-style trailing comma
	uint16_t count = 0, start = 0;
	int depth = 0;
	for (uint16_t i = 0; i <= n; i++) {
		if (i < n) {
			char c = s[i];
			if (c == '(' || c == '[') { depth++; continue; }
			if (c == ')' || c == ']') { depth--; continue; }
			if (c != ',' || depth != 0) continue;
		}
		if (count >= MAX_ARGS) return MAX_ARGS + 1;
		args[count].p = &s[start];
		args[count].len = (uint16_t)(i - start);
		count++;
		start = (uint16_t)(i + 1);
	}
	return count;
}

static bool arg_int(const span_t *a, int32_t *v)
{
	return ferrum_parse_int(a->p, a->len, v);
}

static bool arg_range(const span_t *a, int32_t lo, int32_t hi, int32_t *v)
{
	return arg_int(a, v) && *v >= lo && *v <= hi;
}

static int32_t clamp32(int32_t v, int32_t lo, int32_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

// ===========================================================================
// Command table
// ===========================================================================

typedef enum {
	SH_NONE,        // args ignored (version, init, has_*, ...)
	SH_NOARGS,      // any argument => BAD_ARGS (device.VID, settings_locked, ...)
	SH_MOVE,
	SH_TOGGLE,      // () query, (0|1) set
	SH_CLICK,
	SH_WHEEL,
	SH_CATCH,
	SH_KEY,         // (key)
	SH_ISDOWN,
	SH_MULTI,
	SH_MASK,
	SH_SCALE,
	SH_CONTROLLER,
	SH_BAUD,
	SH_HUMAN,
	SH_TWEAK_DEC,   // () query, (0..1 decimal) set
	SH_SERIAL,      // () query; a quoted serial is handled on the raw line
	SH_PROXY_START,
	SH_PROXY_MODIFY,
} shape_t;

typedef struct {
	const char       *name;
	ferrum_cmd_kind_t kind;
	uint8_t           shape;
	uint8_t           p1;   // button mask, lock / axis / tweak / device id
	uint8_t           p2;   // direction, serial op, pid flag
} cmd_def_t;

#define D(n, k, s, a, b) { n, k, s, a, b }
static const cmd_def_t k_cmds[] = {
	D("km.version",    FERRUM_CMD_VERSION,       SH_NONE,   0, 0),
	D("km.move",       FERRUM_CMD_MOVE,          SH_MOVE,   0, 0),
	D("m",             FERRUM_CMD_MOVE,          SH_MOVE,   0, 0),
	D("km.left",       FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_LEFT, 0),
	D("km.right",      FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_RIGHT, 0),
	D("km.middle",     FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_MIDDLE, 0),
	D("km.side1",      FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_SIDE1, 0),
	D("km.side2",      FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_SIDE2, 0),
	D("km.click",      FERRUM_CMD_CLICK,         SH_CLICK,  0, 0),
	D("km.wheel",      FERRUM_CMD_WHEEL,         SH_WHEEL,  0, 0),
	D("km.lock_ml",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_ML, FERRUM_DIR_BOTH),
	D("km.lock_mr",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MR, FERRUM_DIR_BOTH),
	D("km.lock_mm",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MM, FERRUM_DIR_BOTH),
	D("km.lock_ms1",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MS1, FERRUM_DIR_BOTH),
	D("km.lock_ms2",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MS2, FERRUM_DIR_BOTH),
	D("km.lock_mx",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MX, FERRUM_DIR_BOTH),
	D("km.lock_mx+",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MX, FERRUM_DIR_POS),
	D("km.lock_mx-",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MX, FERRUM_DIR_NEG),
	D("km.lock_my",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MY, FERRUM_DIR_BOTH),
	D("km.lock_my+",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MY, FERRUM_DIR_POS),
	D("km.lock_my-",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MY, FERRUM_DIR_NEG),
	D("km.lock_mw",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MW, FERRUM_DIR_BOTH),
	D("km.lock_mw+",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MW, FERRUM_DIR_POS),
	D("km.lock_mw-",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MW, FERRUM_DIR_NEG),
	D("km.scale_mx",   FERRUM_CMD_SCALE,         SH_SCALE,  FERRUM_AXIS_X, FERRUM_DIR_BOTH),
	D("km.scale_mx+",  FERRUM_CMD_SCALE,         SH_SCALE,  FERRUM_AXIS_X, FERRUM_DIR_POS),
	D("km.scale_mx-",  FERRUM_CMD_SCALE,         SH_SCALE,  FERRUM_AXIS_X, FERRUM_DIR_NEG),
	D("km.scale_my",   FERRUM_CMD_SCALE,         SH_SCALE,  FERRUM_AXIS_Y, FERRUM_DIR_BOTH),
	D("km.scale_my+",  FERRUM_CMD_SCALE,         SH_SCALE,  FERRUM_AXIS_Y, FERRUM_DIR_POS),
	D("km.scale_my-",  FERRUM_CMD_SCALE,         SH_SCALE,  FERRUM_AXIS_Y, FERRUM_DIR_NEG),
	D("km.scale_mw",   FERRUM_CMD_SCALE,         SH_SCALE,  FERRUM_AXIS_W, FERRUM_DIR_BOTH),
	D("km.scale_mw+",  FERRUM_CMD_SCALE,         SH_SCALE,  FERRUM_AXIS_W, FERRUM_DIR_POS),
	D("km.scale_mw-",  FERRUM_CMD_SCALE,         SH_SCALE,  FERRUM_AXIS_W, FERRUM_DIR_NEG),
	D("km.catch_xy",   FERRUM_CMD_CATCH_XY,      SH_CATCH,  0, 0),
	D("km.down",       FERRUM_CMD_KB_DOWN,       SH_KEY,    0, 0),
	D("km.up",         FERRUM_CMD_KB_UP,         SH_KEY,    0, 0),
	D("km.press",      FERRUM_CMD_KB_PRESS,      SH_KEY,    0, 0),
	D("km.multidown",  FERRUM_CMD_KB_MULTIDOWN,  SH_MULTI,  0, 0),
	D("km.multiup",    FERRUM_CMD_KB_MULTIUP,    SH_MULTI,  0, 0),
	D("km.multipress", FERRUM_CMD_KB_MULTIPRESS, SH_MULTI,  0, 0),
	D("km.isdown",     FERRUM_CMD_KB_ISDOWN,     SH_ISDOWN, 0, 0),
	D("km.mask",       FERRUM_CMD_KB_MASK,       SH_MASK,   0, 0),
	D("km.init",       FERRUM_CMD_INIT,          SH_NONE,   0, 0),
	D("km.buttons",    FERRUM_CMD_CB_BUTTONS,    SH_TOGGLE, 0, 0),
	D("km.axes",       FERRUM_CMD_CB_AXES,       SH_TOGGLE, 0, 0),
	D("km.axis",       FERRUM_CMD_CB_AXES,       SH_TOGGLE, 0, 0),
	D("km.keys",       FERRUM_CMD_CB_KEYS,       SH_TOGGLE, 0, 0),
	D("km.controller_axes",    FERRUM_CMD_CB_CTRL_AXES,    SH_TOGGLE, 0, 0),
	D("km.controller_buttons", FERRUM_CMD_CB_CTRL_BUTTONS, SH_TOGGLE, 0, 0),
	D("km.echo",       FERRUM_CMD_ECHO,          SH_TOGGLE, 0, 0),
	D("km.has_mouse",      FERRUM_CMD_HAS_DEVICE, SH_NONE, FERRUM_DEV_MOUSE, 0),
	D("km.has_keyboard",   FERRUM_CMD_HAS_DEVICE, SH_NONE, FERRUM_DEV_KEYBOARD, 0),
	D("km.has_controller", FERRUM_CMD_HAS_DEVICE, SH_NONE, FERRUM_DEV_CONTROLLER, 0),
	D("device.VID",    FERRUM_CMD_DEVICE_ID,     SH_NOARGS, 0, 0),
	D("device.PID",    FERRUM_CMD_DEVICE_ID,     SH_NOARGS, 0, 1),
	D("km.controller", FERRUM_CMD_CONTROLLER,    SH_CONTROLLER, 0, 0),
	D("km.baud",       FERRUM_CMD_BAUD,          SH_BAUD,   0, 0),
	D("km.human",      FERRUM_CMD_HUMAN,         SH_HUMAN,  0, 0),
	D("ferrum.version",           FERRUM_CMD_FERRUM_VERSION,  SH_NONE,      0, 0),
	D("ferrum.output",            FERRUM_CMD_OUTPUT,          SH_TOGGLE,    0, 0),
	D("ferrum.move_multiplier",   FERRUM_CMD_TWEAK,           SH_TWEAK_DEC, FERRUM_TWEAK_MOVE_MULTIPLIER, 0),
	D("ferrum.mouse_rendering",   FERRUM_CMD_TWEAK,           SH_TOGGLE,    FERRUM_TWEAK_MOUSE_RENDERING, 0),
	D("ferrum.no_baseline_frame", FERRUM_CMD_TWEAK,           SH_TOGGLE,    FERRUM_TWEAK_NO_BASELINE_FRAME, 0),
	D("ferrum.no_button_release", FERRUM_CMD_TWEAK,           SH_TOGGLE,    FERRUM_TWEAK_NO_BUTTON_RELEASE, 0),
	D("ferrum.settings_locked",   FERRUM_CMD_SETTINGS_LOCKED, SH_NOARGS,    0, 0),
	D("ferrum.serial_mouse",      FERRUM_CMD_SERIAL, SH_SERIAL, FERRUM_DEV_MOUSE, FERRUM_SERIAL_QUERY),
	D("ferrum.serial_keyboard",   FERRUM_CMD_SERIAL, SH_SERIAL, FERRUM_DEV_KEYBOARD, FERRUM_SERIAL_QUERY),
	D("ferrum.serial_controller", FERRUM_CMD_SERIAL, SH_SERIAL, FERRUM_DEV_CONTROLLER, FERRUM_SERIAL_QUERY),
	D("ferrum.serial_mouse_reset",      FERRUM_CMD_SERIAL, SH_NONE, FERRUM_DEV_MOUSE, FERRUM_SERIAL_RESET),
	D("ferrum.serial_keyboard_reset",   FERRUM_CMD_SERIAL, SH_NONE, FERRUM_DEV_KEYBOARD, FERRUM_SERIAL_RESET),
	D("ferrum.serial_controller_reset", FERRUM_CMD_SERIAL, SH_NONE, FERRUM_DEV_CONTROLLER, FERRUM_SERIAL_RESET),
	D("mouse_proxy.start",  FERRUM_CMD_PROXY_START,  SH_PROXY_START,  0, 0),
	D("mouse_proxy.fetch",  FERRUM_CMD_PROXY_FETCH,  SH_NONE,         0, 0),
	D("mouse_proxy.modify", FERRUM_CMD_PROXY_MODIFY, SH_PROXY_MODIFY, 0, 0),
	D("mouse_proxy.stop",   FERRUM_CMD_PROXY_STOP,   SH_NONE,         0, 0),
};
#undef D
#define N_CMDS (sizeof(k_cmds) / sizeof(k_cmds[0]))

static const cmd_def_t *lookup(const char *name, size_t len)
{
	for (size_t i = 0; i < N_CMDS; i++)
		if (eq(name, len, k_cmds[i].name)) return &k_cmds[i];
	return NULL;
}

// Spec "Unsupported Commands": unknown km.* / device.* are accepted and ignored.
static bool accepted_prefix(const char *name, size_t len)
{
	return starts(name, len, "km.") || starts(name, len, "device.");
}

const char *ferrum_cmd_name(const ferrum_cmd_t *cmd)
{
	if (!cmd) return NULL;
	for (size_t i = 0; i < N_CMDS; i++) {
		const cmd_def_t *d = &k_cmds[i];
		if (d->kind != cmd->kind) continue;
		switch (d->kind) {
		case FERRUM_CMD_BUTTON:
			if (d->p1 != cmd->u.button.mask) continue;
			break;
		case FERRUM_CMD_LOCK:
			if (d->p1 != (uint8_t)cmd->u.lock.which || d->p2 != (uint8_t)cmd->u.lock.dir) continue;
			break;
		case FERRUM_CMD_SCALE:
			if (d->p1 != (uint8_t)cmd->u.scale.axis || d->p2 != (uint8_t)cmd->u.scale.dir) continue;
			break;
		case FERRUM_CMD_HAS_DEVICE:
			if (d->p1 != (uint8_t)cmd->u.has.dev) continue;
			break;
		case FERRUM_CMD_DEVICE_ID:
			if (d->p2 != (uint8_t)cmd->u.device_id.pid) continue;
			break;
		case FERRUM_CMD_TWEAK:
			if (d->p1 != (uint8_t)cmd->u.tweak.which) continue;
			break;
		case FERRUM_CMD_SERIAL:
			if (d->p1 != (uint8_t)cmd->u.serial.dev) continue;
			if ((d->p2 == FERRUM_SERIAL_RESET) != (cmd->u.serial.op == FERRUM_SERIAL_RESET)) continue;
			break;
		default:
			break;
		}
		return d->name;
	}
	return NULL;
}

bool ferrum_cmd_has_result(const ferrum_cmd_t *c)
{
	if (!c) return false;
	switch (c->kind) {
	case FERRUM_CMD_VERSION:
	case FERRUM_CMD_FERRUM_VERSION:
	case FERRUM_CMD_HAS_DEVICE:
	case FERRUM_CMD_DEVICE_ID:
	case FERRUM_CMD_CATCH_XY:
	case FERRUM_CMD_KB_ISDOWN:
	case FERRUM_CMD_SETTINGS_LOCKED:
	case FERRUM_CMD_PROXY_FETCH:
		return true;
	case FERRUM_CMD_BUTTON:
	case FERRUM_CMD_LOCK:
	case FERRUM_CMD_SCALE:
	case FERRUM_CMD_KB_MASK:
	case FERRUM_CMD_CB_BUTTONS:
	case FERRUM_CMD_CB_AXES:
	case FERRUM_CMD_CB_KEYS:
	case FERRUM_CMD_CB_CTRL_AXES:
	case FERRUM_CMD_CB_CTRL_BUTTONS:
	case FERRUM_CMD_ECHO:
	case FERRUM_CMD_OUTPUT:
	case FERRUM_CMD_TWEAK:
	case FERRUM_CMD_CONTROLLER:
	case FERRUM_CMD_SERIAL:
		return c->query;
	default:
		return false;
	}
}

// --- shape builders ---------------------------------------------------------

static bool build_controller(const span_t *a, uint16_t n, ferrum_cmd_t *out)
{
	if (n == 0) { out->query = true; return true; }
	out->u.controller.hold_ms = FERRUM_HOLD_DEFAULT;
	for (uint16_t i = 0; i < n; i++) {
		const char *s = a[i].p;
		uint16_t len = a[i].len, eqpos = 0;
		while (eqpos < len && s[eqpos] != '=') eqpos++;
		if (eqpos == 0 || eqpos >= len) return false;        // needs name=value
		const char *v = s + eqpos + 1;
		uint16_t vlen = (uint16_t)(len - eqpos - 1);
		bool none = is_none(v, vlen);
		int32_t x = 0;
		if (!none && !ferrum_parse_int(v, vlen, &x)) return false;

		if (ieq(s, eqpos, "hold")) {
			if (none || x < 0 || x > 255) return false;
			out->u.controller.hold_ms = (uint8_t)x;
			continue;
		}
		const ctrl_name_t *cn = NULL;
		for (size_t k = 0; k < sizeof k_ctrl / sizeof k_ctrl[0]; k++)
			if (ieq(s, eqpos, k_ctrl[k].name)) { cn = &k_ctrl[k]; break; }
		if (!cn) return false;

		if (cn->axis >= 0) {
			uint8_t bit = (uint8_t)(1u << cn->axis);
			if (none) {
				out->u.controller.axis_clear |= bit;
				out->u.controller.axis_set &= (uint8_t)~bit;
				continue;
			}
			bool trigger = cn->axis == FERRUM_CAXIS_LT || cn->axis == FERRUM_CAXIS_RT;
			int32_t lo = trigger ? 0 : -32768, hi = trigger ? 65535 : 32767;
			if (x < lo || x > hi) return false;
			out->u.controller.axis[cn->axis] = x;
			out->u.controller.axis_set |= bit;
			out->u.controller.axis_clear &= (uint8_t)~bit;
		} else {
			if (none) {
				out->u.controller.btn_clear |= cn->btn;
				out->u.controller.btn_set &= ~cn->btn;
				continue;
			}
			if (x != 0 && x != 1) return false;
			out->u.controller.btn_set |= cn->btn;
			out->u.controller.btn_clear &= ~cn->btn;
			if (x) out->u.controller.btn_value |= cn->btn;
			else   out->u.controller.btn_value &= ~cn->btn;
		}
	}
	return true;
}

// Validate "[(x,y,s,b),(...)]" (normalized; trailing commas allowed) and count frames.
static bool check_frames(const char *s, uint16_t n, uint16_t *count)
{
	if (n < 2 || s[0] != '[' || s[n - 1] != ']') return false;
	uint16_t i = 1, end = (uint16_t)(n - 1), c = 0;
	while (i < end) {
		if (s[i] != '(') return false;
		uint16_t j = (uint16_t)(i + 1);
		while (j < end && s[j] != ')') j++;
		if (j >= end) return false;
		span_t f[MAX_ARGS];
		uint16_t k = split_args(&s[i + 1], (uint16_t)(j - i - 1), f);
		if (k != 4) return false;
		for (uint16_t q = 0; q < 4; q++) {
			int32_t v;
			if (!arg_int(&f[q], &v)) return false;
		}
		c++;
		i = (uint16_t)(j + 1);
		if (i < end) {
			if (s[i] != ',') return false;
			i++;
		}
	}
	*count = c;
	return true;
}

void ferrum_frames_begin(ferrum_frame_iter_t *it, const ferrum_cmd_t *cmd)
{
	it->p = it->end = NULL;
	if (!cmd || cmd->kind != FERRUM_CMD_PROXY_MODIFY || cmd->u.proxy_modify.len < 2) return;
	it->p = cmd->u.proxy_modify.list + 1;
	it->end = cmd->u.proxy_modify.list + cmd->u.proxy_modify.len - 1;
}

bool ferrum_frames_next(ferrum_frame_iter_t *it, ferrum_frame_t *f)
{
	if (!it->p) return false;
	while (it->p < it->end && *it->p != '(') it->p++;
	if (it->p >= it->end) return false;
	const char *close = it->p + 1;
	while (close < it->end && *close != ')') close++;
	span_t v[MAX_ARGS];
	if (split_args(it->p + 1, (uint16_t)(close - it->p - 1), v) != 4) return false;
	int32_t x, y, s, b;
	if (!arg_int(&v[0], &x) || !arg_int(&v[1], &y) || !arg_int(&v[2], &s) || !arg_int(&v[3], &b))
		return false;
	f->x = (int16_t)clamp32(x, INT16_MIN, INT16_MAX);
	f->y = (int16_t)clamp32(y, INT16_MIN, INT16_MAX);
	f->scroll = (int8_t)clamp32(s, INT8_MIN, INT8_MAX);
	f->buttons = (uint8_t)((uint32_t)b & 0x1Fu);
	it->p = close + 1;
	return true;
}

// Fill out->u from the argument list. Returns false when the arguments are
// ones the command ignores (status BAD_ARGS).
static bool build(const cmd_def_t *d, const span_t *a, uint16_t n, ferrum_cmd_t *out)
{
	int32_t v, w;
	switch ((shape_t)d->shape) {
	case SH_NONE:
		break;

	case SH_NOARGS:
		if (n != 0) return false;
		break;

	case SH_MOVE:
		if (n != 2 || !arg_int(&a[0], &v) || !arg_int(&a[1], &w)) return false;
		out->u.move.x = v;
		out->u.move.y = w;
		break;

	case SH_TOGGLE:
		v = 0;
		if (n == 0) out->query = true;
		else if (n != 1 || !arg_range(&a[0], 0, 1, &v)) return false;
		switch (d->kind) {
		case FERRUM_CMD_BUTTON:
			out->u.button.mask = d->p1;
			out->u.button.state = (uint8_t)v;
			break;
		case FERRUM_CMD_LOCK:
			out->u.lock.which = (ferrum_lock_t)d->p1;
			out->u.lock.dir = (ferrum_dir_t)d->p2;
			out->u.lock.state = (uint8_t)v;
			break;
		case FERRUM_CMD_TWEAK:
			out->u.tweak.which = (ferrum_tweak_t)d->p1;
			out->u.tweak.value = (uint32_t)v;
			break;
		default:
			out->u.cb.enable = (uint8_t)v;
			break;
		}
		break;

	case SH_CLICK:
		if (n != 1 || !arg_range(&a[0], 0, 4, &v)) return false;
		out->u.click.button = (uint8_t)v;
		break;

	case SH_WHEEL:
		if (n != 1 || !arg_int(&a[0], &v)) return false;
		out->u.wheel.amount = v;
		break;

	case SH_CATCH:
		if (n > 2) return false;
		out->u.catch_xy.dur_ms = FERRUM_CATCH_MAX_MS;   // spec default
		if (n >= 1) {
			if (!arg_int(&a[0], &v)) return false;
			out->u.catch_xy.dur_ms = (uint16_t)clamp32(v, 0, FERRUM_CATCH_MAX_MS);
		}
		if (n == 2) {
			bool f;
			if (!parse_bool_word(a[1].p, a[1].len, &f)) return false;
			out->u.catch_xy.include_sw = f;
		}
		break;

	case SH_KEY:
		if (n != 1 || !ferrum_parse_key(a[0].p, a[0].len, &out->u.key.key)) return false;
		out->u.key.valid = true;
		break;

	case SH_ISDOWN:
		// Spec: no key, or an unrecognized key, returns 0.
		out->query = true;
		out->u.key.valid = n == 1 && ferrum_parse_key(a[0].p, a[0].len, &out->u.key.key);
		if (!out->u.key.valid) out->u.key.key = 0;
		break;

	case SH_MULTI:
		if (n == 0 || n > FERRUM_MAX_MULTI) return false;
		for (uint16_t i = 0; i < n; i++)
			if (!ferrum_parse_key(a[i].p, a[i].len, &out->u.multi.keys[i])) return false;
		out->u.multi.count = (uint8_t)n;
		break;

	case SH_MASK:
		if (n < 1 || n > 2 || !ferrum_parse_key(a[0].p, a[0].len, &out->u.mask.key)) return false;
		if (n == 1) {
			out->query = true;
			break;
		}
		if (!arg_range(&a[1], 0, 1, &w)) return false;
		out->u.mask.state = (uint8_t)w;
		break;

	case SH_SCALE:
		out->u.scale.axis = (ferrum_axis_t)d->p1;
		out->u.scale.dir = (ferrum_dir_t)d->p2;
		if (n == 0) { out->query = true; break; }
		if (n != 1 || !ferrum_parse_decimal(a[0].p, a[0].len, FERRUM_SCALE_MAX, &out->u.scale.value))
			return false;
		break;

	case SH_CONTROLLER:
		if (!build_controller(a, n, out)) return false;
		break;

	case SH_BAUD:
		if (n != 1 || !arg_int(&a[0], &v) || v <= 0) return false;
		out->u.baud.baud = (uint32_t)v;
		break;

	case SH_HUMAN:
		if (n != 1 || !arg_int(&a[0], &v)) return false;
		out->u.human.level = (uint8_t)clamp32(v, 0, FERRUM_HUMAN_MAX);
		break;

	case SH_TWEAK_DEC:
		out->u.tweak.which = (ferrum_tweak_t)d->p1;
		if (n == 0) { out->query = true; break; }
		if (n != 1 || !ferrum_parse_decimal(a[0].p, a[0].len, FERRUM_DEC_ONE, &out->u.tweak.value))
			return false;
		break;

	case SH_SERIAL:
		// An unquoted serial is ignored (spec "Setting a Serial").
		if (n != 0) return false;
		out->query = true;
		break;

	case SH_PROXY_START:
		if (n != 1 || !arg_range(&a[0], FERRUM_PROXY_MIN, FERRUM_PROXY_MAX, &v)) return false;
		out->u.proxy_start.window = (uint8_t)v;
		break;

	case SH_PROXY_MODIFY:
		if (n != 1 || !check_frames(a[0].p, a[0].len, &out->u.proxy_modify.count)) return false;
		out->u.proxy_modify.list = a[0].p;
		out->u.proxy_modify.len = a[0].len;
		break;
	}

	// Per-kind fixed fields from the table.
	switch (d->kind) {
	case FERRUM_CMD_HAS_DEVICE: out->u.has.dev = (ferrum_dev_t)d->p1; break;
	case FERRUM_CMD_DEVICE_ID:  out->u.device_id.pid = d->p2 != 0; break;
	case FERRUM_CMD_SERIAL:
		out->u.serial.dev = (ferrum_dev_t)d->p1;
		out->u.serial.op = (ferrum_serial_op_t)d->p2;
		break;
	default: break;
	}
	return true;
}

// ===========================================================================
// Line parsing
// ===========================================================================

// Check one normalized segment: name(args) with balanced, properly nested
// ( ) / [ ] and nothing after the closing parenthesis. *open = index of '('.
static bool segment_ok(const char *s, uint16_t n, uint16_t *open)
{
	uint16_t p = 0;
	while (p < n && s[p] != '(') {
		if (!is_name_char(s[p])) return false;
		p++;
	}
	if (p == 0 || p >= n) return false;
	char stack[MAX_DEPTH];
	int depth = 0;
	for (uint16_t i = p; i < n; i++) {
		char c = s[i];
		if (c == '(' || c == '[') {
			if (depth >= MAX_DEPTH) return false;
			stack[depth++] = c;
		} else if (c == ')' || c == ']') {
			if (depth == 0 || stack[depth - 1] != (c == ')' ? '(' : '[')) return false;
			if (--depth == 0 && i != n - 1) return false;   // text after ')'
		}
	}
	if (depth != 0 || s[n - 1] != ')') return false;
	*open = p;
	return true;
}

// The quoted-serial form must be on its own line: ferrum.serial_<dev>("...").
// The serial is everything between the first and last double quote.
static bool detect_serial_line(ferrum_parser_t *ps)
{
	static const char *const names[] = {
		"ferrum.serial_mouse(", "ferrum.serial_keyboard(", "ferrum.serial_controller(",
	};
	const char *raw = ps->raw;
	uint16_t len = ps->raw_len, q1 = len, q2 = len;
	for (uint16_t i = 0; i < len; i++) {
		if (raw[i] != '"') continue;
		if (q1 == len) q1 = i;
		q2 = i;
	}
	if (q1 == len || q2 == q1) return false;

	char pre[40];
	size_t pl = 0;
	for (uint16_t i = 0; i < q1; i++) {
		if (!is_kept(raw[i])) continue;
		if (pl >= sizeof pre) return false;   // longer than any serial command name
		pre[pl++] = raw[i];
	}
	bool match = false;
	for (size_t k = 0; k < 3; k++)
		if (eq(pre, pl, names[k])) { match = true; break; }
	if (!match) return false;

	char post[8];
	uint16_t tail = (uint16_t)(len - q2 - 1);
	size_t ql = 0;
	for (uint16_t i = 0; i < tail; i++) {
		char c = raw[q2 + 1 + i];
		if (!is_kept(c)) continue;
		if (ql >= sizeof post) return false;
		post[ql++] = c;
	}
	if (!eq(post, ql, ")")) return false;

	// Store "name()" as the normalized text; next() fills in the serial.
	memcpy(ps->norm, pre, pl);
	ps->norm[pl] = ')';
	ps->len = (uint16_t)(pl + 1);
	ps->serial_line = true;
	return true;
}

ferrum_parse_status_t ferrum_parse_begin(ferrum_parser_t *ps, const char *line, size_t len)
{
	ps->len = ps->pos = 0;
	ps->count = 0;
	ps->serial_line = false;
	ps->raw = line;
	ps->raw_len = 0;
	if (len >= FERRUM_LINE_MAX) return FERRUM_PARSE_JUNK;
	ps->raw_len = (uint16_t)len;

	if (detect_serial_line(ps)) {
		ps->count = 1;
		return FERRUM_PARSE_OK;
	}

	ps->len = (uint16_t)ferrum_normalize(line, len, ps->norm);
	if (ps->len == 0) return FERRUM_PARSE_EMPTY;

	uint16_t start = 0;
	for (uint16_t i = 0; i <= ps->len; i++) {
		if (i < ps->len && ps->norm[i] != ';') continue;
		uint16_t n = (uint16_t)(i - start);
		if (n > 0) {
			uint16_t open;
			if (!segment_ok(&ps->norm[start], n, &open)) return FERRUM_PARSE_JUNK;
			if (!lookup(&ps->norm[start], open) && !accepted_prefix(&ps->norm[start], open))
				return FERRUM_PARSE_JUNK;
			if (ps->count == 255) return FERRUM_PARSE_JUNK;
			ps->count++;
		}
		start = (uint16_t)(i + 1);
	}
	return ps->count ? FERRUM_PARSE_OK : FERRUM_PARSE_EMPTY;
}

void ferrum_parse_rewind(ferrum_parser_t *ps)
{
	ps->pos = 0;
}

bool ferrum_parse_next(ferrum_parser_t *ps, ferrum_cmd_t *cmd, ferrum_parse_status_t *st)
{
	memset(cmd, 0, sizeof(*cmd));
	// Skip empty segments.
	while (ps->pos < ps->len && ps->norm[ps->pos] == ';') ps->pos++;
	if (ps->pos >= ps->len) return false;

	const char *s = &ps->norm[ps->pos];
	uint16_t n = 0;
	while (ps->pos + n < ps->len && s[n] != ';') n++;
	ps->pos = (uint16_t)(ps->pos + n);

	uint16_t open = 0;
	while (s[open] != '(') open++;
	const cmd_def_t *d = lookup(s, open);
	if (!d) { *st = FERRUM_PARSE_UNKNOWN; return true; }

	if (ps->serial_line) {
		// Quoted serial: everything between the first and last quote of the raw line.
		const char *q1 = (const char *)memchr(ps->raw, '"', ps->raw_len);
		const char *q2 = ps->raw + ps->raw_len - 1;
		while (*q2 != '"') q2--;
		size_t sl = (size_t)(q2 - q1 - 1);
		if (sl == 0 || sl > FERRUM_SERIAL_MAX) { *st = FERRUM_PARSE_BAD_ARGS; return true; }
		cmd->kind = FERRUM_CMD_SERIAL;
		cmd->u.serial.dev = (ferrum_dev_t)d->p1;
		cmd->u.serial.op = FERRUM_SERIAL_SET;
		cmd->u.serial.str = q1 + 1;
		cmd->u.serial.len = (uint8_t)sl;
		*st = FERRUM_PARSE_OK;
		return true;
	}

	span_t args[MAX_ARGS];
	uint16_t nargs = split_args(&s[open + 1], (uint16_t)(n - open - 2), args);
	cmd->kind = d->kind;
	bool ok = (nargs <= MAX_ARGS || d->shape == SH_NONE) &&
	          build(d, args, nargs > MAX_ARGS ? 0 : nargs, cmd);
	if (!ok) {
		memset(cmd, 0, sizeof(*cmd));
		*st = FERRUM_PARSE_BAD_ARGS;
		return true;
	}
	*st = FERRUM_PARSE_OK;
	return true;
}

ferrum_parse_status_t ferrum_parse_line(const char *line, size_t len, ferrum_cmd_t *out)
{
	ferrum_parser_t ps;
	memset(out, 0, sizeof(*out));
	ferrum_parse_status_t st = ferrum_parse_begin(&ps, line, len);
	if (st != FERRUM_PARSE_OK) return st;
	if (ps.count > 1) return FERRUM_PARSE_MULTI;
	if (!ferrum_parse_next(&ps, out, &st)) return FERRUM_PARSE_EMPTY;
	// The modify list points into ps, which goes out of scope here: callers
	// that handle mouse_proxy.modify must use ferrum_parse_begin/next.
	if (out->kind == FERRUM_CMD_PROXY_MODIFY) {
		out->u.proxy_modify.list = NULL;
		out->u.proxy_modify.len = 0;
	}
	return st;
}

// ===========================================================================
// Formatters
// ===========================================================================

size_t ferrum_format_int(int32_t v, char *buf)
{
	char tmp[11];
	size_t n = 0, out = 0;
	uint32_t u = v < 0 ? (uint32_t)(-(int64_t)v) : (uint32_t)v;
	if (u == 0) tmp[n++] = '0';
	while (u) { tmp[n++] = (char)('0' + (u % 10u)); u /= 10u; }
	if (v < 0) buf[out++] = '-';
	while (n) buf[out++] = tmp[--n];
	return out;
}

static size_t put(char *buf, size_t n, const char *s)
{
	while (*s) buf[n++] = *s++;
	return n;
}

static size_t put_int(char *buf, size_t n, int32_t v)
{
	return n + ferrum_format_int(v, &buf[n]);
}

static size_t put_cb_end(char *buf, size_t n)
{
	return put(buf, n, "\r\n" FERRUM_PROMPT);
}

size_t ferrum_fmt_version(char *buf)
{
	return put(buf, 0, "kmbox: Ferrum\r\n");
}

size_t ferrum_fmt_version_legacy(char *buf)
{
	return put(buf, 0, "kmbox: 2.0.0 Aug 31 2020 21:49:51\r\n");
}

size_t ferrum_fmt_ferrum_version(char *buf)
{
	return put(buf, 0, "v" FERRUM_API_VERSION "\r\n");
}

size_t ferrum_fmt_bool(char *buf, bool v)
{
	buf[0] = v ? '1' : '0';
	buf[1] = '\r';
	buf[2] = '\n';
	return 3;
}

size_t ferrum_fmt_pair(char *buf, int32_t x, int32_t y)
{
	size_t n = put(buf, 0, "(");
	n = put_int(buf, n, x);
	n = put(buf, n, ", ");
	n = put_int(buf, n, y);
	return put(buf, n, ")\r\n");
}

// Python float repr for millionths: "0.25", "1.0", "16.0".
static size_t put_decimal(char *buf, size_t n, uint32_t v)
{
	n = put_int(buf, n, (int32_t)(v / FERRUM_DEC_ONE));
	buf[n++] = '.';
	uint32_t f = v % FERRUM_DEC_ONE;
	char d[6];
	for (int i = 5; i >= 0; i--) { d[i] = (char)('0' + f % 10u); f /= 10u; }
	int last = 5;
	while (last > 0 && d[last] == '0') last--;
	for (int i = 0; i <= last; i++) buf[n++] = d[i];
	return n;
}

size_t ferrum_fmt_decimal(char *buf, uint32_t v)
{
	return put(buf, put_decimal(buf, 0, v), "\r\n");
}

size_t ferrum_fmt_scale_pair(char *buf, uint32_t pos, uint32_t neg)
{
	size_t n = put(buf, 0, "(");
	n = put_decimal(buf, n, pos);
	n = put(buf, n, ", ");
	n = put_decimal(buf, n, neg);
	return put(buf, n, ")\r\n");
}

size_t ferrum_fmt_device_id(char *buf, bool pid, uint16_t id)
{
	static const char hex[] = "0123456789abcdef";
	size_t n = put(buf, 0, pid ? "PID=" : "VID=");
	for (int s = 12; s >= 0; s -= 4) buf[n++] = hex[(id >> s) & 0xFu];
	return put(buf, n, "\r\n");
}

size_t ferrum_fmt_serial(char *buf, const char *s, size_t len)
{
	if (len > FERRUM_SERIAL_MAX) len = FERRUM_SERIAL_MAX;
	size_t n = 0;
	buf[n++] = '"';
	memcpy(&buf[n], s, len);
	n += len;
	buf[n++] = '"';
	return put(buf, n, "\r\n");
}

size_t ferrum_fmt_controller(char *buf, uint32_t buttons, const int32_t axes[FERRUM_CAXIS__COUNT])
{
	size_t n = put(buf, 0, "(");
	n = put_int(buf, n, (int32_t)(buttons & FERRUM_CBTN_ALL));
	for (int i = 0; i < FERRUM_CAXIS__COUNT; i++) {
		n = put(buf, n, ", ");
		n = put_int(buf, n, axes[i]);
	}
	return put(buf, n, ")\r\n");
}

size_t ferrum_fmt_buttons_cb(char *buf, uint8_t bitmap)
{
	size_t n = put(buf, 0, "km.");
	buf[n++] = (char)bitmap;
	return put_cb_end(buf, n);
}

size_t ferrum_fmt_axes_cb(char *buf, int32_t dx, int32_t dy, int32_t scroll)
{
	size_t n = put(buf, 0, "Axes(");
	n = put_int(buf, n, dx);
	n = put(buf, n, ", ");
	n = put_int(buf, n, dy);
	n = put(buf, n, ", ");
	n = put_int(buf, n, scroll);
	return put_cb_end(buf, put(buf, n, ")"));
}

void ferrum_sort_keys(const uint8_t in[6], uint8_t out[6])
{
	memcpy(out, in, 6);
	for (int i = 1; i < 6; i++) {
		uint8_t v = out[i];
		int j = i - 1;
		while (j >= 0 && out[j] > v) { out[j + 1] = out[j]; j--; }
		out[j + 1] = v;
	}
}

size_t ferrum_fmt_keys_cb(char *buf, const uint8_t keys[6])
{
	uint8_t s[6];
	ferrum_sort_keys(keys, s);
	size_t n = put(buf, 0, "Keys(");
	bool first = true;
	for (int i = 0; i < 6; i++) {
		if (s[i] == 0) continue;
		if (!first) n = put(buf, n, ", ");
		n = put_int(buf, n, s[i]);
		first = false;
	}
	return put_cb_end(buf, put(buf, n, ")"));
}

size_t ferrum_fmt_ctrl_axes_cb(char *buf, const int32_t axes[FERRUM_CAXIS__COUNT])
{
	size_t n = put(buf, 0, "ControllerAxes(");
	for (int i = 0; i < FERRUM_CAXIS__COUNT; i++) {
		if (i) n = put(buf, n, ", ");
		n = put_int(buf, n, axes[i]);
	}
	return put_cb_end(buf, put(buf, n, ")"));
}

size_t ferrum_fmt_ctrl_buttons_cb(char *buf, uint32_t buttons)
{
	size_t n = put(buf, 0, "ControllerButtons(");
	n = put_int(buf, n, (int32_t)(buttons & FERRUM_CBTN_ALL));
	return put_cb_end(buf, put(buf, n, ")"));
}

size_t ferrum_fmt_fetch_begin(char *buf)
{
	return put(buf, 0, "[ ");
}

static size_t put_tuple(char *buf, size_t n, const int32_t *v, int count)
{
	buf[n++] = '(';
	for (int i = 0; i < count; i++) {
		if (i) n = put(buf, n, ", ");
		n = put_int(buf, n, v[i]);
	}
	buf[n++] = ')';
	return n;
}

size_t ferrum_fmt_fetch_frame(char *buf, bool first, int32_t x, int32_t y, int32_t scroll, uint8_t buttons)
{
	int32_t v[4] = { x, y, scroll, buttons };
	return put_tuple(buf, first ? 0 : put(buf, 0, ", "), v, 4);
}

size_t ferrum_fmt_fetch_end(char *buf)
{
	return put(buf, 0, " ]\r\n");
}

size_t ferrum_fmt_output_begin(char *buf, uint8_t seq)
{
	size_t n = put(buf, 0, "MouseOutput(");
	n = put_int(buf, n, seq);
	return put(buf, n, ", [");
}

size_t ferrum_fmt_output_frame(char *buf, bool first, uint32_t frame, int32_t x, int32_t y, int32_t scroll, uint8_t buttons)
{
	size_t n = first ? 0 : put(buf, 0, ", ");
	buf[n++] = '(';
	// frame is an unsigned counter; print it unsigned.
	char tmp[10];
	size_t t = 0;
	do { tmp[t++] = (char)('0' + frame % 10u); frame /= 10u; } while (frame);
	while (t) buf[n++] = tmp[--t];
	int32_t v[4] = { x, y, scroll, buttons };
	for (int i = 0; i < 4; i++) {
		n = put(buf, n, ", ");
		n = put_int(buf, n, v[i]);
	}
	buf[n++] = ')';
	return n;
}

size_t ferrum_fmt_output_end(char *buf)
{
	return put_cb_end(buf, put(buf, 0, "])"));
}
