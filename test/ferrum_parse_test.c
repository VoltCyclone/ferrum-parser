// Host tests for ferrum_parse. Build: make test
// Cases marked "spec:" quote examples from https://docs.xferrum.dev/print.html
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

static bool fmt_is(size_t n, const char *buf, const char *want)
{
	bool ok = n == strlen(want) && memcmp(buf, want, n) == 0;
	if (!ok) fprintf(stderr, "  got \"%.*s\", want \"%s\"\n", (int)n, buf, want);
	return ok;
}

static void test_syntax(void)
{
	expect_status("", FERRUM_PARSE_EMPTY);
	expect_status("  \t ", FERRUM_PARSE_EMPTY);
	expect_status("hello", FERRUM_PARSE_JUNK);
	expect_status("km.left", FERRUM_PARSE_JUNK);             // spec: missing parentheses
	expect_status("km.move(1, 2", FERRUM_PARSE_JUNK);        // unbalanced
	expect_status("km.move(1, 2))", FERRUM_PARSE_JUNK);
	expect_status("km.move([1, 2)]", FERRUM_PARSE_JUNK);     // improperly nested
	expect_status("km.version() trailing", FERRUM_PARSE_JUNK); // spec: text after ')'
	expect_status("km.version()x", FERRUM_PARSE_JUNK);
	expect_status("(1)", FERRUM_PARSE_JUNK);                 // no name
	expect_status("KM.move(1,2)", FERRUM_PARSE_JUNK);        // not km.* => not accepted
	expect_status("foo.bar()", FERRUM_PARSE_JUNK);
	expect_status("km.nope()", FERRUM_PARSE_UNKNOWN);        // spec: accepted and ignored
	expect_status("device.serial()", FERRUM_PARSE_UNKNOWN);
	expect_status("km.leftx(1)", FERRUM_PARSE_UNKNOWN);
	expect_status("km.version()", FERRUM_PARSE_OK);
	expect_status("km.version(junk)", FERRUM_PARSE_OK);      // args ignored
	expect_status("  km.version()  ", FERRUM_PARSE_OK);
	expect_status("km.move(1,2,3)", FERRUM_PARSE_BAD_ARGS);

	// spec "Ignored Characters": these are identical.
	ferrum_cmd_t c;
	CHECK(P("km . move ( 1 , 2 )", &c) == FERRUM_PARSE_OK && c.u.move.x == 1 && c.u.move.y == 2);
	CHECK(P("km.move(1,2)", &c) == FERRUM_PARSE_OK && c.u.move.x == 1 && c.u.move.y == 2);
	CHECK(P("km.down('a')", &c) == FERRUM_PARSE_OK && c.u.key.key == 4);
	CHECK(P("km.down(\"a\")", &c) == FERRUM_PARSE_OK && c.u.key.key == 4);
	CHECK(P("km.down(a)", &c) == FERRUM_PARSE_OK && c.u.key.key == 4);
	CHECK(P("km.move(1, 2,)", &c) == FERRUM_PARSE_OK);       // Python trailing comma
	CHECK(P("\x80km.move(1,2)\xff", &c) == FERRUM_PARSE_OK);   // non-ASCII bytes removed

	size_t n;
	char out[64];
	const char *raw = "km . move ( -5 , +5 ) # x";
	n = ferrum_normalize(raw, strlen(raw), out);
	CHECK(fmt_is(n, out, "km.move(-5,+5)x"));   // letters are kept
}

static void test_multi_line(void)
{
	ferrum_parser_t ps;
	ferrum_cmd_t c;
	ferrum_parse_status_t st;
	const char *l = "km.left(); km.right()";             // spec "Multiple Commands per Line"
	CHECK(ferrum_parse_begin(&ps, l, strlen(l)) == FERRUM_PARSE_OK && ps.count == 2);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_OK && c.u.button.mask == FERRUM_BTN_LEFT && c.query);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_OK && c.u.button.mask == FERRUM_BTN_RIGHT && c.query);
	CHECK(!ferrum_parse_next(&ps, &c, &st));
	ferrum_parse_rewind(&ps);
	CHECK(ferrum_parse_next(&ps, &c, &st) && c.u.button.mask == FERRUM_BTN_LEFT);

	l = "km.left(1);;km.nope();km.move(1);";
	CHECK(ferrum_parse_begin(&ps, l, strlen(l)) == FERRUM_PARSE_OK && ps.count == 3);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_BUTTON);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_UNKNOWN && c.kind == FERRUM_CMD_NONE);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_BAD_ARGS);
	CHECK(!ferrum_parse_next(&ps, &c, &st));

	// One invalid command discards the whole line.
	l = "km.left(1); km.left";
	CHECK(ferrum_parse_begin(&ps, l, strlen(l)) == FERRUM_PARSE_JUNK);
	CHECK(ferrum_parse_begin(&ps, ";;", 2) == FERRUM_PARSE_EMPTY);
	expect_status("km.left(1);km.right(1)", FERRUM_PARSE_MULTI);
}

