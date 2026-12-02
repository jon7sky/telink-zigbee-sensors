/*
 * sensor_leak.c
 *
 * Water leak sensor on a Tuya TS0207: the probe pulls GPIO_LEAK to
 * LEAK_WET_LEVEL when it is wet. It joins as an IAS Zone water sensor and
 * reports a change at once: the pin wakes the chip from sleep, the level is
 * checked again after LEAK_CONFIRM_MS, and the zone status goes out.
 *
 * Temperature comes from the chip's own sensor, for freeze alerts. It is read
 * with the battery every measure interval and averaged over the last
 * TEMP_AVERAGE readings; the temperature cluster reports it through the
 * normal reporting table, so the hub sets how often (Configure Reporting).
 */
#include "tl_common.h"
#if USE_LEAK_SENSOR
#include "zcl_include.h"
#include "app_main.h"
#include "app_ui.h"
#include "battery.h"
#include "sensor_leak.h"

#define LEAK_CONFIRM_MS		100		// the level must hold this long

/* Chip temperature, calibrated 2026-11-30 on a TLSR8258 against an SHT40 from
 * -18 to +36 C (within 1.2 C): raw = the sum of two get_adc_mv() readings,
 * T (0.01 C) = raw * 3.682 - 35930. Chips differ in slope as well as offset
 * (a TS0207's TLSR8253 read about 21 counts/C against 27, and 30 C high), so
 * each sensor gets a two-point calibration from the hub, in the thermostat UI
 * config cluster: reported T = T * temp_gain / 10000 + temp_offset. */
#define TEMP_COEF			15081	// 3.682 * 4096
#define TEMP_ZERO			35930
#define TEMP_AVERAGE_SHL	3		// average of the last 8 readings

static struct {
	u8 state;			// 1 = wet
	u8 known;			// state has been read
	ev_timer_event_t *timer;
	s32 temp_sum;
	u8 temp_cnt;
} leak;

static u8 leak_read_pin(void) {
	return (gpio_read(GPIO_LEAK) ? 1 : 0) == LEAK_WET_LEVEL;
}

static void leak_send_status(void) {
	zcl_iasZoneAttr_t *pZone = zcl_iasZoneAttrGet();
	if(leak.state)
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

static s32 leak_confirm_cb(void *arg) {
	(void) arg;
	leak.timer = NULL;
	u8 wet = leak_read_pin();
	if(!leak.known || wet != leak.state) {
		leak.state = wet;
		leak.known = 1;
		sws_printf("leak -> %s\n", wet ? "wet" : "dry");
		if(wet)
			light_blink_start(3, 100, 200);
		else
			light_blink_start(1, 100, 100);
		leak_send_status();
	}
	return -1;
}

void leak_init(void) {
	leak.known = 0;
	leak.temp_cnt = 0;
	leak.temp_sum = 0;
	if(!leak.timer)
		leak.timer = TL_ZB_TIMER_SCHEDULE(leak_confirm_cb, NULL, LEAK_CONFIRM_MS);
}

void task_leak(void) {
	if(!leak.timer && (!leak.known || leak_read_pin() != leak.state))
		leak.timer = TL_ZB_TIMER_SCHEDULE(leak_confirm_cb, NULL, LEAK_CONFIRM_MS);
#if PM_ENABLE
	// wake on the level the pin is not at now: the first touch of water, or
	// the probe drying out
	cpu_set_gpio_wakeup(GPIO_LEAK, leak.state ? !LEAK_WET_LEVEL : LEAK_WET_LEVEL, 1);
#endif
}

static s16 leak_soc_temp(void) {
	adc_channel_init(TEMPERATURE_SENSOR_P);
	u32 adc = get_adc_mv(1);
	adc += get_adc_mv(1);
	analog_write(0x07, analog_read(0x07) | 0x10);	// temperature sensor off
	s32 t = (s32)((adc * (u32)TEMP_COEF) >> 12) - TEMP_ZERO;
	// running average over the last 1 << TEMP_AVERAGE_SHL readings
	// (the sum holds temp_cnt readings; once full, one average is taken out
	// for each new reading)
	leak.temp_sum += t;
	leak.temp_cnt++;
	if(leak.temp_cnt >= (1 << TEMP_AVERAGE_SHL)) {
		t = leak.temp_sum >> TEMP_AVERAGE_SHL;
		leak.temp_sum -= t;
		leak.temp_cnt--;
	} else {
		t = leak.temp_sum / leak.temp_cnt;
	}
	sws_printf("st %d %d\n", adc, t);
	return (s16)t;
}

void leak_read_sensors(void) {
	battery_detect(0);
#ifdef ZCL_POWER_CFG
	g_zcl_powerAttrs.batteryVoltage = (u8)((measured_battery.average_mv + 50) / 100);
	g_zcl_powerAttrs.batteryPercentage = (u8)measured_battery.level;
#endif
	s32 t = leak_soc_temp();
	u32 gain = g_zcl_thermostatUICfgAttrs.temp_gain;
	if(gain < TEMP_GAIN_ONE / 4 || gain > TEMP_GAIN_ONE * 4)
		gain = TEMP_GAIN_ONE;	// not set, or nonsense
	t = t * (s32)gain / TEMP_GAIN_ONE + g_zcl_thermostatUICfgAttrs.temp_offset;
	if(t < -27315)
		t = -27315;
	else if(t > 32767)
		t = 32767;
	g_zcl_temperatureAttrs.measuredValue = (s16)t;
	g_sensorAppCtx.reportFlg = FLG_CHECK_REPORT; // check report table
}

void leak_report_now(void) {
	if(leak.known)
		leak_send_status();
	else if(!leak.timer)
		leak.timer = TL_ZB_TIMER_SCHEDULE(leak_confirm_cb, NULL, LEAK_CONFIRM_MS);
}

void leak_cie_written(void) {
	if(!zb_isDeviceJoinedNwk())
		return;
	epInfo_t dstEpInfo;
	TL_SETSTRUCTCONTENT(dstEpInfo, 0);
	dstEpInfo.profileId = HA_PROFILE_ID;
	dstEpInfo.dstAddrMode = APS_SHORT_DSTADDR_WITHEP;
	dstEpInfo.dstAddr.shortAddr = 0x0000;
	dstEpInfo.dstEp = 1;
	zoneEnrollReq_t req;
	req.zoneType = ZONE_TYPE_WATER_SENSOR;
	req.manufacturerCode = 0;
	zcl_iasZone_enrollReqCmd(SENSOR_DEVICE_ENDPOINT, &dstEpInfo, TRUE, &req);
}

void leak_enroll_rsp(u8 code, u8 zoneId) {
	zcl_iasZoneAttr_t *pZone = zcl_iasZoneAttrGet();
	sws_printf("leak: enroll rsp %d id %d\n", code, zoneId);
	if(code == ZONE_ENROLL_SUCC) {
		pZone->zoneState = ZONE_STATE_ENROLLED;
		pZone->zoneId = zoneId;
		leak_report_now();
	}
}

#endif // USE_LEAK_SENSOR
