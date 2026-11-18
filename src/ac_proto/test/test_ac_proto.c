/*
 * Host tests for the AC protocol modules. Build and run with run.sh (needs a
 * PC C compiler, e.g. gcc in WSL).
 *
 * Frames are built here from bytes using the documented timings, then fed
 * through the decoders with timing errors like a real receiver's.
 */
#include <stdio.h>
#include <string.h>
#include "../ac_proto.h"

static int fails;
#define CHECK(c, ...) do { if(!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while(0)

/* Build a pulse-distance capture, LSB first, frame repeated 'reps' times.
 * stretch_us is added to marks and taken from spaces (receiver bias). */
static int build(uint16_t *t, const ac_pd_timing_t *tm, uint16_t footer_mark, uint16_t gap,
		const uint8_t *raw, int len, int reps, int stretch_us, int pct) {
	int n = 0;
#define PUT(mark, us) do { int v = (int)(us) * (100 + pct) / 100 + ((mark) ? stretch_us : -stretch_us); \
	t[n++] = (uint16_t)((v / 4) | ((mark) ? AC_T_MARK : 0)); } while(0)
	for(int r = 0; r < reps; r++) {
		PUT(1, tm->hdr_mark);
		PUT(0, tm->hdr_space);
		for(int b = 0; b < len * 8; b++) {
			PUT(1, tm->bit_mark);
			PUT(0, (raw[b >> 3] >> (b & 7)) & 1 ? tm->one_space : tm->zero_space);
		}
		PUT(1, footer_mark);
		if(r + 1 < reps)
			PUT(0, gap);
	}
#undef PUT
	return n;
}

static void fix_sum(uint8_t *raw, int len) {
	uint8_t s = 0;
	for(int i = 0; i < len - 1; i++)
		s += raw[i];
	raw[len - 1] = s;
}

static void test_mitsubishi_ac(void) {
	static const ac_pd_timing_t tm = { 3400, 1750, 450, 1300, 420 };
	uint16_t t[1200];
	uint8_t raw[AC_RAW_MAX];
	ac_state_t st;
	int n, len;
	const ac_proto_t *p;
	/* heat 21.5 degC, fan 3, vane middle, wide vane auto, power on */
	uint8_t f[18] = { 0x23, 0xCB, 0x26, 0x01, 0x00, 0x20, 0x08, 0x15, 0x80, 0x1B,
					  0, 0, 0, 0, 0, 0, 0, 0 };
	fix_sum(f, 18);

	n = build(t, &tm, 440, 15500, f, 18, 2, 35, 0);
	CHECK(n == 583, "a doubled frame is %d timings, a learned KM09E press was 583", n);
	p = ac_proto_decode_any(t, n, raw, &len);
	CHECK(p && p->id == AC_PROTO_ID_MITSUBISHI_AC && len == 18 && !memcmp(raw, f, 18), "decode");
	CHECK(p && p->parse(raw, len, &st), "parse");
	CHECK(st.power == 1 && st.mode == AC_MODE_HEAT && st.setpoint == 2150, "state %d %d %d", st.power, st.mode, st.setpoint);
	CHECK(st.fan == 3 && st.vane == 3 && st.wide_vane == AC_WVANE_AUTO, "fan/vanes %d %d %d", st.fan, st.vane, st.wide_vane);

	/* timing errors */
	n = build(t, &tm, 440, 15500, f, 18, 1, 35, 20);
	CHECK(ac_proto_decode_any(t, n, raw, &len) != NULL, "+20%% decodes");
	n = build(t, &tm, 440, 15500, f, 18, 1, 35, -20);
	CHECK(ac_proto_decode_any(t, n, raw, &len) != NULL, "-20%% decodes");

	/* the first frame damaged: the second one still decodes */
	n = build(t, &tm, 440, 15500, f, 18, 2, 0, 0);
	t[40] = (uint16_t)(5000 / 4);
	CHECK(ac_proto_decode_any(t, n, raw, &len) != NULL, "second copy");

	/* a flipped bit fails the checksum */
	f[9] ^= 0x01;
	n = build(t, &tm, 440, 15500, f, 18, 1, 0, 0);
	CHECK(ac_proto_decode_any(t, n, raw, &len) == NULL, "flipped bit rejected");
	f[9] ^= 0x01;

	/* fan auto, quiet; i-SAVE */
	f[9] = 0x80; fix_sum(f, 18);
	CHECK(p->parse(f, 18, &st) && st.fan == AC_FAN_AUTO, "fan auto");
	f[9] = 0x05; fix_sum(f, 18);
	CHECK(p->parse(f, 18, &st) && st.fan == AC_FAN_QUIET, "fan quiet");
	f[7] = 0x00; f[15] = 0x20; fix_sum(f, 18);
	CHECK(p->parse(f, 18, &st) && st.setpoint == 1000 && (st.flags & AC_FLAG_ISAVE), "i-SAVE 10 degC");

	/* an NEC code is not a Mitsubishi frame */
	n = 0;
	t[n++] = AC_T_MARK | (9000 / 4); t[n++] = 4500 / 4;
	for(int i = 0; i < 32; i++) { t[n++] = AC_T_MARK | (560 / 4); t[n++] = (i & 1 ? 1690 : 560) / 4; }
	CHECK(ac_proto_decode_any(t, n, raw, &len) == NULL, "NEC rejected");
}

