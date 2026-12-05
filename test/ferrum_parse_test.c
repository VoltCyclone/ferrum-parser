// Host tests for ferrum_parse. Build: make test
#include "ferrum_parse.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail, g_pass;

#define CHECK(cond) do { \
	if (cond) g_pass++; \
	else { g_fail++; fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); } \
} while (0)

static ferrum_parse_status_t P(const char *s, ferrum_cmd_t *c)
{
	return ferrum_parse_line(s, strlen(s), c);
}

static void expect_status(const char *s, ferrum_parse_status_t want)
{
	ferrum_cmd_t c;
	ferrum_parse_status_t got = P(s, &c);
	if (got != want) fprintf(stderr, "  line \"%s\": status %d, want %d\n", s, got, want);
	CHECK(got == want);
	if (want != FERRUM_PARSE_OK) CHECK(c.kind == FERRUM_CMD_NONE);
}

static void test_syntax(void)
{
	expect_status("", FERRUM_PARSE_EMPTY);
	expect_status("  \t ", FERRUM_PARSE_EMPTY);
	expect_status("hello", FERRUM_PARSE_JUNK);
	expect_status("km.move", FERRUM_PARSE_JUNK);          // no '('
	expect_status("km.move(1, 2", FERRUM_PARSE_JUNK);     // no ')'
	expect_status("km.(1)", FERRUM_PARSE_JUNK);           // empty name
	expect_status("KM.move(1,2)", FERRUM_PARSE_JUNK);     // case-sensitive
	expect_status("km.nope()", FERRUM_PARSE_UNKNOWN);
	expect_status("km.leftx(1)", FERRUM_PARSE_UNKNOWN);   // exact names, no prefix match
	expect_status("km.move (1,2)", FERRUM_PARSE_UNKNOWN); // space is part of the name
	expect_status("km.version()", FERRUM_PARSE_OK);
	expect_status("km.version(junk)", FERRUM_PARSE_OK);   // args ignored
	expect_status("  km.version()  trailing", FERRUM_PARSE_OK);
	expect_status("km.move(1,2,3,4,5,6,7,8,9)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.init(1,2,3,4,5,6,7,8,9)", FERRUM_PARSE_OK);
}

static void test_move(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.move(10, -20)", &c) == FERRUM_PARSE_OK);
	CHECK(c.kind == FERRUM_CMD_MOVE && c.u.move.x == 10 && c.u.move.y == -20);
	CHECK(P("m(+3,4)", &c) == FERRUM_PARSE_OK && c.u.move.x == 3 && c.u.move.y == 4);
	CHECK(P("km.move( 100000 , -2147483648 )", &c) == FERRUM_PARSE_OK);
	CHECK(c.u.move.x == 100000 && c.u.move.y == INT32_MIN);   // raw, unclamped
	expect_status("km.move(1)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.move(1, x)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.move(1, 2147483648)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.move(1 2, 3)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.move(-, 3)", FERRUM_PARSE_BAD_ARGS);
	expect_status("m (1,2)", FERRUM_PARSE_JUNK);
}

static void test_buttons(void)
{
	static const struct { const char *n; uint8_t mask; } b[] = {
		{"left", 1}, {"right", 2}, {"middle", 4}, {"side1", 8}, {"side2", 16},
	};
	char line[32];
	ferrum_cmd_t c;
	for (size_t i = 0; i < 5; i++) {
		snprintf(line, sizeof line, "km.%s(1)", b[i].n);
		CHECK(P(line, &c) == FERRUM_PARSE_OK);
		CHECK(c.kind == FERRUM_CMD_BUTTON && !c.query && c.u.button.mask == b[i].mask && c.u.button.state == 1);
		CHECK(strcmp(ferrum_cmd_name(&c), b[i].n) == 0);
		snprintf(line, sizeof line, "km.%s()", b[i].n);
		CHECK(P(line, &c) == FERRUM_PARSE_OK && c.query && c.u.button.mask == b[i].mask);
		snprintf(line, sizeof line, "km.%s(2)", b[i].n);
		expect_status(line, FERRUM_PARSE_BAD_ARGS);
	}
	CHECK(P("km.click(4)", &c) == FERRUM_PARSE_OK && c.u.click.button == 4);
	expect_status("km.click(5)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.click(-1)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.click()", FERRUM_PARSE_BAD_ARGS);
	CHECK(P("km.wheel(-300)", &c) == FERRUM_PARSE_OK && c.u.wheel.amount == -300);
}

