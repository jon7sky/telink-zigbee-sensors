/*
 * sensor_tilt.h
 *
 * Garage door tilt sensor: an SC7A20 (LIS3DH compatible) accelerometer read
 * as a plain IAS Zone contact sensor. See sensor_tilt.c.
 */
#ifndef _SENSOR_TILT_H_
#define _SENSOR_TILT_H_

#if USE_TILT_SENSOR

void tilt_init(void);
void task_tilt(void);
/* The hub wrote its address (IAS CIE address): ask it to enroll this zone */
void tilt_cie_written(void);
/* The hub answered the enroll request */
void tilt_enroll_rsp(u8 code, u8 zoneId);
/* Joined or rejoined: send the current state */
void tilt_report_now(void);

#endif

#endif /* _SENSOR_TILT_H_ */