static void test_move(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.move(10, -20)", &c) == FERRUM_PARSE_OK);
	CHECK(c.kind == FERRUM_CMD_MOVE && c.u.move.x == 10 && c.u.move.y == -20);
	CHECK(P("m(5, 10)", &c) == FERRUM_PARSE_OK && c.u.move.x == 5 && c.u.move.y == 10);
	CHECK(P("m (+3,4)", &c) == FERRUM_PARSE_OK && c.u.move.x == 3);   // spacing ignored
	CHECK(P("km.move( 100000 , -2147483648 )", &c) == FERRUM_PARSE_OK);
	CHECK(c.u.move.x == 100000 && c.u.move.y == INT32_MIN);
	expect_status("km.move(1)", FERRUM_PARSE_BAD_ARGS);       // spec: both always included
	expect_status("km.move(1, x)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.move(1, 2147483648)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.move(-, 3)", FERRUM_PARSE_BAD_ARGS);
	CHECK(P("km.wheel(-1)", &c) == FERRUM_PARSE_OK && c.u.wheel.amount == -1);
	expect_status("km.wheel()", FERRUM_PARSE_BAD_ARGS);
}

static void test_buttons(void)
{
	static const struct { const char *n; uint8_t mask; } b[] = {
		{"left", 1}, {"right", 2}, {"middle", 4}, {"side1", 8}, {"side2", 16},
	};
	char line[48];
	ferrum_cmd_t c;
	for (size_t i = 0; i < 5; i++) {
		snprintf(line, sizeof line, "km.%s(1)", b[i].n);
		CHECK(P(line, &c) == FERRUM_PARSE_OK);
		CHECK(c.kind == FERRUM_CMD_BUTTON && !c.query && c.u.button.mask == b[i].mask && c.u.button.state == 1);
		CHECK(strcmp(ferrum_cmd_name(&c) + 3, b[i].n) == 0);
		CHECK(!ferrum_cmd_has_result(&c));
		snprintf(line, sizeof line, "km.%s()", b[i].n);
		CHECK(P(line, &c) == FERRUM_PARSE_OK && c.query && c.u.button.mask == b[i].mask);
		CHECK(ferrum_cmd_has_result(&c));
		snprintf(line, sizeof line, "km.%s(2)", b[i].n);
		expect_status(line, FERRUM_PARSE_BAD_ARGS);
	}
	CHECK(P("km.click(4)", &c) == FERRUM_PARSE_OK && c.u.click.button == 4);
	expect_status("km.click(5)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.click()", FERRUM_PARSE_BAD_ARGS);
}

static void test_locks(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.lock_ml(1)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_LOCK);
	CHECK(c.u.lock.which == FERRUM_LOCK_ML && c.u.lock.dir == FERRUM_DIR_BOTH && c.u.lock.state == 1);
	CHECK(P("km.lock_ms2()", &c) == FERRUM_PARSE_OK && c.query && c.u.lock.which == FERRUM_LOCK_MS2);
	CHECK(P("km.lock_mw(1)", &c) == FERRUM_PARSE_OK && c.u.lock.which == FERRUM_LOCK_MW);
	CHECK(P("km.lock_my-(1)", &c) == FERRUM_PARSE_OK && c.u.lock.which == FERRUM_LOCK_MY && c.u.lock.dir == FERRUM_DIR_NEG);
	CHECK(strcmp(ferrum_cmd_name(&c), "km.lock_my-") == 0);
	CHECK(P("km.lock_mx+()", &c) == FERRUM_PARSE_OK && c.query && c.u.lock.dir == FERRUM_DIR_POS);
	CHECK(strcmp(ferrum_cmd_name(&c), "km.lock_mx+") == 0);
	expect_status("km.lock_ml+(1)", FERRUM_PARSE_UNKNOWN);    // buttons have no direction
	expect_status("km.lock_mx(2)", FERRUM_PARSE_BAD_ARGS);
}