static void test_catch(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.catch_xy(50)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.dur_ms == 50 && !c.u.catch_xy.has_flag);
	CHECK(P("km.catch_xy(5000, true)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.dur_ms == 1000);
	CHECK(c.u.catch_xy.has_flag && c.u.catch_xy.flag);
	CHECK(P("km.catch_xy(-5, false)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.dur_ms == 0 && !c.u.catch_xy.flag);
	expect_status("km.catch_xy(5, yes)", FERRUM_PARSE_BAD_ARGS);
	CHECK(P("km.catch_xy(5, TRUE)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.flag);
	CHECK(P("km.catch_xy(5, FaLsE)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.has_flag && !c.u.catch_xy.flag);
	expect_status("km.catch_xy(5, truee)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.catch_xy()", FERRUM_PARSE_BAD_ARGS);
}

static void test_keyboard(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.down(4)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_KB_DOWN && c.u.key.key == 4);
	CHECK(P("km.up(255)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_KB_UP);
	CHECK(P("km.press(0)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_KB_PRESS);
	CHECK(P("km.isdown(7)", &c) == FERRUM_PARSE_OK && c.query && c.u.key.key == 7);
	expect_status("km.down(256)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.down(-1)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.down()", FERRUM_PARSE_BAD_ARGS);

	CHECK(P("km.multidown(4, 5, 6)", &c) == FERRUM_PARSE_OK);
	CHECK(c.kind == FERRUM_CMD_KB_MULTIDOWN && c.u.multi.count == 3 && c.u.multi.keys[2] == 6);
	CHECK(P("km.multipress(1,2,3,4,5,6)", &c) == FERRUM_PARSE_OK && c.u.multi.count == 6);
	expect_status("km.multiup(1,2,3,4,5,6,7)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.multiup()", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.multiup(1,,2)", FERRUM_PARSE_BAD_ARGS);

	CHECK(P("km.mask(4)", &c) == FERRUM_PARSE_OK && c.query && c.u.mask.key == 4);
	CHECK(P("km.mask(4, 2)", &c) == FERRUM_PARSE_OK && !c.query && c.u.mask.mode == 2);
	expect_status("km.mask(4, 256)", FERRUM_PARSE_BAD_ARGS);
}

static void test_misc(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.init()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_INIT);
	CHECK(P("km.buttons(1)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_CB_BUTTONS && c.u.cb.enable == 1);
	CHECK(P("km.axes()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_CB_AXES && c.query);
	CHECK(P("km.keys(0)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_CB_KEYS && !c.query);
	CHECK(P("km.baud(4000000)", &c) == FERRUM_PARSE_OK && c.u.baud.baud == 4000000);
	expect_status("km.baud(0)", FERRUM_PARSE_BAD_ARGS);
	CHECK(P("km.human(9)", &c) == FERRUM_PARSE_OK && c.u.human.level == 3);
	CHECK(P("km.human(-1)", &c) == FERRUM_PARSE_OK && c.u.human.level == 0);
	CHECK(P("km.lock_ms2(1)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_LOCK);
	CHECK(c.u.lock.which == FERRUM_LOCK_MS2 && c.u.lock.state == 1);
	CHECK(strcmp(ferrum_cmd_name(&c), "lock_ms2") == 0);
	CHECK(P("km.lock_my()", &c) == FERRUM_PARSE_OK && c.query && c.u.lock.which == FERRUM_LOCK_MY);
}

static int feed_str(ferrum_line_t *lb, const char *s, uint32_t *now, uint32_t step,
                    char lines[][FERRUM_LINE_MAX], int max)
{
	int n = 0;
	for (; *s; s++) {
		const char *l; uint8_t len;
		*now += step;
		if (ferrum_line_feed(lb, (uint8_t)*s, *now, &l, &len) && n < max) {
			CHECK(strlen(l) == len);
			memcpy(lines[n++], l, (size_t)len + 1);
		}
	}
	return n;
}

static void test_line(void)
{
	ferrum_line_t lb;
	char lines[4][FERRUM_LINE_MAX];
	uint32_t now = 0;
	ferrum_line_reset(&lb);
	lb.last_ms = 0;

	CHECK(feed_str(&lb, "km.init()\r\n\n\rm(1,2)\n", &now, 1, lines, 4) == 2);
	CHECK(strcmp(lines[0], "km.init()") == 0 && strcmp(lines[1], "m(1,2)") == 0);

	// Idle gap drops the partial line.
	CHECK(feed_str(&lb, "garb", &now, 1, lines, 4) == 0);
	now += FERRUM_IDLE_GAP_MS + 1;
	CHECK(feed_str(&lb, "km.init()\n", &now, 0, lines, 4) == 1);
	CHECK(strcmp(lines[0], "km.init()") == 0);

	// Exactly at the gap is still the same line.
	CHECK(feed_str(&lb, "km.in", &now, 1, lines, 4) == 0);
	now += FERRUM_IDLE_GAP_MS - 1;
	CHECK(feed_str(&lb, "it()\n", &now, 1, lines, 4) == 1 && strcmp(lines[0], "km.init()") == 0);

	// ferrum_line_tick drops a stale partial line without a new byte.
	CHECK(feed_str(&lb, "km.in", &now, 1, lines, 4) == 0);
	ferrum_line_tick(&lb, now + FERRUM_IDLE_GAP_MS);
	CHECK(lb.pos == 5);
	ferrum_line_tick(&lb, now + FERRUM_IDLE_GAP_MS + 1);
	CHECK(lb.pos == 0);
	now += FERRUM_IDLE_GAP_MS + 1;

	// Timer wraparound.
	now = 0xFFFFFFF0u;
	CHECK(feed_str(&lb, "km.init()\n", &now, 2, lines, 4) == 1);

	// Overflow: the whole long line is dropped, the next one parses.
	char big[FERRUM_LINE_MAX + 20];
	memset(big, 'a', sizeof big - 2);
	big[sizeof big - 2] = '\n';
	big[sizeof big - 1] = '\0';
	CHECK(feed_str(&lb, big, &now, 0, lines, 4) == 0);
	CHECK(feed_str(&lb, "km.init()\n", &now, 0, lines, 4) == 1);

	// A max-length line (127 chars) is accepted.
	char maxl[FERRUM_LINE_MAX + 1];
	memset(maxl, ' ', FERRUM_LINE_MAX - 1);
	maxl[FERRUM_LINE_MAX - 1] = '\n';
	maxl[FERRUM_LINE_MAX] = '\0';
	CHECK(feed_str(&lb, maxl, &now, 0, lines, 4) == 1 && strlen(lines[0]) == FERRUM_LINE_MAX - 1);
}

static void test_format(void)
{
	char b[FERRUM_FMT_MAX];
	size_t n;
#define EQ(expr, lit) do { n = (expr); CHECK(n == sizeof(lit) - 1 && memcmp(b, lit, n) == 0); } while (0)
	EQ(ferrum_fmt_version(b), "kmbox: Ferrum\r\n");
	EQ(ferrum_fmt_bool(b, true), "1\r\n");
	EQ(ferrum_fmt_bool(b, false), "0\r\n");
	EQ(ferrum_fmt_pair(b, -12, 0), "(-12, 0)\r\n");
	EQ(ferrum_fmt_pair(b, INT32_MIN, INT32_MAX), "(-2147483648, 2147483647)\r\n");
	EQ(ferrum_fmt_axes_cb(b, 2, -3, -1), "Axes(2, -3, -1)\r\n");
	EQ(ferrum_fmt_axes_cb(b, INT32_MIN, INT32_MIN, INT32_MIN), "Axes(-2147483648, -2147483648, -2147483648)\r\n");
	EQ(ferrum_fmt_buttons_cb(b, 0x05), "km.\x05\r\n");
	const uint8_t keys[6] = {9, 0, 4, 0, 255, 7};
	EQ(ferrum_fmt_keys_cb(b, keys), "Keys(4, 7, 9, 255)\r\n");
	const uint8_t none[6] = {0};
	EQ(ferrum_fmt_keys_cb(b, none), "Keys()\r\n");
	const uint8_t full[6] = {255, 255, 255, 255, 255, 255};
	EQ(ferrum_fmt_keys_cb(b, full), "Keys(255, 255, 255, 255, 255, 255)\r\n");
#undef EQ
}

// Random bytes through the full pipeline: must never crash (ASan/UBSan) and
// every OK command must round-trip its kind to a name.
static void test_fuzz(void)
{
	static const char *seeds[] = {
		"km.move(12, -7)\n", "m(1,2)\r\n", "km.left(1)\n", "km.side2()\n",
		"km.click(3)\n", "km.wheel(-2)\n", "km.catch_xy(40, true)\n",
		"km.multidown(4, 5, 6)\n", "km.mask(4, 1)\n", "km.isdown(9)\n",
		"km.lock_mx(1)\n", "km.human(2)\n", "km.baud(115200)\n", "km.keys()\n",
	};
	static const char alphabet[] = "km.()0123456789-+, \t\r\n";
	ferrum_line_t lb;
	ferrum_line_reset(&lb);
	srand(12345);
	uint32_t now = 0;
	unsigned ok = 0, rejected = 0;
	for (int i = 0; i < 200000; i++) {
		char s[64];
		const char *seed = seeds[rand() % (int)(sizeof seeds / sizeof seeds[0])];
		size_t n = strlen(seed);
		memcpy(s, seed, n + 1);
		int muts = rand() % 3;   // 0 mutations keeps a valid command
		for (int m = 0; m < muts; m++) {
			size_t at = (size_t)rand() % (n - 1);  // never touch the terminator
			s[at] = (rand() & 3) ? alphabet[rand() % (int)(sizeof alphabet - 1)] : (char)rand();
		}
		for (size_t k = 0; k < n; k++) {
		uint8_t byte = (uint8_t)s[k];
		const char *l; uint8_t len;
		now += (uint32_t)(rand() % 3);
		if (ferrum_line_feed(&lb, byte, now, &l, &len)) {
			ferrum_cmd_t c;
			if (ferrum_parse_line(l, len, &c) == FERRUM_PARSE_OK) {
				ok++;
				if (!ferrum_cmd_name(&c)) { g_fail++; fprintf(stderr, "no name for kind %d\n", c.kind); }
			} else {
				rejected++;
			}
		}
		}
	}
	CHECK(ok > 50000 && rejected > 10000);
}

int main(void)
{
	test_syntax();
	test_move();
	test_buttons();
	test_catch();
	test_keyboard();
	test_misc();
	test_line();
	test_format();
	test_fuzz();
	printf("ferrum_parse: %d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
