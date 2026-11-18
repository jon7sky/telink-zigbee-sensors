/*
 * ac_thermostat.c
 *
 * Air conditioner thermostat over IR. The protocols themselves are in
 * ac_proto/; this file is the Zigbee side and the IR hardware.
 *
 * AC_THERMOSTAT_RX (line powered): the IR receiver stays powered, every capture
 * is tried against the built-in AC protocols, and a frame from the real remote
 * becomes the thermostat's state. The device never sleeps.
 *   Capture: an interrupt on every edge of the receiver output records the time
 *   since the previous edge, without blocking (unlike the learn capture in
 *   ir_blaster.c), so Zigbee keeps running while a code comes in. A code ends
 *   after AC_RX_END_MS of silence.
 *
 * AC_THERMOSTAT_TX (batteries are fine): the hub writes SystemMode, the
 * setpoints, fan and vanes. After AC_TX_DEBOUNCE_MS without another write the
 * state is encoded, sent through the IR LED, saved, and reported back. The
 * device sleeps between polls; it polls fast for a while after each write.
 *
 * AC_SELFTEST (bench only, needs RX and TX): sends a table of states and checks
 * that the receiver, which sees the LED directly, decodes each one back to the
 * same bytes. Results in ac_dbg, read over SWire.
 */
#include "tl_common.h"
#include "zb_api.h"
#include "zcl_include.h"
#include "app_main.h"
#include "app_ui.h"
#include "ac_thermostat.h"
#include "ac_proto/ac_proto.h"

#if USE_AC_THERMOSTAT

#ifndef AC_DEFAULT_PROTOCOL
#define AC_DEFAULT_PROTOCOL		AC_PROTO_ID_MITSUBISHI_AC
#endif

#define AC_T_MAX				1024	// timings per capture or frame: a doubled Mitsubishi frame is 583
#define AC_RX_MIN				16		// shorter captures are noise
#define AC_UNIT_SHIFT			6		// 4 us units: 64 ticks of the 16 MHz system timer
#define AC_RX_END_MS			40		// longer than the 15.5 ms gap between repeated frames
#define AC_TX_DEBOUNCE_MS		1000	// mode and setpoint often arrive as separate writes

/* Polling: fast for a while after a write, slower when idle */
#define AC_POLL_ACTIVE_MS		250
#define AC_POLL_ACTIVE_WINDOW_MS (15 * 1000)
#define AC_POLL_IDLE_DEF		4		// 1 s, in 1/4 s
#define AC_POLL_IDLE_MAX		40		// 10 s

/* Carrier 38 kHz, duty 1/2 */
#define AC_PWM_MAX				(CLOCK_SYS_CLOCK_HZ / 38000)
#define AC_PWM_CMP				(AC_PWM_MAX / 2)

/* SystemMode values (Thermostat cluster) */
#define SYSMODE_OFF				0
#define SYSMODE_AUTO			1
#define SYSMODE_COOL			3
#define SYSMODE_HEAT			4
#define SYSMODE_FAN_ONLY		7
#define SYSMODE_DRY				8

#define SP_ISAVE				1000	// Mitsubishi i-SAVE: heat at 10 degC
#define SP_MIN					1600
#define SP_MAX					3100

/*******************************************************************
 * Attributes
 */
typedef struct {
	s16 occ_cool;			// 0.01 degC
	s16 occ_heat;
	s16 abs_min_heat;
	s16 abs_max_heat;
	s16 abs_min_cool;
	s16 abs_max_cool;
	u8  ctrl_seq;			// 4: cooling and heating
	u8  sys_mode;
} ac_tstat_attr_t;

typedef struct {
	u8  fan;
	u8  vane;
	u8  wide_vane;
	u8  power;
	u8  mode;				// SystemMode value of the unit's mode
	u8  flags;
	u16 protocol;
	u16 frames_ok;
	u16 frames_bad;
	u8  last_frame[1 + AC_RAW_MAX];	// octet string: length, bytes
	u16 frames_sent;
	u8  features;
	u8  poll_idle;			// 1/4 s
} ac_attr_t;

static ac_tstat_attr_t tstat = {
	.occ_cool = 2400, .occ_heat = 2000,
	.abs_min_heat = 1000, .abs_max_heat = SP_MAX,
	.abs_min_cool = SP_MIN, .abs_max_cool = SP_MAX,
	.ctrl_seq = 4, .sys_mode = SYSMODE_OFF
};

static ac_attr_t ac = {
	.wide_vane = 3,			// what a KM09E sends: it has no wide vane control
	.mode = SYSMODE_HEAT,
	.protocol = AC_DEFAULT_PROTOCOL,
	.features = (AC_THERMOSTAT_RX ? 1 : 0) | (AC_THERMOSTAT_TX ? 2 : 0),
	.poll_idle = AC_POLL_IDLE_DEF
};