static void test_scale(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.scale_mx(0.5)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_SCALE);
	CHECK(c.u.scale.axis == FERRUM_AXIS_X && c.u.scale.dir == FERRUM_DIR_BOTH && c.u.scale.value == 500000);
	CHECK(P("km.scale_my-(0.25)", &c) == FERRUM_PARSE_OK && c.u.scale.dir == FERRUM_DIR_NEG && c.u.scale.value == 250000);
	CHECK(P("km.scale_my+()", &c) == FERRUM_PARSE_OK && c.query && c.u.scale.dir == FERRUM_DIR_POS);
	CHECK(P("km.scale_mw(1)", &c) == FERRUM_PARSE_OK && c.u.scale.value == FERRUM_DEC_ONE);
	CHECK(P("km.scale_mw(16)", &c) == FERRUM_PARSE_OK && c.u.scale.value == FERRUM_SCALE_MAX);
	CHECK(P("km.scale_mw(.125)", &c) == FERRUM_PARSE_OK && c.u.scale.value == 125000);
	CHECK(P("km.scale_mw(0)", &c) == FERRUM_PARSE_OK && c.u.scale.value == 0);
	// spec: any argument that is not a number from 0 to 16 is ignored
	expect_status("km.scale_mx(16.5)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.scale_mx(-1)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.scale_mx(abc)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.scale_mx(1.2.3)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.scale_mx(.)", FERRUM_PARSE_BAD_ARGS);

	char buf[FERRUM_FMT_MAX];
	CHECK(fmt_is(ferrum_fmt_decimal(buf, 250000), buf, "0.25\r\n"));
	CHECK(fmt_is(ferrum_fmt_decimal(buf, FERRUM_DEC_ONE), buf, "1.0\r\n"));
	CHECK(fmt_is(ferrum_fmt_decimal(buf, 16 * FERRUM_DEC_ONE), buf, "16.0\r\n"));
	CHECK(fmt_is(ferrum_fmt_decimal(buf, 100000), buf, "0.1\r\n"));
	CHECK(fmt_is(ferrum_fmt_decimal(buf, 0), buf, "0.0\r\n"));
	CHECK(fmt_is(ferrum_fmt_scale_pair(buf, FERRUM_DEC_ONE, 250000), buf, "(1.0, 0.25)\r\n"));
}

