/*
 * sensor_tilt.c
 *
 * Garage door tilt sensor on a Tuya TS0210 (SC7A20 accelerometer, LIS3DH
 * register compatible). It joins as a plain IAS Zone contact sensor:
 *
 *   closed  standing on either end (door down): gravity along the case
 *   open    lying any of the four ways: face up, face down or on either side
 *
 * Only the angle between gravity and the case's long axis is used, so the
 * sensor can be mounted upside down or front to back on the door.
 *
 * The accelerometer runs in low-power mode and raises its interrupt (PB5) on
 * movement; that wakes the chip, which then samples twice a second until the
 * angle has settled, reports a change and goes back to sleep. A slow check
 * (each sensor read) catches anything the interrupt missed.
 */
#include "tl_common.h"
#if USE_TILT_SENSOR
#include "zcl_include.h"
#include "app_main.h"
#include "app_ui.h"
#include "i2c_drv.h"
#include "sensor_tilt.h"

#define SC7A20_ADDR			0x32	// 8-bit I2C address (7-bit 0x19)

/* LIS3DH-compatible registers */
#define REG_WHO_AM_I		0x0F	// SC7A20: 0x11
#define REG_CTRL1			0x20
#define REG_CTRL2			0x21
#define REG_CTRL3			0x22
#define REG_CTRL4			0x23
#define REG_CTRL5			0x24
#define REG_CTRL6			0x25
#define REG_OUT_X_L			0x28
#define REG_INT1_CFG		0x30
#define REG_INT1_SRC		0x31
#define REG_INT1_THS		0x32
#define REG_INT1_DUR		0x33
#define REG_AUTO_INC		0x80	// multi-byte read

#define SAMPLE_MS			500		// sampling period while the door may be moving
#define SETTLE_SAMPLES		4		// same verdict this many samples in a row (2 s)
#define IDLE_SAMPLES		6		// stop sampling after this many quiet samples (3 s)
#define MAX_SAMPLES			40		// ... or after 20 s without a settled verdict

/* Verdicts, from the angle between gravity and the board's plane.
 * Closed below 30 degrees, open above 60, in between keeps the last state. */
enum { V_NONE = 0, V_CLOSED, V_OPEN, V_BAD };

static struct {
	u8 ok;				// accelerometer answered at start-up
	u8 state;			// V_CLOSED / V_OPEN (V_NONE until the first reading)
	u8 candidate;		// verdict being confirmed
	u8 count;			// samples in a row with that verdict
	u8 quiet;			// samples since the last interrupt
	s8 x, y, z;			// last reading, 1 g = 64
	ev_timer_event_t *timer;
} tilt;

static int sc7a20_write(u8 reg, u8 val) {
	u8 buf[2] = { reg, val };
	return send_i2c_bytes(SC7A20_ADDR, buf, 2);
}

static int sc7a20_read(u8 reg, u8 *buf, int len) {
	return read_i2c_addr_bytes(SC7A20_ADDR, (len > 1) ? (reg | REG_AUTO_INC) : reg, buf, len);
}

/* Read the three axes (high bytes: +-2 g, 1 g = 64) and decide */
static u8 tilt_sample(void) {
	u8 d[6];
	if(sc7a20_read(REG_OUT_X_L, d, 6))
		return V_BAD;
	tilt.x = (s8)d[1];
	tilt.y = (s8)d[3];
	tilt.z = (s8)d[5];
	// SC7A20 axes (measured 2026-11-26): Y points out of the case front (-1 g
	// lying face up), X runs along the case's long axis (+1 g standing), Z
	// runs across it (+-1 g on either side). Closed is standing on either end,
	// so gravity along X; open is lying any of the four ways (face up or
	// down, on either side), so gravity across X.
	s32 across = (s32)tilt.y * tilt.y + (s32)tilt.z * tilt.z;
	s32 along = (s32)tilt.x * tilt.x;
	s32 g2 = across + along;
	// 0.6 .. 1.5 g: anything else means the door is being shaken, so skip
	if(g2 < (38 * 38) || g2 > (96 * 96))
		return V_BAD;
	if(3 * along < across)			// more than 60 degrees from standing
		return V_OPEN;
	if(along > 3 * across)			// less than 30 degrees from standing
		return V_CLOSED;
	return V_NONE;
}

static void tilt_send_status(void) {
	zcl_iasZoneAttr_t *pZone = zcl_iasZoneAttrGet();
	if(tilt.state == V_OPEN)
		pZone->zoneStatus |= ZONE_STATUS_BIT_ALARM1;
	else
		pZone->zoneStatus &= ~ZONE_STATUS_BIT_ALARM1;
	if(!zb_isDeviceJoinedNwk())
		return;
	epInfo_t dstEpInfo;
	TL_SETSTRUCTCONTENT(dstEpInfo, 0);
	dstEpInfo.profileId = HA_PROFILE_ID;
	dstEpInfo.dstAddrMode = APS_SHORT_DSTADDR_WITHEP;
	dstEpInfo.dstAddr.shortAddr = 0x0000;
	dstEpInfo.dstEp = 1;
	zoneStatusChangeNoti_t noti;
	noti.zoneStatus = pZone->zoneStatus;
	noti.extStatus = 0;
	noti.zoneId = pZone->zoneId;
	noti.delay = 0;
	zcl_iasZone_statusChangeNotificationCmd(SENSOR_DEVICE_ENDPOINT, &dstEpInfo, TRUE, &noti);
}