#define R	ACCESS_CONTROL_READ
#define RR	(ACCESS_CONTROL_READ | ACCESS_CONTROL_REPORTABLE)
#if AC_THERMOSTAT_TX
#define RW	(ACCESS_CONTROL_READ | ACCESS_CONTROL_WRITE | ACCESS_CONTROL_REPORTABLE)
#else
#define RW	RR
#endif

const zclAttrInfo_t ac_thermostat_attrTbl[ZCL_THERMOSTAT_ATTR_NUM] = {
	{ ZCL_ATTRID_HVAC_THERMOSTAT_LOCAL_TEMPERATURE,			ZCL_DATA_TYPE_INT16, RR, (u8*)&g_zcl_temperatureAttrs.measuredValue },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_ABS_MIN_HEAT_SETPOINT_LIMIT,	ZCL_DATA_TYPE_INT16, R,  (u8*)&tstat.abs_min_heat },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_ABS_MAX_HEAT_SETPOINT_LIMIT,	ZCL_DATA_TYPE_INT16, R,  (u8*)&tstat.abs_max_heat },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_ABS_MIN_COOL_SETPOINT_LIMIT,	ZCL_DATA_TYPE_INT16, R,  (u8*)&tstat.abs_min_cool },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_ABS_MAX_COOL_SETPOINT_LIMIT,	ZCL_DATA_TYPE_INT16, R,  (u8*)&tstat.abs_max_cool },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_OCCUPIED_COOLING_SETPOINT,	ZCL_DATA_TYPE_INT16, RW, (u8*)&tstat.occ_cool },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_OCCUPIED_HEATING_SETPOINT,	ZCL_DATA_TYPE_INT16, RW, (u8*)&tstat.occ_heat },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_CTRL_SEQUENCE_OF_OPERATION,	ZCL_DATA_TYPE_ENUM8, R,  (u8*)&tstat.ctrl_seq },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_SYS_MODE,					ZCL_DATA_TYPE_ENUM8, RW, (u8*)&tstat.sys_mode },
	{ ZCL_ATTRID_GLOBAL_CLUSTER_REVISION,					ZCL_DATA_TYPE_UINT16, R, (u8*)&zcl_attr_global_clusterRevision },
};

const zclAttrInfo_t ac_attrTbl[ZCL_AC_ATTR_NUM] = {
	{ ZCL_ATTRID_AC_POLL_IDLE,		ZCL_DATA_TYPE_UINT8,		R | ACCESS_CONTROL_WRITE, (u8*)&ac.poll_idle },
	{ ZCL_ATTRID_AC_FAN,			ZCL_DATA_TYPE_UINT8,		RW, (u8*)&ac.fan },
	{ ZCL_ATTRID_AC_VANE,			ZCL_DATA_TYPE_UINT8,		RW, (u8*)&ac.vane },
	{ ZCL_ATTRID_AC_WIDE_VANE,		ZCL_DATA_TYPE_UINT8,		RW, (u8*)&ac.wide_vane },
	{ ZCL_ATTRID_AC_PROTOCOL,		ZCL_DATA_TYPE_UINT16,		R,  (u8*)&ac.protocol },
	{ ZCL_ATTRID_AC_LAST_FRAME,		ZCL_DATA_TYPE_OCTET_STR,	RR, (u8*)&ac.last_frame },
	{ ZCL_ATTRID_AC_POWER,			ZCL_DATA_TYPE_BOOLEAN,		RR, (u8*)&ac.power },
	{ ZCL_ATTRID_AC_MODE,			ZCL_DATA_TYPE_ENUM8,		RR, (u8*)&ac.mode },
	{ ZCL_ATTRID_AC_FLAGS,			ZCL_DATA_TYPE_BITMAP8,		RR, (u8*)&ac.flags },
	{ ZCL_ATTRID_AC_FRAMES_OK,		ZCL_DATA_TYPE_UINT16,		RR, (u8*)&ac.frames_ok },
	{ ZCL_ATTRID_AC_FRAMES_BAD,		ZCL_DATA_TYPE_UINT16,		RR, (u8*)&ac.frames_bad },
	{ ZCL_ATTRID_AC_FRAMES_SENT,	ZCL_DATA_TYPE_UINT16,		RR, (u8*)&ac.frames_sent },
	{ ZCL_ATTRID_AC_FEATURES,		ZCL_DATA_TYPE_BITMAP8,		R,  (u8*)&ac.features },
	{ ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16,	R,  (u8*)&zcl_attr_global_clusterRevision },
};

static status_t ac_zclCmdHandler(zclIncoming_t *pInMsg);

_CODE_ZCL_ status_t zcl_ac_register(u8 endpoint, u16 manuCode, u8 attrNum, const zclAttrInfo_t attrTbl[], cluster_forAppCb_t cb)
{
	return zcl_registerCluster(endpoint, ZCL_CLUSTER_AC, manuCode, attrNum, attrTbl, ac_zclCmdHandler, cb);
}

