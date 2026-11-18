/*
 * ac_proto.h
 *
 * Air conditioner IR protocols behind one interface, so the thermostat code
 * never knows a brand. Each protocol is one module (ac_proto/<name>.c) that
 * fills in an ac_proto_t, compiled only when its AC_PROTO_<NAME> flag is set.
 *
 * Plain C99 with <stdint.h> only: the modules build unchanged on a PC for the
 * tests in ac_proto/test/.
 *
 * Adding a brand: see docs/ac-protocols.md.
 */
#ifndef _AC_PROTO_H_
#define _AC_PROTO_H_

#include <stdint.h>

/* Protocol IDs: fixed forever once released, never reused (saved in NV, chosen by the driver) */
#define AC_PROTO_NONE				0
#define AC_PROTO_ID_MITSUBISHI_AC	1	// Mitsubishi Electric 144-bit, wall units (remote KM09E)
#define AC_PROTO_ID_MITSUBISHI136	2	// Mitsubishi Electric 136-bit, ducted (remote PAR-FL32MA), reserved

/* Timings: 4 us units, bit 15 set = mark (carrier present), clear = space */
#define AC_T_MARK					0x8000
#define AC_T_UNITS(t)				((t) & 0x7FFF)
#define AC_T_US(t)					((uint32_t)AC_T_UNITS(t) * 4)

/* Protocol-neutral state */
enum {
	AC_MODE_AUTO = 0,
	AC_MODE_COOL,
	AC_MODE_HEAT,
	AC_MODE_DRY,
	AC_MODE_FAN
};

#define AC_FAN_AUTO					0		// 1..N = speeds
#define AC_FAN_QUIET				0x0F
#define AC_VANE_AUTO				0		// 1..N = positions, top to bottom
#define AC_VANE_SWING				0x0F
#define AC_WVANE_AUTO				0		// 1..N = positions, left to right
#define AC_WVANE_WIDE				0x0E	// spread out
#define AC_WVANE_SWING				0x0F

#define AC_FLAG_ISAVE				0x01	// Mitsubishi i-SAVE (10 degC heat)

typedef struct {
	uint8_t power;		// 1 = on
	uint8_t mode;		// AC_MODE_*
	int16_t setpoint;	// 0.01 degC
	uint8_t fan;		// AC_FAN_*
	uint8_t vane;		// AC_VANE_*
	uint8_t wide_vane;	// AC_WVANE_*
	uint8_t flags;		// AC_FLAG_*
} ac_state_t;

#define AC_RAW_MAX					32		// bytes of one frame

typedef struct {
	uint16_t id;		// AC_PROTO_ID_*
	const char *name;
	/* Find one valid frame in a capture. Returns its length in bytes, 0 if none. */
	int (*decode)(const uint16_t *t, int n, uint8_t *raw);
	/* Frame bytes to state. Returns 0 if the bytes are not a valid frame. */
	int (*parse)(const uint8_t *raw, int len, ac_state_t *st);
	/* State to frame bytes, values clamped to what the protocol can express.
	 * Returns the length in bytes. NULL: receive only. */
	int (*encode)(const ac_state_t *st, uint8_t *raw);
	/* Frame bytes to the timings to send (frame repeats included). Returns the count. */
	int (*timings)(const uint8_t *raw, int len, uint16_t *t, int max);
} ac_proto_t;

const ac_proto_t *ac_proto_find(uint16_t id);
/* Try every built-in protocol. Returns the protocol found, or 0. */
const ac_proto_t *ac_proto_decode_any(const uint16_t *t, int n, uint8_t *raw, int *len);

/* Shared helpers for pulse-distance protocols (a mark, then a short or long space per bit) */
typedef struct {
	uint16_t hdr_mark, hdr_space;		// us
	uint16_t bit_mark;
	uint16_t one_space, zero_space;
} ac_pd_timing_t;

/* 1 if timing t is a mark (or a space) within tolerance of us */
int ac_match(uint16_t t, int mark, uint32_t us);
/* Read nbytes LSB first from index i (the first bit mark). Returns the index after the
 * last bit's space, or -1. The last space may be missing or long (end of the frame). */
int ac_pd_read_lsb(const uint16_t *t, int n, int i, const ac_pd_timing_t *tm, uint8_t *out, int nbytes);
/* Build 'repeats' copies of a frame: header, bits LSB first, a footer mark, and a gap
 * between copies (none after the last). Returns the count, or 0 if it doesn't fit. */
int ac_pd_write_lsb(uint16_t *t, int max, const ac_pd_timing_t *tm, const uint8_t *raw, int nbytes,
		uint16_t footer_mark, uint16_t gap, int repeats);

#if AC_PROTO_MITSUBISHI_AC
extern const ac_proto_t ac_proto_mitsubishi_ac;
#endif

#endif // _AC_PROTO_H_
