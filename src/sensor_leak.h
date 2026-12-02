/*
 * sensor_leak.h
 *
 * Water leak sensor (Tuya TS0207): a probe on a GPIO, reported as an IAS Zone
 * water sensor, plus the chip's own temperature. See sensor_leak.c.
 */
#ifndef _SENSOR_LEAK_H_
#define _SENSOR_LEAK_H_

#if USE_LEAK_SENSOR

void leak_init(void);
void task_leak(void);
/* Each sensor read: battery and the chip's temperature */
void leak_read_sensors(void);
/* The hub wrote its address (IAS CIE address): ask it to enroll this zone */
void leak_cie_written(void);
/* The hub answered the enroll request */
void leak_enroll_rsp(u8 code, u8 zoneId);
/* Joined or rejoined: send the current state */
void leak_report_now(void);

#endif

#endif /* _SENSOR_LEAK_H_ */