/* Debug counters, read over SWire (global so the symbol is easy to find) */
typedef struct {
	u32 captures;			// codes received, any length
	u32 noise;				// shorter than AC_RX_MIN
	u32 overflow;			// longer than AC_T_MAX
	u16 last_n;				// timings in the last capture
	u16 last_proto;			// protocol of the last frame decoded, 0 = none
	u16 first[8];			// first timings of the last capture
	u32 frame_counter;		// NWK outgoing frame counter (not secret; see AC_FRAME_COUNTER_FLOOR)
	u16 counter_raised;		// times the floor was applied
	u16 tx_n;				// timings in the last frame sent
	u16 st_sent;			// self-test: frames sent
	u16 st_pass;			// self-test: decoded back to the same bytes
	u16 st_fail;			// self-test: decoded to other bytes
	u16 st_fail_mask;		// self-test: bit n = table entry n failed at least once
	u16 st_pass_mask;		// self-test: bit n = table entry n passed at least once
	u16 st_nodecode;		// self-test: loopback capture not decoded
	u16 st_last_n;			// self-test: timings in the last loopback capture
} ac_dbg_t;

ac_dbg_t ac_dbg;

/*******************************************************************
 * Reports to the coordinator (no binding needed), one per task call
 */
static const struct { u16 cluster; u16 attr; } rpt[] = {
	{ ZCL_CLUSTER_HAVC_THERMOSTAT, ZCL_ATTRID_HVAC_THERMOSTAT_SYS_MODE },
	{ ZCL_CLUSTER_HAVC_THERMOSTAT, ZCL_ATTRID_HVAC_THERMOSTAT_OCCUPIED_HEATING_SETPOINT },
	{ ZCL_CLUSTER_HAVC_THERMOSTAT, ZCL_ATTRID_HVAC_THERMOSTAT_OCCUPIED_COOLING_SETPOINT },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_FAN },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_VANE },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_WIDE_VANE },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_POWER },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_MODE },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_FLAGS },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_LAST_FRAME },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_FRAMES_OK },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_FRAMES_BAD },
	{ ZCL_CLUSTER_AC, ZCL_ATTRID_AC_FRAMES_SENT },
};

enum {
	RPT_SYS_MODE = 0, RPT_HEAT, RPT_COOL, RPT_FAN, RPT_VANE, RPT_WIDE_VANE,
	RPT_POWER, RPT_MODE, RPT_FLAGS, RPT_LAST_FRAME, RPT_FRAMES_OK, RPT_FRAMES_BAD,
	RPT_FRAMES_SENT,
	RPT_NUM
};

#define RPT_STATE	(BIT(RPT_SYS_MODE) | BIT(RPT_HEAT) | BIT(RPT_COOL) | BIT(RPT_FAN) | BIT(RPT_VANE) \
					| BIT(RPT_WIDE_VANE) | BIT(RPT_POWER) | BIT(RPT_MODE) | BIT(RPT_FLAGS))

static u16 rpt_pending;

static void report_task(void) {
	epInfo_t dst;
	zclAttrInfo_t *a;
	int i;
	if(!rpt_pending)
		return;
	if(!zb_isDeviceJoinedNwk()) {
		rpt_pending = 0;
		return;
	}
	if(tl_stackBusy() || !zb_isTaskDone())	// one at a time, after the previous has gone
		return;
	for(i = 0; i < RPT_NUM; i++)
		if(rpt_pending & BIT(i))
			break;
	rpt_pending &= ~BIT(i);
	a = zcl_findAttribute(SENSOR_DEVICE_ENDPOINT, rpt[i].cluster, rpt[i].attr);
	if(!a)
		return;
	TL_SETSTRUCTCONTENT(dst, 0);
	dst.profileId = HA_PROFILE_ID;
	dst.dstAddrMode = APS_SHORT_DSTADDR_WITHEP;
	dst.dstAddr.shortAddr = 0x0000;
	dst.dstEp = 1;
	zcl_sendReportCmd(SENSOR_DEVICE_ENDPOINT, &dst, TRUE, ZCL_FRAME_SERVER_CLIENT_DIR,
			rpt[i].cluster, a->id, a->type, a->data);
}

/*******************************************************************
 * Polling
 */
static ev_timer_event_t *timerFastPollEvt;

#if AC_THERMOSTAT_TX
static s32 ac_fastPollEndCb(void *arg) {
	timerFastPollEvt = NULL;
	app_pollRateApply();
	return -1;
}
#endif

#if AC_THERMOSTAT_TX
/* Poll quickly for a while: changes tend to come in groups */
static void ac_fast_poll(void) {
	if(timerFastPollEvt)
		TL_ZB_TIMER_CANCEL(&timerFastPollEvt);
	timerFastPollEvt = TL_ZB_TIMER_SCHEDULE(ac_fastPollEndCb, NULL, AC_POLL_ACTIVE_WINDOW_MS);
	app_pollRateApply();
}
#endif

