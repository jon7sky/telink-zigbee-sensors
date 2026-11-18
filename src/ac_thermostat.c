/*
 * ac_thermostat.c
 *
 * Air conditioner thermostat, receive only: the IR receiver stays powered,
 * every capture is tried against the built-in AC protocols (ac_proto/), and
 * a frame from the real remote becomes the thermostat's state. Nothing is
 * sent: the thermostat attributes are read only for now.
 *
 * Needs line power: the receiver is always on and the device never sleeps.
 *
 * Capture: an interrupt on every edge of the receiver output records the time
 * since the previous edge, without blocking (unlike the learn capture in
 * ir_blaster.c), so Zigbee keeps running while a code comes in. A code ends
 * after AC_RX_END_MS of silence.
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

#define AC_RX_MAX				1024	// timings per capture: a doubled Mitsubishi frame is 583
#define AC_RX_MIN				16		// shorter captures are noise
#define AC_RX_UNIT_SHIFT		6		// 4 us units: 64 ticks of the 16 MHz system timer
#define AC_RX_END_MS			40		// longer than the 15.5 ms gap between repeated frames
#define AC_POLL_MS				1000

/* SystemMode values (Thermostat cluster) */
#define SYSMODE_OFF				0
#define SYSMODE_AUTO			1
#define SYSMODE_COOL			3
#define SYSMODE_HEAT			4
#define SYSMODE_FAN_ONLY		7
#define SYSMODE_DRY				8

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
} ac_attr_t;

static ac_tstat_attr_t tstat = {
	.occ_cool = 2400, .occ_heat = 2000,
	.abs_min_heat = 1000, .abs_max_heat = 3100,
	.abs_min_cool = 1600, .abs_max_cool = 3100,
	.ctrl_seq = 4, .sys_mode = SYSMODE_OFF
};

static ac_attr_t ac = {
	.mode = SYSMODE_AUTO,
	.protocol = AC_DEFAULT_PROTOCOL
};

#define R	ACCESS_CONTROL_READ
#define RR	(ACCESS_CONTROL_READ | ACCESS_CONTROL_REPORTABLE)

const zclAttrInfo_t ac_thermostat_attrTbl[ZCL_THERMOSTAT_ATTR_NUM] = {
	{ ZCL_ATTRID_HVAC_THERMOSTAT_LOCAL_TEMPERATURE,			ZCL_DATA_TYPE_INT16, RR, (u8*)&g_zcl_temperatureAttrs.measuredValue },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_ABS_MIN_HEAT_SETPOINT_LIMIT,	ZCL_DATA_TYPE_INT16, R,  (u8*)&tstat.abs_min_heat },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_ABS_MAX_HEAT_SETPOINT_LIMIT,	ZCL_DATA_TYPE_INT16, R,  (u8*)&tstat.abs_max_heat },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_ABS_MIN_COOL_SETPOINT_LIMIT,	ZCL_DATA_TYPE_INT16, R,  (u8*)&tstat.abs_min_cool },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_ABS_MAX_COOL_SETPOINT_LIMIT,	ZCL_DATA_TYPE_INT16, R,  (u8*)&tstat.abs_max_cool },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_OCCUPIED_COOLING_SETPOINT,	ZCL_DATA_TYPE_INT16, RR, (u8*)&tstat.occ_cool },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_OCCUPIED_HEATING_SETPOINT,	ZCL_DATA_TYPE_INT16, RR, (u8*)&tstat.occ_heat },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_CTRL_SEQUENCE_OF_OPERATION,	ZCL_DATA_TYPE_ENUM8, R,  (u8*)&tstat.ctrl_seq },
	{ ZCL_ATTRID_HVAC_THERMOSTAT_SYS_MODE,					ZCL_DATA_TYPE_ENUM8, RR, (u8*)&tstat.sys_mode },
	{ ZCL_ATTRID_GLOBAL_CLUSTER_REVISION,					ZCL_DATA_TYPE_UINT16, R, (u8*)&zcl_attr_global_clusterRevision },
};

const zclAttrInfo_t ac_attrTbl[ZCL_AC_ATTR_NUM] = {
	{ ZCL_ATTRID_AC_FAN,			ZCL_DATA_TYPE_UINT8,		RR, (u8*)&ac.fan },
	{ ZCL_ATTRID_AC_VANE,			ZCL_DATA_TYPE_UINT8,		RR, (u8*)&ac.vane },
	{ ZCL_ATTRID_AC_WIDE_VANE,		ZCL_DATA_TYPE_UINT8,		RR, (u8*)&ac.wide_vane },
	{ ZCL_ATTRID_AC_PROTOCOL,		ZCL_DATA_TYPE_UINT16,		R,  (u8*)&ac.protocol },
	{ ZCL_ATTRID_AC_LAST_FRAME,		ZCL_DATA_TYPE_OCTET_STR,	RR, (u8*)&ac.last_frame },
	{ ZCL_ATTRID_AC_POWER,			ZCL_DATA_TYPE_BOOLEAN,		RR, (u8*)&ac.power },
	{ ZCL_ATTRID_AC_MODE,			ZCL_DATA_TYPE_ENUM8,		RR, (u8*)&ac.mode },
	{ ZCL_ATTRID_AC_FLAGS,			ZCL_DATA_TYPE_BITMAP8,		RR, (u8*)&ac.flags },
	{ ZCL_ATTRID_AC_FRAMES_OK,		ZCL_DATA_TYPE_UINT16,		RR, (u8*)&ac.frames_ok },
	{ ZCL_ATTRID_AC_FRAMES_BAD,		ZCL_DATA_TYPE_UINT16,		RR, (u8*)&ac.frames_bad },
	{ ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16,	R,  (u8*)&zcl_attr_global_clusterRevision },
};

