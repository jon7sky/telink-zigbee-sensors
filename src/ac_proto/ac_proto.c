/*
 * ac_proto.c
 *
 * Registry of the built-in AC protocols, and helpers they share.
 */
#ifdef AC_PROTO_HOST_TEST
#include <stddef.h>
#else
#include "tl_common.h"
#endif
#include "ac_proto.h"

#if AC_PROTO_MITSUBISHI_AC /* || AC_PROTO_<NEXT> ... */

static const ac_proto_t *const protos[] = {
#if AC_PROTO_MITSUBISHI_AC
	&ac_proto_mitsubishi_ac,
#endif
};

#define N_PROTOS	((int)(sizeof(protos) / sizeof(protos[0])))

const ac_proto_t *ac_proto_find(uint16_t id) {
	for(int i = 0; i < N_PROTOS; i++)
		if(protos[i]->id == id)
			return protos[i];
	return NULL;
}

const ac_proto_t *ac_proto_decode_any(const uint16_t *t, int n, uint8_t *raw, int *len) {
	for(int i = 0; i < N_PROTOS; i++) {
		int l = protos[i]->decode(t, n, raw);
		if(l) {
			*len = l;
			return protos[i];
		}
	}
	return NULL;
}

/* +-25 %, plus 100 us for the receiver: it stretches marks and shortens
 * spaces by up to about 35 us (measured on the ZG-IR01, 2026-11-14) */
int ac_match(uint16_t t, int mark, uint32_t us) {
	uint32_t v = AC_T_US(t);
	uint32_t tol = us / 4 + 100;
	if(((t & AC_T_MARK) != 0) != (mark != 0))
		return 0;
	return v + tol >= us && v <= us + tol;
}

int ac_pd_read_lsb(const uint16_t *t, int n, int i, const ac_pd_timing_t *tm, uint8_t *out, int nbytes) {
	for(int b = 0; b < nbytes * 8; b++) {
		uint16_t sp;
		if(i >= n || !ac_match(t[i], 1, tm->bit_mark))
			return -1;
		if(i + 1 >= n)
			return -1;
		sp = t[i + 1];
		if(ac_match(sp, 0, tm->one_space))
			out[b >> 3] |= (uint8_t)(1 << (b & 7));
		else if(ac_match(sp, 0, tm->zero_space))
			out[b >> 3] &= (uint8_t)~(1 << (b & 7));
		else
			return -1;
		i += 2;
	}
	return i;
}

static int put(uint16_t *t, int n, int max, int mark, uint32_t us) {
	if(n >= max)
		return -1;
	t[n] = (uint16_t)((us / 4) | (mark ? AC_T_MARK : 0));
	return n + 1;
}

int ac_pd_write_lsb(uint16_t *t, int max, const ac_pd_timing_t *tm, const uint8_t *raw, int nbytes,
		uint16_t footer_mark, uint16_t gap, int repeats) {
	int n = 0;
	for(int r = 0; r < repeats; r++) {
		n = put(t, n, max, 1, tm->hdr_mark);
		if(n > 0) n = put(t, n, max, 0, tm->hdr_space);
		for(int b = 0; n > 0 && b < nbytes * 8; b++) {
			n = put(t, n, max, 1, tm->bit_mark);
			if(n > 0) n = put(t, n, max, 0, ((raw[b >> 3] >> (b & 7)) & 1) ? tm->one_space : tm->zero_space);
		}
		if(n > 0) n = put(t, n, max, 1, footer_mark);
		if(n > 0 && r + 1 < repeats) n = put(t, n, max, 0, gap);
		if(n < 0)
			return 0;
	}
	return n;
}

#endif