u32 ac_thermostat_poll_rate_ms(void) {
	if(timerFastPollEvt)
		return AC_POLL_ACTIVE_MS;
	return ac.poll_idle * POLL_RATE_QUARTERSECONDS;
}

/*******************************************************************
 * State
 */
typedef struct {
	u16 proto;
	u8  len;
	u8  raw[AC_RAW_MAX];
} ac_saved_t;

static ac_saved_t saved;

static u8 sys_mode_of(u8 mode) {
	switch(mode) {
	case AC_MODE_COOL:	return SYSMODE_COOL;
	case AC_MODE_HEAT:	return SYSMODE_HEAT;
	case AC_MODE_DRY:	return SYSMODE_DRY;
	case AC_MODE_FAN:	return SYSMODE_FAN_ONLY;
	default:			return SYSMODE_AUTO;
	}
}

#define SET(field, val, bit)	do { if((field) != (val)) { (field) = (val); changed |= BIT(bit); } } while(0)

/* Apply a decoded state; returns the reports it needs */
static u16 apply(const ac_state_t *st) {
	u16 changed = 0;
	u8 mode = sys_mode_of(st->mode);
	SET(ac.power, st->power, RPT_POWER);
	SET(ac.mode, mode, RPT_MODE);
	SET(tstat.sys_mode, st->power ? mode : SYSMODE_OFF, RPT_SYS_MODE);
	// The unit has one temperature: it belongs to the mode it was set in
	if(st->mode == AC_MODE_HEAT || st->mode == AC_MODE_AUTO)
		SET(tstat.occ_heat, st->setpoint, RPT_HEAT);
	if(st->mode == AC_MODE_COOL || st->mode == AC_MODE_DRY || st->mode == AC_MODE_AUTO)
		SET(tstat.occ_cool, st->setpoint, RPT_COOL);
	SET(ac.fan, st->fan, RPT_FAN);
	SET(ac.vane, st->vane, RPT_VANE);
	SET(ac.wide_vane, st->wide_vane, RPT_WIDE_VANE);
	SET(ac.flags, st->flags, RPT_FLAGS);
	return changed;
}

/* Keep the last frame so the state survives a restart */
static void save_frame(u16 proto, const u8 *raw, int len) {
	ac.last_frame[0] = (u8)len;
	memcpy(&ac.last_frame[1], raw, len);
	if(saved.proto != proto || saved.len != len || memcmp(saved.raw, raw, len)) {
		saved.proto = proto;
		saved.len = (u8)len;
		memcpy(saved.raw, raw, len);
		nv_flashWriteNew(1, NV_MODULE_APP, NV_ITEM_APP_AC_STATE, sizeof(saved), (u8*)&saved);
	}
}

#if AC_THERMOSTAT_RX || AC_THERMOSTAT_TX
static u16 tbuf[AC_T_MAX];		// capture copy (RX) or frame to send (TX)
#endif

/*******************************************************************
 * Receiver
 */
#if AC_THERMOSTAT_RX

typedef struct {
	volatile u8  active;	// a code is coming in
	volatile u16 n;
	volatile u32 last;		// time of the last edge
	u16 buf[AC_T_MAX];
} ac_rx_t;

static ac_rx_t rx;

/* Every edge of the receiver output. The output is low while the carrier is
 * present, so the time up to a rising edge is a mark. */
_attribute_ram_code_ static void ac_rx_irq(void) {
	u32 now = clock_time();
	u8 high = gpio_read(GPIO_IR_RX) ? 1 : 0;
	u32 d;
	// arm for the opposite edge (from the level now, so a missed edge resyncs)
	if(high)
		BM_SET(reg_gpio_pol(GPIO_IR_RX), GPIO_IR_RX & 0xff);	// next: falling
	else
		BM_CLR(reg_gpio_pol(GPIO_IR_RX), GPIO_IR_RX & 0xff);	// next: rising
	if(!rx.active) {
		if(high)
			return;			// a code starts with a mark (falling edge)
		rx.active = 1;
		rx.n = 0;
		rx.last = now;
		return;
	}
	d = (now - rx.last) >> AC_UNIT_SHIFT;
	rx.last = now;
	if(d > 0x7FFF)
		d = 0x7FFF;
	if(rx.n < AC_T_MAX)
		rx.buf[rx.n++] = (u16)d | (high ? AC_T_MARK : 0);
	else
		ac_dbg.overflow++;
}

