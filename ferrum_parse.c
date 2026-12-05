// ferrum_parse.c — portable Ferrum / KMBox ASCII command parser.
// See ferrum_parse.h. Derived from Hurra-v2 src/ferrum.c (reference behavior).
// No printf/sprintf/atoi/malloc: keeps newlib out of firmware images.

#include "ferrum_parse.h"
#include <string.h>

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
                      const char **line, uint8_t *len)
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
		if (c < '0' || c > '9') return false;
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

// Ferrum spec §5: the include_sw flag accepts true/false in any case.
static bool ieq(const char *s, const char *lit, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		char c = s[i];
		if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
		if (c != lit[i]) return false;
	}
	return true;
}

static bool parse_bool(const char *s, size_t len, bool *out)
{
	if (len == 4 && ieq(s, "true", 4))  { *out = true;  return true; }
	if (len == 5 && ieq(s, "false", 5)) { *out = false; return true; }
	return false;
}

// ===========================================================================
// Argument tokenizer
// ===========================================================================

typedef struct {
	const char *p;
	uint8_t     len;
} arg_t;

static void trim(const char **p, uint8_t *len)
{
	const char *s = *p;
	uint8_t n = *len;
	while (n && (*s == ' ' || *s == '\t')) { s++; n--; }
	while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
	*p = s; *len = n;
}

// Split "a, b, c". Returns FERRUM_MAX_ARGS + 1 when there are too many, which
// every command rejects. "()" counts as zero args.
static uint8_t split_args(const char *s, uint8_t len, arg_t *args)
{
	uint8_t n = 0, start = 0;
	for (uint16_t i = 0; i <= len; i++) {
		if (i == len || s[i] == ',') {
			if (n >= FERRUM_MAX_ARGS) return FERRUM_MAX_ARGS + 1;
			const char *p = &s[start];
			uint8_t l = (uint8_t)(i - start);
			trim(&p, &l);
			args[n].p = p;
			args[n].len = l;
			n++;
			start = (uint8_t)(i + 1);
		}
	}
	if (n == 1 && args[0].len == 0) return 0;
	return n;
}

static bool arg_int(const arg_t *a, int32_t *v)
{
	return ferrum_parse_int(a->p, a->len, v);
}

static bool arg_range(const arg_t *a, int32_t lo, int32_t hi, int32_t *v)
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
	SH_NONE,      // args ignored (version, init)
	SH_MOVE,
	SH_TOGGLE,    // () query, (0|1) set — button / callback / lock
	SH_CLICK,
	SH_WHEEL,
	SH_CATCH,
	SH_KEY,       // (key)
	SH_MULTI,
	SH_MASK,
	SH_BAUD,
	SH_HUMAN,
} shape_t;

typedef struct {
	const char       *name;
	uint8_t           name_len;
	ferrum_cmd_kind_t kind;
	shape_t           shape;
	uint8_t           param;   // button mask or lock id
} cmd_def_t;

#define DEF(n, k, s, p) { n, (uint8_t)(sizeof(n) - 1), k, s, p }
static const cmd_def_t k_cmds[] = {
	DEF("version",    FERRUM_CMD_VERSION,       SH_NONE,   0),
	DEF("move",       FERRUM_CMD_MOVE,          SH_MOVE,   0),
	DEF("left",       FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_LEFT),
	DEF("right",      FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_RIGHT),
	DEF("middle",     FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_MIDDLE),
	DEF("side1",      FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_SIDE1),
	DEF("side2",      FERRUM_CMD_BUTTON,        SH_TOGGLE, FERRUM_BTN_SIDE2),
	DEF("click",      FERRUM_CMD_CLICK,         SH_CLICK,  0),
	DEF("wheel",      FERRUM_CMD_WHEEL,         SH_WHEEL,  0),
	DEF("catch_xy",   FERRUM_CMD_CATCH_XY,      SH_CATCH,  0),
	DEF("down",       FERRUM_CMD_KB_DOWN,       SH_KEY,    0),
	DEF("up",         FERRUM_CMD_KB_UP,         SH_KEY,    0),
	DEF("press",      FERRUM_CMD_KB_PRESS,      SH_KEY,    0),
	DEF("multidown",  FERRUM_CMD_KB_MULTIDOWN,  SH_MULTI,  0),
	DEF("multiup",    FERRUM_CMD_KB_MULTIUP,    SH_MULTI,  0),
	DEF("multipress", FERRUM_CMD_KB_MULTIPRESS, SH_MULTI,  0),
	DEF("isdown",     FERRUM_CMD_KB_ISDOWN,     SH_KEY,    0),
	DEF("mask",       FERRUM_CMD_KB_MASK,       SH_MASK,   0),
	DEF("init",       FERRUM_CMD_INIT,          SH_NONE,   0),
	DEF("buttons",    FERRUM_CMD_CB_BUTTONS,    SH_TOGGLE, 0),
	DEF("axes",       FERRUM_CMD_CB_AXES,       SH_TOGGLE, 0),
	DEF("keys",       FERRUM_CMD_CB_KEYS,       SH_TOGGLE, 0),
	DEF("baud",       FERRUM_CMD_BAUD,          SH_BAUD,   0),
	DEF("human",      FERRUM_CMD_HUMAN,         SH_HUMAN,  0),
	DEF("lock_ml",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_ML),
	DEF("lock_mr",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MR),
	DEF("lock_mm",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MM),
	DEF("lock_ms1",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MS1),
	DEF("lock_ms2",   FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MS2),
	DEF("lock_mx",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MX),
	DEF("lock_my",    FERRUM_CMD_LOCK,          SH_TOGGLE, FERRUM_LOCK_MY),
};
#undef DEF
#define N_CMDS (sizeof(k_cmds) / sizeof(k_cmds[0]))