static s32 tilt_timer_cb(void *arg) {
	(void) arg;
	u8 v = tilt_sample();
	if(v != tilt.candidate)	// log changes only, so a long shake doesn't fill the log
		sws_printf("tilt %d %d %d v%d s%d\n", tilt.x, tilt.y, tilt.z, v, tilt.state);
	if(v == V_CLOSED || v == V_OPEN) {
		if(v == tilt.candidate) {
			if(tilt.count < 255)
				tilt.count++;
		} else {
			tilt.candidate = v;
			tilt.count = 1;
		}
		if(tilt.count >= SETTLE_SAMPLES && v != tilt.state) {
			tilt.state = v;
			sws_printf("tilt -> %s\n", v == V_OPEN ? "open" : "closed");
			light_blink_start(1, 100, 100);
			tilt_send_status();
		}
	} else {
		tilt.candidate = V_NONE;
		tilt.count = 0;
	}
	// keep sampling while it moves, or until the verdict is confirmed, but
	// give up after MAX_SAMPLES quiet ones (a door left half open)
	if(tilt.quiet < 255)
		tilt.quiet++;
	if(tilt.quiet < IDLE_SAMPLES || (tilt.count < SETTLE_SAMPLES && tilt.quiet < MAX_SAMPLES))
		return 0;
	tilt.timer = NULL;
	return -1;
}

static void tilt_start_sampling(void) {
	tilt.quiet = 0;
	if(!tilt.timer)
		tilt.timer = TL_ZB_TIMER_SCHEDULE(tilt_timer_cb, NULL, SAMPLE_MS);
}

void tilt_init(void) {
	u8 id = 0;
	init_i2c();
	if(sc7a20_read(REG_WHO_AM_I, &id, 1) || (id != 0x11 && id != 0x33)) {
		sws_printf("tilt: no SC7A20 (id %02x)\n", id);
		return;
	}
	// 10 Hz, low-power mode, X/Y/Z on
	sc7a20_write(REG_CTRL1, 0x2F);
	// high-pass filter on the interrupt only, so it sees movement, not gravity
	sc7a20_write(REG_CTRL2, 0x01);
	// interrupt 1 to INT1
	sc7a20_write(REG_CTRL3, 0x40);
	// +-2 g, block data update
	sc7a20_write(REG_CTRL4, 0x80);
	// latch interrupt 1 until INT1_SRC is read
	sc7a20_write(REG_CTRL5, 0x08);
	// INT2 unused
	sc7a20_write(REG_CTRL6, 0x00);
	// movement above 64 mg on any axis
	sc7a20_write(REG_INT1_THS, 4);
	sc7a20_write(REG_INT1_DUR, 0);
	sc7a20_write(REG_INT1_CFG, 0x2A);	// XH | YH | ZH, OR
	sc7a20_read(REG_INT1_SRC, &id, 1);	// clear
	tilt.ok = 1;
	sws_printf("tilt: SC7A20 ok\n");
	tilt.state = V_NONE;
	tilt_start_sampling();	// first reading at start-up
}

void task_tilt(void) {
	if(!tilt.ok)
		return;
	if(gpio_read(GPIO_TILT_INT)) {
		u8 src;
		sc7a20_read(REG_INT1_SRC, &src, 1);	// clears the latched interrupt
		if(!tilt.timer)
			sws_printf("int %02x\n", src);
		tilt_start_sampling();
	}
	// the slow check: start a short sampling run every sensor read
	static u32 last;
	if(g_sensorAppCtx.readSensorTime != last) {
		last = g_sensorAppCtx.readSensorTime;
		tilt_start_sampling();
	}
#if PM_ENABLE
	// interrupt is active high (CTRL6 H_LACTIVE = 0)
	cpu_set_gpio_wakeup(GPIO_TILT_INT, Level_High, 1);
#endif
}

void tilt_report_now(void) {
	if(tilt.state == V_CLOSED || tilt.state == V_OPEN)
		tilt_send_status();
	else
		tilt_start_sampling();
}

void tilt_cie_written(void) {
	if(!zb_isDeviceJoinedNwk())
		return;
	epInfo_t dstEpInfo;
	TL_SETSTRUCTCONTENT(dstEpInfo, 0);
	dstEpInfo.profileId = HA_PROFILE_ID;
	dstEpInfo.dstAddrMode = APS_SHORT_DSTADDR_WITHEP;
	dstEpInfo.dstAddr.shortAddr = 0x0000;
	dstEpInfo.dstEp = 1;
	zoneEnrollReq_t req;
	req.zoneType = ZONE_TYPE_CONTACT_SWITCH;
	req.manufacturerCode = 0;
	zcl_iasZone_enrollReqCmd(SENSOR_DEVICE_ENDPOINT, &dstEpInfo, TRUE, &req);
}

void tilt_enroll_rsp(u8 code, u8 zoneId) {
	zcl_iasZoneAttr_t *pZone = zcl_iasZoneAttrGet();
	sws_printf("tilt: enroll rsp %d id %d\n", code, zoneId);
	if(code == ZONE_ENROLL_SUCC) {
		pZone->zoneState = ZONE_STATE_ENROLLED;
		pZone->zoneId = zoneId;
		tilt_report_now();
	}
}

#endif // USE_TILT_SENSOR