static void rx_start(void) {
	gpio_write(GPIO_IR_RX_POWER, 1);
	gpio_set_output_en(GPIO_IR_RX_POWER, 1);
	gpio_set_func(GPIO_IR_RX, AS_GPIO);
	gpio_set_output_en(GPIO_IR_RX, 0);
	gpio_setup_up_down_resistor(GPIO_IR_RX, PM_PIN_PULLUP_1M);
	gpio_set_input_en(GPIO_IR_RX, 1);
	drv_gpio_irq_config(GPIO_IRQ_MODE, GPIO_IR_RX, GPIO_FALLING_EDGE, ac_rx_irq);
	drv_gpio_irq_en(GPIO_IR_RX);
}

static void rx_process(u16 n) {
	const ac_proto_t *p;
	ac_state_t st;
	u8 raw[AC_RAW_MAX];
	int len = 0;
	ac_dbg.captures++;
	ac_dbg.last_n = n;
	memcpy(ac_dbg.first, tbuf, sizeof(ac_dbg.first));
	if(n < AC_RX_MIN) {
		ac_dbg.noise++;
		return;
	}
	p = ac_proto_decode_any(tbuf, n, raw, &len);
	ac_dbg.last_proto = p ? p->id : 0;
	if(!p || p->id != ac.protocol || !p->parse(raw, len, &st)) {
		ac.frames_bad++;
		rpt_pending |= BIT(RPT_FRAMES_BAD);
		return;
	}
	ac.frames_ok++;
	rpt_pending |= apply(&st) | BIT(RPT_LAST_FRAME) | BIT(RPT_FRAMES_OK);
	light_blink_start(1, 100, 100);
	save_frame(p->id, raw, len);
}

/* End of a code: copy it out. The check runs with interrupts off: if an edge came
 * in between reading the clock and reading rx.last, the difference would wrap
 * and end the code in mid-frame. */
static void rx_task(void) {
	u32 r;
	u16 n;
	if(!rx.active)
		return;
	r = drv_disable_irq();
	if(rx.active && (u32)(clock_time() - rx.last) > AC_RX_END_MS * 1000 * 16) {
		n = rx.n;
		memcpy(tbuf, rx.buf, n * sizeof(u16));
		rx.n = 0;
		rx.active = 0;
		drv_restore_irq(r);
		rx_process(n);
	} else {
		drv_restore_irq(r);
	}
}

#endif // AC_THERMOSTAT_RX

/*******************************************************************
 * Sender
 */
#if AC_THERMOSTAT_TX

static ev_timer_event_t *timerSendEvt;
static u8 prev_sys_mode = SYSMODE_OFF;

#if AC_SELFTEST
/* Loopback: the receiver output sampled during the send (interrupts are off) */
static u16 lb_buf[AC_T_MAX];
static u16 lb_n;
static u32 lb_last;
static u8 lb_level;
static u8 lb_started;

static void lb_start(void) {
	lb_n = 0;
	lb_started = 0;
	lb_level = gpio_read(GPIO_IR_RX) ? 1 : 0;
	lb_last = clock_time();
}

/* Same format as the receive interrupt: the time up to a rising edge is a mark */
_attribute_ram_code_ static inline void lb_sample(void) {
	u8 level = gpio_read(GPIO_IR_RX) ? 1 : 0;
	u32 now;
	if(level == lb_level)
		return;
	now = clock_time();
	if(lb_started) {
		if(lb_n < AC_T_MAX)
			lb_buf[lb_n++] = (u16)(((now - lb_last) >> AC_UNIT_SHIFT) & 0x7FFF) | (level ? AC_T_MARK : 0);
	} else if(!level) {
		lb_started = 1;			// the first mark begins
	}
	lb_last = now;
	lb_level = level;
}
#define LB_SAMPLE()	lb_sample()
#else
#define LB_SAMPLE()
#endif

/* Marks and spaces from the timings, on the 38 kHz carrier */
_attribute_ram_code_ static void tx_play(const u16 *t, int n) {
	u32 tt = clock_time();
	for(int i = 0; i < n; i++) {
		if(t[i] & AC_T_MARK)
			pwm_start(PWM0_ID);
		else
			pwm_stop(PWM0_ID);
		tt += (u32)AC_T_UNITS(t[i]) << AC_UNIT_SHIFT;
		while((u32)(clock_time() - tt) > BIT(31))
			LB_SAMPLE();
	}
	pwm_stop(PWM0_ID);
#if AC_SELFTEST
	tt = clock_time();				// the receiver releases the last mark a little later
	while(!clock_time_exceed(tt, 2000))
		LB_SAMPLE();
#endif
}

/* irq_off: normal sends keep interrupts off for exact timing (about 0.5 s for a
 * Mitsubishi press); the self-test leaves them on so the receiver can capture. */