/* Encode -> timings -> decode -> parse gives the same state back */
static void test_mitsubishi_ac_encode(void) {
	const ac_proto_t *p = ac_proto_find(AC_PROTO_ID_MITSUBISHI_AC);
	static const ac_state_t states[] = {
		{ 1, AC_MODE_HEAT, 2150, AC_FAN_AUTO,  AC_VANE_AUTO,  3,             0 },
		{ 1, AC_MODE_COOL, 1600, 1,            1,             1,             0 },
		{ 1, AC_MODE_COOL, 3100, 4,            5,             5,             0 },
		{ 1, AC_MODE_DRY,  2400, 2,            3,             AC_WVANE_WIDE, 0 },
		{ 1, AC_MODE_AUTO, 2250, 3,            AC_VANE_AUTO,  AC_WVANE_AUTO, 0 },
		{ 1, AC_MODE_FAN,  2000, AC_FAN_QUIET, AC_VANE_SWING, 2,             0 },
		{ 1, AC_MODE_HEAT, 1000, AC_FAN_AUTO,  AC_VANE_AUTO,  3,             AC_FLAG_ISAVE },
		{ 0, AC_MODE_HEAT, 2300, AC_FAN_AUTO,  AC_VANE_AUTO,  3,             0 },
	};
	uint8_t raw[AC_RAW_MAX], raw2[AC_RAW_MAX];
	uint16_t t[1200];
	ac_state_t st;
	CHECK(p && p->encode && p->timings, "encoder present");
	if(!p || !p->encode)
		return;
	for(unsigned i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
		int len = p->encode(&states[i], raw), len2 = 0;
		int n = p->timings(raw, len, t, 1200);
		const ac_proto_t *q;
		CHECK(n == 583, "state %u: %d timings", i, n);
		q = ac_proto_decode_any(t, n, raw2, &len2);
		CHECK(q == p && len2 == len && !memcmp(raw, raw2, len), "state %u: decodes to the same bytes", i);
		CHECK(p->parse(raw2, len2, &st), "state %u: parses", i);
		CHECK(st.power == states[i].power && st.mode == states[i].mode && st.fan == states[i].fan
				&& st.vane == states[i].vane && st.wide_vane == states[i].wide_vane
				&& st.flags == states[i].flags, "state %u: same settings", i);
		CHECK(st.setpoint == states[i].setpoint, "state %u: setpoint %d, expected %d", i, st.setpoint, states[i].setpoint);
	}
	/* out of range: clamped, not wrapped */
	{
		ac_state_t s = { 1, AC_MODE_COOL, 4000, 9, 9, 9, 0 };
		int len = p->encode(&s, raw);
		CHECK(p->parse(raw, len, &st) && st.setpoint == 3100 && st.fan == AC_FAN_AUTO, "clamped");
	}
}

int main(void) {
	test_mitsubishi_ac();
	test_mitsubishi_ac_encode();
	printf(fails ? "%d FAILED\n" : "all passed\n", fails);
	return fails != 0;
}
