/*
 * mitsubishi_ac.c
 *
 * Mitsubishi Electric 144-bit AC protocol ("MITSUBISHI_AC"): wall-mounted
 * units, remote KM09E and others.
 *
 * Written from the format documented by IRremoteESP8266 (crankyoldgit,
 * src/ir_Mitsubishi.h, LGPL-2.1); no code is copied from it.
 *
 * 38 kHz. Header 3400 us mark, 1750 us space. Bits LSB first: 450 us mark,
 * then 1300 us space = 1, 420 us = 0. Each frame ends with a 440 us mark and
 * is sent twice with a 15.5 ms gap. One good frame is enough.
 *
 * 18 bytes:
 *   0-4   23 CB 26 01 00
 *   5     bit 5 power
 *   6     bits 3-5 mode: heat 1, dry 2, cool 3, auto 4, fan 7
 *   7     bits 0-3 degC - 16; bit 4 +0.5 degC
 *   8     bits 0-3 mode value; bits 4-7 wide vane: 1-5 left to right, 6 wide, 8 auto
 *   9     bits 0-2 fan 1-4, 5 quiet; bits 3-5 vane: 0 auto, 1-5 top to bottom,
 *         7 swing; bit 7 fan auto
 *   10-13 clock and timers
 *   14-16 extras; byte 15 bit 5 = i-SAVE (10 degC heat, temp bits say 16)
 *   17    sum of bytes 0-16
 */
#ifdef AC_PROTO_HOST_TEST
#include <string.h>
#else
#include "tl_common.h"
#endif
#include "ac_proto.h"

#if AC_PROTO_MITSUBISHI_AC

#define LEN		18

static const ac_pd_timing_t tm = {
	.hdr_mark = 3400, .hdr_space = 1750,
	.bit_mark = 450, .one_space = 1300, .zero_space = 420
};

static const uint8_t fixed[5] = { 0x23, 0xCB, 0x26, 0x01, 0x00 };

static int valid(const uint8_t *raw) {
	uint8_t sum = 0;
	if(memcmp(raw, fixed, sizeof(fixed)))
		return 0;
	for(int i = 0; i < LEN - 1; i++)
		sum += raw[i];
	return sum == raw[LEN - 1];
}

static int decode(const uint16_t *t, int n, uint8_t *raw) {
	for(int i = 0; i + 2 < n; i++) {
		if(!ac_match(t[i], 1, tm.hdr_mark) || !ac_match(t[i + 1], 0, tm.hdr_space))
			continue;
		if(ac_pd_read_lsb(t, n, i + 2, &tm, raw, LEN) > 0 && valid(raw))
			return LEN;
	}
	return 0;
}

static int parse(const uint8_t *raw, int len, ac_state_t *st) {
	uint8_t m, f, v, w;
	if(len != LEN || !valid(raw))
		return 0;
	st->power = (raw[5] >> 5) & 1;
	m = (raw[6] >> 3) & 7;
	switch(m) {
	case 1: st->mode = AC_MODE_HEAT; break;
	case 2: st->mode = AC_MODE_DRY; break;
	case 3: st->mode = AC_MODE_COOL; break;
	case 7: st->mode = AC_MODE_FAN; break;
	default: st->mode = AC_MODE_AUTO; break;
	}
	st->setpoint = (int16_t)(((raw[7] & 0x0F) + 16) * 100 + ((raw[7] & 0x10) ? 50 : 0));
	st->flags = 0;
	if(raw[15] & 0x20) {
		st->flags |= AC_FLAG_ISAVE;
		st->setpoint = 1000;
	}
	f = raw[9] & 7;
	if(raw[9] & 0x80)
		st->fan = AC_FAN_AUTO;
	else if(f == 5)
		st->fan = AC_FAN_QUIET;
	else
		st->fan = f;
	v = (raw[9] >> 3) & 7;
	st->vane = (v == 7) ? AC_VANE_SWING : v;
	w = raw[8] >> 4;
	if(w >= 1 && w <= 5)
		st->wide_vane = w;
	else if(w == 6)
		st->wide_vane = AC_WVANE_WIDE;
	else
		st->wide_vane = AC_WVANE_AUTO;
	return 1;
}

const ac_proto_t ac_proto_mitsubishi_ac = {
	.id = AC_PROTO_ID_MITSUBISHI_AC,
	.name = "MITSUBISHI_AC",
	.decode = decode,
	.parse = parse
};

#endif