static void tx_send(const u16 *t, int n, int irq_off) {
	u32 r = 0;
	light_on();
	reg_clk_en0 |= FLD_CLK0_PWM_EN;
	reg_pwm_clk = 0;	// PWM clock = system clock
	pwm_set_mode(PWM0_ID, PWM_NORMAL_MODE);
	pwm_set_cycle_and_duty(PWM0_ID, AC_PWM_MAX, AC_PWM_CMP);
	gpio_set_func(GPIO_IR_TX, AS_PWM0);
	if(irq_off)
		r = drv_disable_irq();
	tx_play(t, n);
	if(irq_off)
		drv_restore_irq(r);
	gpio_write(GPIO_IR_TX, 0);
	gpio_set_func(GPIO_IR_TX, AS_GPIO);
	gpio_set_output_en(GPIO_IR_TX, 1);
	reg_clk_en0 &= ~FLD_CLK0_PWM_EN;
	light_off();
}

static u8 mode_of_sys(u8 sys) {
	switch(sys) {
	case SYSMODE_COOL:		return AC_MODE_COOL;
	case SYSMODE_HEAT:		return AC_MODE_HEAT;
	case SYSMODE_DRY:		return AC_MODE_DRY;
	case SYSMODE_FAN_ONLY:	return AC_MODE_FAN;
	default:				return AC_MODE_AUTO;
	}
}

/* The thermostat attributes as a protocol-neutral state */
static void state_from_attrs(ac_state_t *st) {
	st->power = ac.power;
	st->mode = mode_of_sys(ac.mode);
	st->setpoint = (st->mode == AC_MODE_HEAT) ? tstat.occ_heat : tstat.occ_cool;
	st->fan = ac.fan;
	st->vane = ac.vane;
	st->wide_vane = ac.wide_vane;
	st->flags = (st->mode == AC_MODE_HEAT && tstat.occ_heat == SP_ISAVE) ? AC_FLAG_ISAVE : 0;
}

/* Encode a state and send it; returns 1 if sent. raw gets the frame bytes. */
static int encode_and_send(const ac_state_t *st, u8 *raw, int *len, int irq_off) {
	const ac_proto_t *p = ac_proto_find(ac.protocol);
	int n;
	if(!p || !p->encode)
		return 0;
	*len = p->encode(st, raw);
	n = p->timings(raw, *len, tbuf, AC_T_MAX);
	if(!n)
		return 0;
	ac_dbg.tx_n = n;
	tx_send(tbuf, n, irq_off);
	return 1;
}

static s32 ac_sendCb(void *arg) {
	const ac_proto_t *p = ac_proto_find(ac.protocol);
	ac_state_t st;
	u8 raw[AC_RAW_MAX];
	int len;
	timerSendEvt = NULL;
	state_from_attrs(&st);
	if(p && encode_and_send(&st, raw, &len, 1)) {
		ac.frames_sent++;
		save_frame(ac.protocol, raw, len);
		// Show what was sent, as the protocol sees it (values it can't express are clamped)
		if(p->parse(raw, len, &st))
			apply(&st);
		rpt_pending |= RPT_STATE | BIT(RPT_LAST_FRAME) | BIT(RPT_FRAMES_SENT);
	}
	return -1;
}

static void send_later(u32 ms) {
	if(timerSendEvt)
		TL_ZB_TIMER_CANCEL(&timerSendEvt);
	timerSendEvt = TL_ZB_TIMER_SCHEDULE(ac_sendCb, NULL, ms);
	ac_fast_poll();
}

static s16 snap_setpoint(s16 sp, int heat) {
	if(heat && sp < (SP_ISAVE + SP_MIN) / 2)
		return SP_ISAVE;
	if(sp < SP_MIN)
		sp = SP_MIN;
	if(sp > SP_MAX)
		sp = SP_MAX;
	return (s16)((sp + 25) / 50 * 50);
}

/* After the stack stored a written value: check it, keep the state consistent,
 * and send after AC_TX_DEBOUNCE_MS without another write. */