static void test_catch(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.catch_xy(1000)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.dur_ms == 1000 && !c.u.catch_xy.include_sw);
	CHECK(P("km.catch_xy(10, true)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.dur_ms == 10 && c.u.catch_xy.include_sw);
	CHECK(P("km.catch_xy(10, TRUE)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.include_sw);
	CHECK(P("km.catch_xy(10, False)", &c) == FERRUM_PARSE_OK && !c.u.catch_xy.include_sw);
	CHECK(P("km.catch_xy()", &c) == FERRUM_PARSE_OK && c.u.catch_xy.dur_ms == 1000);  // spec default
	CHECK(P("km.catch_xy(5000)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.dur_ms == 1000); // clamped
	CHECK(P("km.catch_xy(-5)", &c) == FERRUM_PARSE_OK && c.u.catch_xy.dur_ms == 0);
	CHECK(ferrum_cmd_has_result(&c));
	expect_status("km.catch_xy(10, yes)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.catch_xy(10, true, 1)", FERRUM_PARSE_BAD_ARGS);
}

static void test_keyboard(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.down(4)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_KB_DOWN && c.u.key.key == 4);
	CHECK(P("km.down(space)", &c) == FERRUM_PARSE_OK && c.u.key.key == 44);   // spec example
	CHECK(P("km.down('SPACE')", &c) == FERRUM_PARSE_OK && c.u.key.key == 44);
	CHECK(P("km.up(shift-l)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_KB_UP && c.u.key.key == 225);
	CHECK(P("km.press(gui-r)", &c) == FERRUM_PARSE_OK && c.u.key.key == 231);
	CHECK(P("km.press(-)", &c) == FERRUM_PARSE_OK && c.u.key.key == 45);
	CHECK(P("km.press(.)", &c) == FERRUM_PARSE_OK && c.u.key.key == 55);
	CHECK(P("km.press(F12)", &c) == FERRUM_PARSE_OK && c.u.key.key == 69);
	CHECK(P("km.press(1)", &c) == FERRUM_PARSE_OK && c.u.key.key == 1);       // numbers win
	CHECK(P("km.down(255)", &c) == FERRUM_PARSE_OK && c.u.key.key == 255);
	expect_status("km.down(256)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.down(nokey)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.down()", FERRUM_PARSE_BAD_ARGS);

	// spec "Get Key State": no key or an unknown key returns 0.
	CHECK(P("km.isdown(4)", &c) == FERRUM_PARSE_OK && c.query && c.u.key.valid && c.u.key.key == 4);
	CHECK(P("km.isdown()", &c) == FERRUM_PARSE_OK && !c.u.key.valid);
	CHECK(P("km.isdown(nokey)", &c) == FERRUM_PARSE_OK && !c.u.key.valid);
	CHECK(ferrum_cmd_has_result(&c));

	// spec: multi variants take "as many arguments as the caller desires".
	CHECK(P("km.multidown(4, 5, 6)", &c) == FERRUM_PARSE_OK && c.u.multi.count == 3);
	CHECK(P("km.multipress(225, h, i, 7, 8, 9, 10, 11, 12)", &c) == FERRUM_PARSE_OK && c.u.multi.count == 9);
	CHECK(c.u.multi.keys[1] == 11 && c.u.multi.keys[8] == 12);
	CHECK(P("km.multiup(30, 31, 32)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_KB_MULTIUP);
	expect_status("km.multidown()", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.multidown(4, 999)", FERRUM_PARSE_BAD_ARGS);

	CHECK(P("km.mask(26, 1)", &c) == FERRUM_PARSE_OK && !c.query && c.u.mask.key == 26 && c.u.mask.state == 1);
	CHECK(P("km.mask(space)", &c) == FERRUM_PARSE_OK && c.query && c.u.mask.key == 44);
	expect_status("km.mask(26, 2)", FERRUM_PARSE_BAD_ARGS);   // spec: 0 or 1
	CHECK(P("km.init()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_INIT);
}

static void test_misc(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.echo(0)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_ECHO && c.u.cb.enable == 0 && !c.query);
	CHECK(P("km.echo()", &c) == FERRUM_PARSE_OK && c.query);
	CHECK(P("km.has_mouse()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_HAS_DEVICE && c.u.has.dev == FERRUM_DEV_MOUSE);
	CHECK(P("km.has_controller(1)", &c) == FERRUM_PARSE_OK && c.u.has.dev == FERRUM_DEV_CONTROLLER); // args ignored
	CHECK(P("device.VID()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_DEVICE_ID && !c.u.device_id.pid);
	CHECK(P("device.PID()", &c) == FERRUM_PARSE_OK && c.u.device_id.pid);
	expect_status("device.VID(1)", FERRUM_PARSE_BAD_ARGS);    // spec: no response
	CHECK(P("km.axis(1)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_CB_AXES); // alias
	CHECK(P("km.buttons()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_CB_BUTTONS && c.query);
	CHECK(P("km.keys(1)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_CB_KEYS && c.u.cb.enable);
	CHECK(P("km.controller_axes(1)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_CB_CTRL_AXES);
	CHECK(P("km.controller_buttons()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_CB_CTRL_BUTTONS && c.query);
	CHECK(P("km.baud(115200)", &c) == FERRUM_PARSE_OK && c.u.baud.baud == 115200);
	expect_status("km.baud()", FERRUM_PARSE_BAD_ARGS);         // spec: no read feature
	CHECK(P("km.human(9)", &c) == FERRUM_PARSE_OK && c.u.human.level == 3);
	CHECK(P("ferrum.version()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_FERRUM_VERSION);
	CHECK(P("ferrum.output(1)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_OUTPUT && c.u.cb.enable);
	expect_status("ferrum.output(5)", FERRUM_PARSE_BAD_ARGS);
	expect_status("ferrum.nope()", FERRUM_PARSE_JUNK);
}

static void test_tweaks_serial(void)
{
	ferrum_cmd_t c;
	CHECK(P("ferrum.move_multiplier()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_TWEAK && c.query);
	CHECK(c.u.tweak.which == FERRUM_TWEAK_MOVE_MULTIPLIER);
	CHECK(P("ferrum.move_multiplier(0.5)", &c) == FERRUM_PARSE_OK && c.u.tweak.value == 500000);
	expect_status("ferrum.move_multiplier(1.5)", FERRUM_PARSE_BAD_ARGS);
	CHECK(P("ferrum.mouse_rendering(1)", &c) == FERRUM_PARSE_OK && c.u.tweak.which == FERRUM_TWEAK_MOUSE_RENDERING && c.u.tweak.value == 1);
	CHECK(P("ferrum.no_baseline_frame()", &c) == FERRUM_PARSE_OK && c.query && c.u.tweak.which == FERRUM_TWEAK_NO_BASELINE_FRAME);
	CHECK(P("ferrum.no_button_release(0)", &c) == FERRUM_PARSE_OK && c.u.tweak.which == FERRUM_TWEAK_NO_BUTTON_RELEASE);
	CHECK(P("ferrum.settings_locked()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_SETTINGS_LOCKED);
	expect_status("ferrum.settings_locked(1)", FERRUM_PARSE_BAD_ARGS);

	CHECK(P("ferrum.serial_mouse()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_SERIAL);
	CHECK(c.query && c.u.serial.op == FERRUM_SERIAL_QUERY && c.u.serial.dev == FERRUM_DEV_MOUSE);
	const char *l = "ferrum.serial_keyboard(\"KB 0042\")";
	CHECK(P(l, &c) == FERRUM_PARSE_OK && c.u.serial.op == FERRUM_SERIAL_SET && c.u.serial.dev == FERRUM_DEV_KEYBOARD);
	CHECK(c.u.serial.len == 7 && memcmp(c.u.serial.str, "KB 0042", 7) == 0);
	// spec: everything between the first and last quote, any character.
	l = "ferrum.serial_mouse(\"AB \"12\"/3;)\" )";
	CHECK(P(l, &c) == FERRUM_PARSE_OK && c.u.serial.op == FERRUM_SERIAL_SET);
	CHECK(c.u.serial.len == 11 && memcmp(c.u.serial.str, "AB \"12\"/3;)", 11) == 0);
	expect_status("ferrum.serial_mouse(\"\")", FERRUM_PARSE_BAD_ARGS);
	expect_status("ferrum.serial_mouse(ABC)", FERRUM_PARSE_BAD_ARGS);       // not quoted
	char longs[200];
	snprintf(longs, sizeof longs, "ferrum.serial_mouse(\"%0127d\")", 0);
	expect_status(longs, FERRUM_PARSE_BAD_ARGS);                           // > 126
	// spec: must be on its own line.
	ferrum_parser_t ps;
	ferrum_parse_status_t st;
	l = "km.left(1); ferrum.serial_mouse(\"X\")";
	CHECK(ferrum_parse_begin(&ps, l, strlen(l)) == FERRUM_PARSE_OK && ps.count == 2);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_OK);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_BAD_ARGS);
	CHECK(P("ferrum.serial_keyboard_reset()", &c) == FERRUM_PARSE_OK && c.u.serial.op == FERRUM_SERIAL_RESET);
	CHECK(strcmp(ferrum_cmd_name(&c), "ferrum.serial_keyboard_reset") == 0);
	CHECK(!ferrum_cmd_has_result(&c));

	char buf[FERRUM_FMT_MAX];
	CHECK(fmt_is(ferrum_fmt_serial(buf, "3A1F09C2", 8), buf, "\"3A1F09C2\"\r\n"));
	CHECK(fmt_is(ferrum_fmt_device_id(buf, false, 0x046d), buf, "VID=046d\r\n"));
	CHECK(fmt_is(ferrum_fmt_device_id(buf, true, 0xc53f), buf, "PID=c53f\r\n"));
	CHECK(fmt_is(ferrum_fmt_ferrum_version(buf), buf, "v2.0.5\r\n"));
	CHECK(fmt_is(ferrum_fmt_version_legacy(buf), buf, "kmbox: 2.0.0 Aug 31 2020 21:49:51\r\n"));
}

static void test_controller(void)
{
	ferrum_cmd_t c;
	CHECK(P("km.controller()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_CONTROLLER && c.query);
	CHECK(P("km.controller(ry=32767)", &c) == FERRUM_PARSE_OK && !c.query);
	CHECK(c.u.controller.axis_set == (1u << FERRUM_CAXIS_RY) && c.u.controller.axis[FERRUM_CAXIS_RY] == 32767);
	CHECK(c.u.controller.hold_ms == FERRUM_HOLD_DEFAULT);
	CHECK(P("km.controller(a=1, hold=100)", &c) == FERRUM_PARSE_OK);
	CHECK(c.u.controller.btn_set == FERRUM_CBTN_A && c.u.controller.btn_value == FERRUM_CBTN_A && c.u.controller.hold_ms == 100);
	ferrum_cmd_t c2;
	CHECK(P("km.controller(hold=100, CROSS=1)", &c2) == FERRUM_PARSE_OK);
	CHECK(memcmp(&c.u.controller, &c2.u.controller, sizeof c.u.controller) == 0);
	CHECK(P("km.controller(lx=-16000, rt=65535, rb=1, x=0)", &c) == FERRUM_PARSE_OK);
	CHECK(c.u.controller.axis[FERRUM_CAXIS_LX] == -16000 && c.u.controller.axis[FERRUM_CAXIS_RT] == 65535);
	CHECK(c.u.controller.btn_set == (FERRUM_CBTN_RB | FERRUM_CBTN_X) && c.u.controller.btn_value == FERRUM_CBTN_RB);
	CHECK(P("km.controller(a=None)", &c) == FERRUM_PARSE_OK && c.u.controller.btn_clear == FERRUM_CBTN_A && c.u.controller.btn_set == 0);
	CHECK(P("km.controller(l2=10, options=1, ps=1)", &c) == FERRUM_PARSE_OK);
	CHECK(c.u.controller.axis[FERRUM_CAXIS_LT] == 10 && c.u.controller.btn_value == (FERRUM_CBTN_MENU | FERRUM_CBTN_HOME));
	// spec: unknown name, out of range, or missing '=' ignores the whole command
	expect_status("km.controller(zz=1)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.controller(lt=-1)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.controller(lx=40000)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.controller(a=2)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.controller(a)", FERRUM_PARSE_BAD_ARGS);
	expect_status("km.controller(hold=256)", FERRUM_PARSE_BAD_ARGS);

	char buf[FERRUM_FMT_MAX];
	int32_t axes[FERRUM_CAXIS__COUNT] = {0, 32768, 32767, 0, 0, 0};
	CHECK(fmt_is(ferrum_fmt_ctrl_axes_cb(buf, axes), buf, "ControllerAxes(0, 32768, 32767, 0, 0, 0)\r\n>>> "));
	CHECK(fmt_is(ferrum_fmt_ctrl_buttons_cb(buf, 1088), buf, "ControllerButtons(1088)\r\n>>> "));
	int32_t zero[FERRUM_CAXIS__COUNT] = {0};
	CHECK(fmt_is(ferrum_fmt_controller(buf, 0, zero), buf, "(0, 0, 0, 0, 0, 0, 0)\r\n"));
}

static void test_proxy(void)
{
	ferrum_cmd_t c;
	CHECK(P("mouse_proxy.start(80)", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_PROXY_START && c.u.proxy_start.window == 80);
	expect_status("mouse_proxy.start(2)", FERRUM_PARSE_BAD_ARGS);
	expect_status("mouse_proxy.start(241)", FERRUM_PARSE_BAD_ARGS);
	expect_status("mouse_proxy.start()", FERRUM_PARSE_BAD_ARGS);
	CHECK(P("mouse_proxy.fetch()", &c) == FERRUM_PARSE_OK && ferrum_cmd_has_result(&c));
	CHECK(P("mouse_proxy.stop()", &c) == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_PROXY_STOP);

	ferrum_parser_t ps;
	ferrum_parse_status_t st;
	const char *l = "mouse_proxy.modify([(-1, -2, 0, 0), (0, -1, 0, 0), (40000, 0, 300, 255)])";
	CHECK(ferrum_parse_begin(&ps, l, strlen(l)) == FERRUM_PARSE_OK);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_OK && c.kind == FERRUM_CMD_PROXY_MODIFY);
	CHECK(c.u.proxy_modify.count == 3);
	ferrum_frame_iter_t it;
	ferrum_frame_t f;
	ferrum_frames_begin(&it, &c);
	CHECK(ferrum_frames_next(&it, &f) && f.x == -1 && f.y == -2 && f.scroll == 0 && f.buttons == 0);
	CHECK(ferrum_frames_next(&it, &f) && f.x == 0 && f.y == -1);
	CHECK(ferrum_frames_next(&it, &f) && f.x == 32767 && f.scroll == 127 && f.buttons == 0x1F); // clamped
	CHECK(!ferrum_frames_next(&it, &f));

	l = "mouse_proxy.modify([])";
	CHECK(ferrum_parse_begin(&ps, l, strlen(l)) == FERRUM_PARSE_OK);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_OK && c.u.proxy_modify.count == 0);
	expect_status("mouse_proxy.modify([(1,2,3)])", FERRUM_PARSE_BAD_ARGS);
	expect_status("mouse_proxy.modify((1,2,3,4))", FERRUM_PARSE_BAD_ARGS);
	expect_status("mouse_proxy.modify([(1,2,3,4)(1,2,3,4)])", FERRUM_PARSE_BAD_ARGS);
	expect_status("mouse_proxy.modify([(1,2,3,x)])", FERRUM_PARSE_BAD_ARGS);

	char buf[FERRUM_FMT_MAX];
	size_t n = ferrum_fmt_fetch_begin(buf);
	n += ferrum_fmt_fetch_frame(buf + n, true, 1, 2, 0, 0);
	n += ferrum_fmt_fetch_frame(buf + n, false, 0, 1, 0, 0);
	n += ferrum_fmt_fetch_end(buf + n);
	CHECK(fmt_is(n, buf, "[ (1, 2, 0, 0), (0, 1, 0, 0) ]\r\n"));
	n = ferrum_fmt_fetch_begin(buf);
	n += ferrum_fmt_fetch_end(buf + n);
	CHECK(fmt_is(n, buf, "[  ]\r\n"));                         // spec: empty list
	n = ferrum_fmt_output_begin(buf, 0);
	n += ferrum_fmt_output_frame(buf + n, true, 8016, 1, -2, 0, 0);
	n += ferrum_fmt_output_frame(buf + n, false, 8018, 0, 0, 0, 1);
	n += ferrum_fmt_output_end(buf + n);
	CHECK(fmt_is(n, buf, "MouseOutput(0, [(8016, 1, -2, 0, 0), (8018, 0, 0, 0, 1)])\r\n>>> "));
}

// A full 240-slot modify needs a large line buffer (make test builds both).
static void test_proxy_full_window(void)
{
#if FERRUM_LINE_MAX >= 8192
	static char line[FERRUM_LINE_MAX];
	size_t n = (size_t)snprintf(line, sizeof line, "mouse_proxy.modify([");
	for (int i = 0; i < 240; i++)
		n += (size_t)snprintf(line + n, sizeof line - n, "%s(%d, %d, %d, %d)", i ? ", " : "",
		                      -32768 + i, 32767 - i, i % 3 - 1, i & 31);
	n += (size_t)snprintf(line + n, sizeof line - n, "])");
	static ferrum_parser_t ps;
	ferrum_cmd_t c;
	ferrum_parse_status_t st;
	CHECK(ferrum_parse_begin(&ps, line, n) == FERRUM_PARSE_OK);
	CHECK(ferrum_parse_next(&ps, &c, &st) && st == FERRUM_PARSE_OK && c.u.proxy_modify.count == 240);
	ferrum_frame_iter_t it;
	ferrum_frame_t f;
	int i = 0;
	bool ok = true;
	ferrum_frames_begin(&it, &c);
	while (ferrum_frames_next(&it, &f)) {
		ok &= f.x == -32768 + i && f.y == 32767 - i && f.scroll == i % 3 - 1 && f.buttons == (i & 31);
		i++;
	}
	CHECK(ok && i == 240);
#endif
}

static void test_line(void)
{
	ferrum_line_t lb;
	ferrum_line_reset(&lb);
	const char *l;
	uint16_t len;
	const char *in = "km.left()\r\n";
	bool got = false;
	for (size_t i = 0; in[i]; i++)
		if (ferrum_line_feed(&lb, (uint8_t)in[i], 0, &l, &len)) { got = true; CHECK(len == 9); }
	CHECK(got);
	// \r alone terminates too; \r\n doesn't produce an extra empty line.
	CHECK(!ferrum_line_feed(&lb, 'x', 0, &l, &len));
	CHECK(ferrum_line_feed(&lb, '\r', 0, &l, &len) && len == 1);
	CHECK(!ferrum_line_feed(&lb, '\n', 0, &l, &len));
	// Idle gap drops a partial line.
	CHECK(!ferrum_line_feed(&lb, 'g', 100, &l, &len));
	CHECK(!ferrum_line_feed(&lb, 'k', 200, &l, &len));
	CHECK(ferrum_line_feed(&lb, '\n', 200, &l, &len) && len == 1 && l[0] == 'k');
	// Overflow drops the whole line.
	for (int i = 0; i < FERRUM_LINE_MAX + 5; i++) ferrum_line_feed(&lb, 'a', 300, &l, &len);
	CHECK(!ferrum_line_feed(&lb, '\n', 300, &l, &len));
	ferrum_line_feed(&lb, 'z', 300, &l, &len);
	ferrum_line_tick(&lb, 400);
	CHECK(!ferrum_line_feed(&lb, '\n', 400, &l, &len));
}

static void test_format(void)
{
	char buf[FERRUM_FMT_MAX];
	CHECK(fmt_is(ferrum_fmt_version(buf), buf, "kmbox: Ferrum\r\n"));
	CHECK(fmt_is(ferrum_fmt_bool(buf, true), buf, "1\r\n"));
	CHECK(fmt_is(ferrum_fmt_pair(buf, -3, 10), buf, "(-3, 10)\r\n"));
	// spec: callbacks always end with the input prompt.
	size_t n = ferrum_fmt_buttons_cb(buf, 9);
	CHECK(n == 10 && memcmp(buf, "km.\x09\r\n>>> ", 10) == 0);
	n = ferrum_fmt_buttons_cb(buf, 0);
	CHECK(n == 10 && buf[3] == '\0');
	CHECK(fmt_is(ferrum_fmt_axes_cb(buf, 7, 0, 0), buf, "Axes(7, 0, 0)\r\n>>> "));
	uint8_t k1[6] = {0, 225, 6, 42, 0, 0};
	CHECK(fmt_is(ferrum_fmt_keys_cb(buf, k1), buf, "Keys(6, 42, 225)\r\n>>> "));
	uint8_t k0[6] = {0};
	CHECK(fmt_is(ferrum_fmt_keys_cb(buf, k0), buf, "Keys()\r\n>>> "));
	CHECK(fmt_is(ferrum_format_int(INT32_MIN, buf), buf, "-2147483648"));
}

static void test_names(void)
{
	// Every table entry round-trips through its own name.
	static const char *lines[] = {
		"km.version()", "km.move(1,2)", "km.left(1)", "km.click(0)", "km.wheel(1)",
		"km.lock_mw-(1)", "km.scale_my+(1)", "km.catch_xy()", "km.down(4)", "km.up(4)",
		"km.press(4)", "km.multidown(4)", "km.multiup(4)", "km.multipress(4)", "km.isdown(4)",
		"km.mask(4)", "km.init()", "km.buttons()", "km.axes()", "km.keys()",
		"km.controller_axes()", "km.controller_buttons()", "km.echo()", "km.has_keyboard()",
		"device.PID()", "km.controller()", "km.baud(9600)", "km.human(1)", "ferrum.version()",
		"ferrum.output()", "ferrum.no_button_release()", "ferrum.settings_locked()",
		"ferrum.serial_controller()", "ferrum.serial_mouse_reset()", "mouse_proxy.start(3)",
		"mouse_proxy.fetch()", "mouse_proxy.stop()",
	};
	for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
		ferrum_cmd_t c;
		CHECK(P(lines[i], &c) == FERRUM_PARSE_OK);
		const char *name = ferrum_cmd_name(&c);
		size_t nl = name ? strlen(name) : 0;
		bool ok = name && strncmp(lines[i], name, nl) == 0 && lines[i][nl] == '(';
		if (!ok) fprintf(stderr, "  name for \"%s\" is \"%s\"\n", lines[i], name ? name : "(null)");
		CHECK(ok);
	}
}

static void test_fuzz(void)
{
	static const char *seeds[] = {
		"km.move(12, -7)\n", "m(1,2)\r\n", "km.left(1)\n", "km.side2()\n",
		"km.click(3)\n", "km.wheel(-2)\n", "km.catch_xy(40, true)\n",
		"km.multidown(4, b, 6)\n", "km.mask(space, 1)\n", "km.isdown(9)\n",
		"km.lock_mx+(1)\n", "km.human(2)\n", "km.baud(115200)\n", "km.keys()\n",
		"km.scale_mw-(0.5)\n", "km.controller(a=1, lx=-5, hold=30)\n",
		"km.left(); km.right(1)\n", "ferrum.serial_mouse(\"AB 1\")\n",
		"mouse_proxy.modify([(1, 2, 0, 0), (0, 1, 0, 1)])\n", "ferrum.move_multiplier(0.25)\n",
	};
	static const char alphabet[] = "km.()[];=0123456789-+,\" \t\r\nabxyz";
	ferrum_line_t lb;
	ferrum_line_reset(&lb);
	static ferrum_parser_t ps;
	srand(12345);
	uint32_t now = 0;
	unsigned ok = 0, rejected = 0;
	for (int i = 0; i < 200000; i++) {
		char s[96];
		const char *seed = seeds[rand() % (int)(sizeof seeds / sizeof seeds[0])];
		size_t n = strlen(seed);
		memcpy(s, seed, n + 1);
		int muts = rand() % 3;   // 0 mutations keeps a valid command
		for (int m = 0; m < muts; m++) {
			size_t at = (size_t)rand() % (n - 1);  // never touch the terminator
			s[at] = (rand() & 3) ? alphabet[rand() % (int)(sizeof alphabet - 1)] : (char)rand();
		}
		for (size_t k = 0; k < n; k++) {
			const char *l;
			uint16_t len;
			now += (uint32_t)(rand() % 3);
			if (!ferrum_line_feed(&lb, (uint8_t)s[k], now, &l, &len)) continue;
			if (ferrum_parse_begin(&ps, l, len) != FERRUM_PARSE_OK) { rejected++; continue; }
			ferrum_cmd_t c;
			ferrum_parse_status_t st;
			while (ferrum_parse_next(&ps, &c, &st)) {
				if (st != FERRUM_PARSE_OK) { rejected++; continue; }
				ok++;
				if (!ferrum_cmd_name(&c)) { g_fail++; fprintf(stderr, "no name for kind %d\n", c.kind); }
				if (c.kind == FERRUM_CMD_PROXY_MODIFY) {
					ferrum_frame_iter_t it;
					ferrum_frame_t f;
					uint16_t cnt = 0;
					ferrum_frames_begin(&it, &c);
					while (ferrum_frames_next(&it, &f)) cnt++;
					if (cnt != c.u.proxy_modify.count) { g_fail++; fprintf(stderr, "frame count %u != %u\n", cnt, c.u.proxy_modify.count); }
				}
				if (c.kind == FERRUM_CMD_SERIAL && c.u.serial.op == FERRUM_SERIAL_SET &&
				    (c.u.serial.len == 0 || c.u.serial.str < l || c.u.serial.str + c.u.serial.len > l + len)) {
					g_fail++;
					fprintf(stderr, "serial out of bounds\n");
				}
			}
		}
	}
	CHECK(ok > 50000 && rejected > 10000);
}

int main(void)
{
	test_syntax();
	test_multi_line();
	test_move();
	test_buttons();
	test_locks();
	test_scale();
	test_catch();
	test_keyboard();
	test_misc();
	test_tweaks_serial();
	test_controller();
	test_proxy();
	test_proxy_full_window();
	test_line();
	test_format();
	test_names();
	test_fuzz();
	printf("ferrum_parse: %d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