static const cmd_def_t *lookup(const char *name, uint8_t len)
{
	for (size_t i = 0; i < N_CMDS; i++)
		if (k_cmds[i].name_len == len && memcmp(k_cmds[i].name, name, len) == 0)
			return &k_cmds[i];
	return NULL;
}

const char *ferrum_cmd_name(const ferrum_cmd_t *cmd)
{
	if (!cmd) return NULL;
	for (size_t i = 0; i < N_CMDS; i++) {
		const cmd_def_t *d = &k_cmds[i];
		if (d->kind != cmd->kind) continue;
		if (d->kind == FERRUM_CMD_BUTTON && d->param != cmd->u.button.mask) continue;
		if (d->kind == FERRUM_CMD_LOCK && d->param != (uint8_t)cmd->u.lock.which) continue;
		return d->name;
	}
	return NULL;
}

// Fill out->u from args. Returns false on invalid arguments.
static bool build(const cmd_def_t *d, const arg_t *a, uint8_t n, ferrum_cmd_t *out)
{
	int32_t v, w;
	switch (d->shape) {
	case SH_NONE:
		return true;

	case SH_MOVE:
		if (n != 2 || !arg_int(&a[0], &v) || !arg_int(&a[1], &w)) return false;
		out->u.move.x = v;
		out->u.move.y = w;
		return true;

	case SH_TOGGLE:
		if (n == 0) {
			out->query = true;
		} else if (n != 1 || !arg_range(&a[0], 0, 1, &v)) {
			return false;
		}
		if (n == 0) v = 0;
		if (d->kind == FERRUM_CMD_BUTTON) {
			out->u.button.mask = d->param;
			out->u.button.state = (uint8_t)v;
		} else if (d->kind == FERRUM_CMD_LOCK) {
			out->u.lock.which = (ferrum_lock_t)d->param;
			out->u.lock.state = (uint8_t)v;
		} else {
			out->u.cb.enable = (uint8_t)v;
		}
		return true;

	case SH_CLICK:
		if (n != 1 || !arg_range(&a[0], 0, 4, &v)) return false;
		out->u.click.button = (uint8_t)v;
		return true;

	case SH_WHEEL:
		if (n != 1 || !arg_int(&a[0], &v)) return false;
		out->u.wheel.amount = v;
		return true;

	case SH_CATCH:
		if (n < 1 || n > 2 || !arg_int(&a[0], &v)) return false;
		out->u.catch_xy.dur_ms = (uint16_t)clamp32(v, 0, FERRUM_CATCH_MAX_MS);
		if (n == 2) {
			bool f;
			if (!parse_bool(a[1].p, a[1].len, &f)) return false;
			out->u.catch_xy.has_flag = true;
			out->u.catch_xy.flag = f;
		}
		return true;

	case SH_KEY:
		if (n != 1 || !arg_range(&a[0], 0, 255, &v)) return false;
		out->u.key.key = (uint8_t)v;
		if (d->kind == FERRUM_CMD_KB_ISDOWN) out->query = true;
		return true;

	case SH_MULTI:
		if (n == 0 || n > FERRUM_MAX_KEYS) return false;
		for (uint8_t i = 0; i < n; i++) {
			if (!arg_range(&a[i], 0, 255, &v)) return false;
			out->u.multi.keys[i] = (uint8_t)v;
		}
		out->u.multi.count = n;
		return true;

	case SH_MASK:
		if (n < 1 || n > 2 || !arg_range(&a[0], 0, 255, &v)) return false;
		out->u.mask.key = (uint8_t)v;
		if (n == 1) {
			out->query = true;
			return true;
		}
		if (!arg_range(&a[1], 0, 255, &w)) return false;
		out->u.mask.mode = (uint8_t)w;
		return true;

	case SH_BAUD:
		if (n != 1 || !arg_int(&a[0], &v) || v <= 0) return false;
		out->u.baud.baud = (uint32_t)v;
		return true;

	case SH_HUMAN:
		if (n != 1 || !arg_int(&a[0], &v)) return false;
		out->u.human.level = (uint8_t)clamp32(v, 0, FERRUM_HUMAN_MAX);
		return true;
	}
	return false;
}