static void tx_write(u16 clusterId, u16 attrId) {
	if(clusterId == ZCL_CLUSTER_HAVC_THERMOSTAT) {
		switch(attrId) {
		case ZCL_ATTRID_HVAC_THERMOSTAT_SYS_MODE:
			switch(tstat.sys_mode) {
			case SYSMODE_OFF:
				ac.power = 0;
				break;
			case SYSMODE_AUTO: case SYSMODE_COOL: case SYSMODE_HEAT:
			case SYSMODE_FAN_ONLY: case SYSMODE_DRY:
				ac.power = 1;
				ac.mode = tstat.sys_mode;
				break;
			default:
				tstat.sys_mode = prev_sys_mode;	// not a mode this unit has
				return;
			}
			prev_sys_mode = tstat.sys_mode;
			break;
		case ZCL_ATTRID_HVAC_THERMOSTAT_OCCUPIED_HEATING_SETPOINT:
			tstat.occ_heat = snap_setpoint(tstat.occ_heat, 1);
			if(ac.mode == SYSMODE_AUTO)		// one temperature in auto
				tstat.occ_cool = snap_setpoint(tstat.occ_heat, 0);
			break;
		case ZCL_ATTRID_HVAC_THERMOSTAT_OCCUPIED_COOLING_SETPOINT:
			tstat.occ_cool = snap_setpoint(tstat.occ_cool, 0);
			if(ac.mode == SYSMODE_AUTO)
				tstat.occ_heat = tstat.occ_cool;
			break;
		default:
			return;
		}
	} else if(clusterId == ZCL_CLUSTER_AC) {
		switch(attrId) {
		case ZCL_ATTRID_AC_FAN:
			if(ac.fan > 4 && ac.fan != AC_FAN_QUIET)
				ac.fan = AC_FAN_AUTO;
			break;
		case ZCL_ATTRID_AC_VANE:
			if(ac.vane > 5 && ac.vane != AC_VANE_SWING)
				ac.vane = AC_VANE_AUTO;
			break;
		case ZCL_ATTRID_AC_WIDE_VANE:
			if(ac.wide_vane > 5 && ac.wide_vane != AC_WVANE_WIDE)
				ac.wide_vane = AC_WVANE_AUTO;
			break;
		default:
			return;
		}
	} else {
		return;
	}
	send_later(AC_TX_DEBOUNCE_MS);
}

#endif // AC_THERMOSTAT_TX

/*******************************************************************
 * Self-test (bench): send a table of states, check each decodes back
 */
#if AC_SELFTEST
#if !(AC_THERMOSTAT_RX && AC_THERMOSTAT_TX)
#error "AC_SELFTEST needs AC_THERMOSTAT_RX and AC_THERMOSTAT_TX"
#endif

static const ac_state_t st_table[] = {
	{ 1, AC_MODE_HEAT, 2150, AC_FAN_AUTO,  AC_VANE_AUTO,  3,             0 },
	{ 1, AC_MODE_COOL, 1600, 1,            1,             1,             0 },
	{ 1, AC_MODE_COOL, 3100, 4,            5,             5,             0 },
	{ 1, AC_MODE_DRY,  2400, 2,            3,             AC_WVANE_WIDE, 0 },
	{ 1, AC_MODE_AUTO, 2250, 3,            AC_VANE_AUTO,  AC_WVANE_AUTO, 0 },
	{ 1, AC_MODE_FAN,  2000, AC_FAN_QUIET, AC_VANE_SWING, 2,             0 },
	{ 1, AC_MODE_HEAT, 1000, AC_FAN_AUTO,  AC_VANE_AUTO,  3,             AC_FLAG_ISAVE },
	{ 0, AC_MODE_HEAT, 2300, AC_FAN_AUTO,  AC_VANE_AUTO,  3,             0 },
	{ 1, AC_MODE_HEAT, 1650, 1,            2,             4,             0 },
	{ 1, AC_MODE_COOL, 2650, 4,            4,             3,             0 },
};
#define ST_N		(sizeof(st_table) / sizeof(st_table[0]))
#define ST_ROUNDS	3

static u8 st_expect[AC_RAW_MAX];
static u16 st_count;

/* Send the next table entry exactly as a normal send does (interrupts off),
 * sample the receiver inside the send loop, decode, compare the bytes. */
static s32 ac_selftestCb(void *arg) {
	u8 raw[AC_RAW_MAX];
	int idx, len = 0, elen = 0;
	const ac_proto_t *p;
	if(st_count >= ST_N * ST_ROUNDS)
		return -1;
	idx = st_count % ST_N;
	st_count++;
	gpio_en_interrupt(GPIO_IR_RX, 0);		// keep the receive path out of it
	lb_start();
	if(!encode_and_send(&st_table[idx], st_expect, &elen, 1)) {
		gpio_en_interrupt(GPIO_IR_RX, 1);
		return 0;
	}
	ac_dbg.st_sent++;
	ac_dbg.st_last_n = lb_n;
	p = ac_proto_decode_any(lb_buf, lb_n, raw, &len);
	if(!p) {
		ac_dbg.st_nodecode++;
		ac_dbg.st_fail++;
		ac_dbg.st_fail_mask |= BIT(idx);
#ifdef AC_SELFTEST_STOP
		st_count = ST_N * ST_ROUNDS;		// keep this capture in lb_buf for a look
		return -1;
#endif
	} else if(len == elen && !memcmp(raw, st_expect, len)) {
		ac_dbg.st_pass++;
		ac_dbg.st_pass_mask |= BIT(idx);
	} else {
		ac_dbg.st_fail++;
		ac_dbg.st_fail_mask |= BIT(idx);
	}
	// back to receiving: forget the edges seen while sending
	rx.active = 0;
	rx.n = 0;
	if(gpio_read(GPIO_IR_RX))
		BM_SET(reg_gpio_pol(GPIO_IR_RX), GPIO_IR_RX & 0xff);
	else
		BM_CLR(reg_gpio_pol(GPIO_IR_RX), GPIO_IR_RX & 0xff);
	reg_irq_src = FLD_IRQ_GPIO_EN;
	gpio_en_interrupt(GPIO_IR_RX, 1);
	return 0;						// again after the same period
}
#endif // AC_SELFTEST

