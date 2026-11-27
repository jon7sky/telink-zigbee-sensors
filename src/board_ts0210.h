/*
 * board_ts0210.h
 *
 * Tuya TS0210 vibration sensor (_TZ3000_lzdjjfss / _TZ3000_zwgprsr3), reused as
 * a garage door tilt sensor: it joins as a plain IAS Zone contact sensor, closed
 * while the board is vertical (door down) and open while it is horizontal (door up).
 */
#ifndef _BOARD_TS0210_H_
#define _BOARD_TS0210_H_

#include "version_cfg.h"

#if (BOARD == BOARD_TS0210)

#define DEV_SERVICES (SERVICE_ZIGBEE | SERVICE_OTA | SERVICE_LED)

#define USE_TILT_SENSOR			1	// SC7A20 accelerometer, see sensor_tilt.c

/* Tuya ZTU module, TLSR8258 1M flash. Pins read from the stock firmware
 * (no board photo): its input table, LED table and I2C setup.

GPIO_PA7 - SWS
GPIO_PB4 - "net" LED in the Tuya config; nothing seen on it
GPIO_PD2 - LED, active low (VCC - LED - resistor - pin)
GPIO_PC0 - KEY (to GND)
GPIO_PB5 - SC7A20 interrupt
GPIO_PB6 - SDA (hardware I2C, group B6D7)
GPIO_PD7 - SCL
*/

#define BLE_MODEL_STR		"TS0210"
#define BLE_MAN_STR			"Tuya"

// Reported as Third Reality's garage door tilt sensor, so Hubitat picks its
// Generic Zigbee Contact Sensor driver on its own
#define ZCL_BASIC_MFG_NAME     {18,'T','h','i','r','d',' ','R','e','a','l','i','t','y',',',' ','I','n','c'} // Third Reality, Inc
#define ZCL_BASIC_MODEL_ID	   {11,'3','R','D','T','S','0','1','0','5','6','Z'} // 3RDTS01056Z

// Battery & RF Power: the stock firmware scales the battery 2.5 .. 3.0 V
#define USE_BATTERY 	BATTERY_CR2032

// DISPLAY
#define	USE_DISPLAY			0

// BUTTON
#define BUTTON1             GPIO_PC0
#define BUTTON1_ON			0
#define BUTTON1_OFF			1
#define PC0_FUNC			AS_GPIO
#define PC0_OUTPUT_ENABLE	0
#define PC0_INPUT_ENABLE	1
#define	PULL_WAKEUP_SRC_PC0	PM_PIN_PULLUP_10K

// I2C: SC7A20 at 0x32 (8-bit; 0x19 in 7-bit form, SA0 high)
#define	USE_I2C_DRV			I2C_DRV_HARD
#define I2C_CLOCK 			400000 // 400 kHz
#define I2C_GROUP 			I2C_GPIO_GROUP_B6D7
#define PULL_WAKEUP_SRC_PB6	PM_PIN_PULLUP_10K
#define PULL_WAKEUP_SRC_PD7	PM_PIN_PULLUP_10K

// Accelerometer interrupt
#define GPIO_TILT_INT		GPIO_PB5
#define PB5_FUNC			AS_GPIO
#define PB5_OUTPUT_ENABLE	0
#define PB5_INPUT_ENABLE	1

// LED on PD2, wired VCC - LED - resistor - pin, so it lights when the pin is
// low. Driving it low as "off" lit it every time the chip woke up.
#define GPIO_LED			GPIO_PD2
#define LED_ON				0
#define LED_OFF				1
#define PD2_FUNC	  		AS_GPIO
#define PD2_OUTPUT_ENABLE	1
#define PD2_INPUT_ENABLE	1
#define PD2_DATA_OUT		LED_OFF
#define PULL_WAKEUP_SRC_PD2	PM_PIN_PULLUP_10K	// held off in deep sleep
// stay awake while it is lit: sleeping lets go of the pin, leaving only the
// weak pull-down, so a blink comes out dim or not at all
#define LED_KEEP_AWAKE		1
// PB4: no LED found on it; left as an input
#define PB4_FUNC	  		AS_GPIO
#define PB4_OUTPUT_ENABLE	0
#define PB4_INPUT_ENABLE	1

// VBAT
#define SHL_ADC_VBAT		C5P // see in adc.h ADC_InputPchTypeDef
#define GPIO_VBAT			GPIO_PC5 // missing pin on case TLSR825x
#define PC5_INPUT_ENABLE	0
#define PC5_DATA_OUT		1
#define PC5_OUTPUT_ENABLE	1
#define PC5_FUNC			AS_GPIO

// UART
#if ZBHCI_UART
	#error please configurate uart PIN!!!!!!
#endif

// DEBUG
#if UART_PRINTF_MODE
	#define	DEBUG_INFO_TX_PIN	    GPIO_SWS //print
#endif

#define init_sensor()		tilt_init()

#endif // BOARD == BOARD_TS0210
#endif /* _BOARD_TS0210_H_ */