ferrum_parse_status_t ferrum_parse_line(const char *line, size_t len,
                                        ferrum_cmd_t *out)
{
	memset(out, 0, sizeof(*out));
	if (len >= FERRUM_LINE_MAX) return FERRUM_PARSE_JUNK;

	size_t i = 0;
	while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
	if (i >= len) return FERRUM_PARSE_EMPTY;

	const char *name, *body;
	size_t name_len, body_len;

	if (line[i] == 'm' && i + 1 < len && line[i + 1] == '(') {
		name = "move";
		name_len = 4;
		body = &line[i + 2];
		body_len = len - (i + 2);
	} else if (i + 3 <= len && line[i] == 'k' && line[i + 1] == 'm' &&
	           line[i + 2] == '.') {
		size_t ns = i + 3, p = ns;
		while (p < len && line[p] != '(') p++;
		if (p >= len) return FERRUM_PARSE_JUNK;
		name = &line[ns];
		name_len = p - ns;
		body = &line[p + 1];
		body_len = len - (p + 1);
	} else {
		return FERRUM_PARSE_JUNK;
	}
	if (name_len == 0) return FERRUM_PARSE_JUNK;

	// Last ')' closes the argument list; trailing text after it is tolerated.
	size_t b = body_len;
	while (b > 0 && body[b - 1] != ')') b--;
	if (b == 0) return FERRUM_PARSE_JUNK;
	b--;

	const cmd_def_t *d = lookup(name, (uint8_t)name_len);
	if (!d) return FERRUM_PARSE_UNKNOWN;

	arg_t args[FERRUM_MAX_ARGS];
	uint8_t nargs = split_args(body, (uint8_t)b, args);

	out->kind = d->kind;
	// Too many args is only an error for commands that read their args.
	if ((nargs > FERRUM_MAX_ARGS && d->shape != SH_NONE) || !build(d, args, nargs, out)) {
		memset(out, 0, sizeof(*out));
		return FERRUM_PARSE_BAD_ARGS;
	}
	return FERRUM_PARSE_OK;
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

size_t ferrum_fmt_version(char *buf)
{
	return put(buf, 0, "kmbox: Ferrum\r\n");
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
	size_t n = 0;
	buf[n++] = '(';
	n += ferrum_format_int(x, &buf[n]);
	n = put(buf, n, ", ");
	n += ferrum_format_int(y, &buf[n]);
	return put(buf, n, ")\r\n");
}

size_t ferrum_fmt_buttons_cb(char *buf, uint8_t bitmap)
{
	size_t n = put(buf, 0, "km.");
	buf[n++] = (char)bitmap;
	return put(buf, n, "\r\n");
}

size_t ferrum_fmt_axes_cb(char *buf, int32_t dx, int32_t dy, int32_t scroll)
{
	size_t n = put(buf, 0, "Axes(");
	n += ferrum_format_int(dx, &buf[n]);
	n = put(buf, n, ", ");
	n += ferrum_format_int(dy, &buf[n]);
	n = put(buf, n, ", ");
	n += ferrum_format_int(scroll, &buf[n]);
	return put(buf, n, ")\r\n");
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
		n += ferrum_format_int(s[i], &buf[n]);
		first = false;
	}
	return put(buf, n, ")\r\n");
}