/*******************************************************************
 * Commands and writes
 */
static status_t ac_zclCmdHandler(zclIncoming_t *pInMsg) {
	if(pInMsg->hdr.frmCtrl.bf.dir != ZCL_FRAME_CLIENT_SERVER_DIR)
		return ZCL_STA_UNSUP_CLUSTER_COMMAND;
	switch(pInMsg->hdr.cmd) {
#if AC_THERMOSTAT_TX
	case AC_ZCL_CMD_RESEND:
		send_later(200);			// after the default response has gone
		return ZCL_STA_SUCCESS;
#endif
	default:
		return ZCL_STA_UNSUP_CLUSTER_COMMAND;
	}
}

void ac_thermostat_write(u16 clusterId, u16 attrId) {
	if(clusterId == ZCL_CLUSTER_AC && attrId == ZCL_ATTRID_AC_POLL_IDLE) {
		u8 v;
		if(ac.poll_idle < 1)
			ac.poll_idle = 1;
		else if(ac.poll_idle > AC_POLL_IDLE_MAX)
			ac.poll_idle = AC_POLL_IDLE_MAX;
		if(nv_flashReadNew(1, NV_MODULE_APP, NV_ITEM_APP_IR_CFG, sizeof(v), &v) != NV_SUCC || v != ac.poll_idle)
			nv_flashWriteNew(1, NV_MODULE_APP, NV_ITEM_APP_IR_CFG, sizeof(ac.poll_idle), &ac.poll_idle);
		app_pollRateApply();
		return;
	}
#if AC_THERMOSTAT_TX
	tx_write(clusterId, attrId);
#endif
}

/*******************************************************************
 * Frame counter floor
 *
 * One-time repair (2026-11-17): moving this hardware from the BOARD_ZG_IR01 build
 * to this one erased its NWK frame counter (before nv_resetAll() kept it), and the
 * parent router then dropped every frame as a replay. A counter below this floor
 * is raised to it, checked all the time because the stack may restart the counter
 * when it joins. The IR blaster build cannot have sent anywhere near this many
 * frames. Only ever raises the counter.
 */
#define AC_FRAME_COUNTER_FLOOR	0x40000

static void frame_counter_floor(void) {
	if(ss_ib.outgoingFrameCounter < AC_FRAME_COUNTER_FLOOR) {
		ss_ib.outgoingFrameCounter = AC_FRAME_COUNTER_FLOOR;
		nv_nwkFrameCountSaveToFlash(AC_FRAME_COUNTER_FLOOR);
		ac_dbg.counter_raised++;
	}
	ac_dbg.frame_counter = ss_ib.outgoingFrameCounter;
}

/*******************************************************************
 * Task, called from app_task()
 */
int ac_thermostat_task(void) {
	frame_counter_floor();
#if AC_THERMOSTAT_RX
	rx_task();
#endif
	report_task();
#if AC_THERMOSTAT_RX
	return 1;	// line powered: never sleep, the receiver must stay on
#else
	return rpt_pending != 0;	// sleep between polls; timers (send, fast poll) wake it
#endif
}

/*******************************************************************
 * Init, cold start
 */
void ac_thermostat_init(void) {
	const ac_proto_t *p;
	ac_state_t st;
	u8 poll_idle;
	if(nv_flashReadNew(1, NV_MODULE_APP, NV_ITEM_APP_AC_STATE, sizeof(saved), (u8*)&saved) == NV_SUCC
		&& saved.len <= AC_RAW_MAX
		&& (p = ac_proto_find(saved.proto)) != NULL
		&& p->parse(saved.raw, saved.len, &st)) {
		apply(&st);
		ac.last_frame[0] = saved.len;
		memcpy(&ac.last_frame[1], saved.raw, saved.len);
	} else {
		memset(&saved, 0, sizeof(saved));
	}
	if(nv_flashReadNew(1, NV_MODULE_APP, NV_ITEM_APP_IR_CFG, sizeof(poll_idle), &poll_idle) == NV_SUCC
		&& poll_idle >= 1 && poll_idle <= AC_POLL_IDLE_MAX)
		ac.poll_idle = poll_idle;
#if AC_THERMOSTAT_TX
	prev_sys_mode = tstat.sys_mode;
#endif
#if AC_THERMOSTAT_RX
	memset(&rx, 0, sizeof(rx));
	rx_start();
#endif
#if AC_SELFTEST
	TL_ZB_TIMER_SCHEDULE(ac_selftestCb, NULL, 3000);
#endif
}

#endif // USE_AC_THERMOSTAT