_CODE_ZCL_ status_t zcl_ac_register(u8 endpoint, u16 manuCode, u8 attrNum, const zclAttrInfo_t attrTbl[], cluster_forAppCb_t cb)
{
	return zcl_registerCluster(endpoint, ZCL_CLUSTER_AC, manuCode, attrNum, attrTbl, NULL, cb);
}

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
};

enum {
	RPT_SYS_MODE = 0, RPT_HEAT, RPT_COOL, RPT_FAN, RPT_VANE, RPT_WIDE_VANE,
	RPT_POWER, RPT_MODE, RPT_FLAGS, RPT_LAST_FRAME, RPT_FRAMES_OK, RPT_FRAMES_BAD,
	RPT_NUM
};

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

/*******************************************************************
 * Receiver
 */
typedef struct {
	volatile u8  active;	// a code is coming in
	volatile u16 n;
	volatile u32 last;		// time of the last edge
	u16 buf[AC_RX_MAX];
} ac_rx_t;

static ac_rx_t rx;
static u16 cap[AC_RX_MAX];

/* Debug counters, read over SWire (global so the symbol is easy to find) */
typedef struct {
	u32 captures;			// codes received, any length
	u32 noise;				// shorter than AC_RX_MIN
	u32 overflow;			// longer than AC_RX_MAX
	u16 last_n;				// timings in the last capture
	u16 last_proto;			// protocol of the last frame decoded, 0 = none
	u16 first[8];			// first timings of the last capture
	u32 frame_counter;		// NWK outgoing frame counter (not secret; see AC_FRAME_COUNTER_FLOOR)
	u16 counter_raised;		// times the floor was applied
} ac_dbg_t;

ac_dbg_t ac_dbg;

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
	d = (now - rx.last) >> AC_RX_UNIT_SHIFT;
	rx.last = now;
	if(d > 0x7FFF)
		d = 0x7FFF;
	if(rx.n < AC_RX_MAX)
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

static void process(u16 n) {
	const ac_proto_t *p;
	ac_state_t st;
	u8 raw[AC_RAW_MAX];
	int len = 0;
	u16 changed;
	ac_dbg.captures++;
	ac_dbg.last_n = n;
	memcpy(ac_dbg.first, cap, sizeof(ac_dbg.first));
	if(n < AC_RX_MIN) {
		ac_dbg.noise++;
		return;
	}
	p = ac_proto_decode_any(cap, n, raw, &len);
	ac_dbg.last_proto = p ? p->id : 0;
	if(!p || p->id != ac.protocol || !p->parse(raw, len, &st)) {
		ac.frames_bad++;
		rpt_pending |= BIT(RPT_FRAMES_BAD);
		return;
	}
	ac.frames_ok++;
	changed = apply(&st);
	ac.last_frame[0] = (u8)len;
	memcpy(&ac.last_frame[1], raw, len);
	rpt_pending |= changed | BIT(RPT_LAST_FRAME) | BIT(RPT_FRAMES_OK);
	light_blink_start(1, 100, 100);
	// Keep the last frame so the state survives a restart
	if(saved.proto != p->id || saved.len != len || memcmp(saved.raw, raw, len)) {
		saved.proto = p->id;
		saved.len = (u8)len;
		memcpy(saved.raw, raw, len);
		nv_flashWriteNew(1, NV_MODULE_APP, NV_ITEM_APP_AC_STATE, sizeof(saved), (u8*)&saved);
	}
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
	// Interrupts off for the check: if an edge came in between reading the clock and
	// reading rx.last, the difference would wrap and end the code in mid-frame.
	u32 r = drv_disable_irq();
	if(rx.active && (u32)(clock_time() - rx.last) > AC_RX_END_MS * 1000 * 16) {
		u16 n = rx.n;
		memcpy(cap, rx.buf, n * sizeof(u16));
		rx.n = 0;
		rx.active = 0;
		drv_restore_irq(r);
		process(n);
	} else {
		drv_restore_irq(r);
	}
	report_task();
	return 1;	// line powered: never sleep, the receiver must stay on
}

u32 ac_thermostat_poll_rate_ms(void) {
	return AC_POLL_MS;
}

/*******************************************************************
 * Init, cold start
 */
void ac_thermostat_init(void) {
	const ac_proto_t *p;
	ac_state_t st;
	memset(&rx, 0, sizeof(rx));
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
	rx_start();
}

#endif // USE_AC_THERMOSTAT
