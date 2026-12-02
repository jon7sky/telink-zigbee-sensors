/*
 * board_ts0207.h
 *
 * Tuya TS0207 water leak sensor (_TZ3000_k4ej3ww2) with a temperature report
 * from the chip's own sensor, for freeze alerts: it joins as an IAS Zone water
 * sensor that also serves the temperature measurement cluster.
 */
#ifndef _BOARD_TS0207_H_
#define _BOARD_TS0207_H_

#include "version_cfg.h"

#if (BOARD == BOARD_TS0207)

#define DEV_SERVICES (SERVICE_ZIGBEE | SERVICE_OTA | SERVICE_THS | SERVICE_LED)

#define USE_LEAK_SENSOR			1	// probe on PB6, see sensor_leak.c
#define USE_SOC_TEMP_SENSOR		1	// the chip's temperature sensor (ADC setup)
#define NO_HUMIDITY_CLUSTER		1	// temperature only

/* PCB "ZG-2222", TLSR8253F512 (512K flash; a 1M read shows it twice).
Programming: 5 unlabeled through-hole pads in the corner by the screw:
1 (square) = battery +, 2 = GND, 3 = SWS. Pins read from the stock firmware:

GPIO_PA7 - SWS
GPIO_PB6 - leak probe, no internal pull (pulled up on the board), low = wet
GPIO_PB7 - KEY (to GND, 10K pull-up)
GPIO_PC4 - LED, active low
*/

#define BLE_MODEL_STR		"TS0207"
#define BLE_MAN_STR			"Tuya"

#define ZCL_BASIC_MFG_NAME     {4,'T','u','y','a'} // Tuya
#define ZCL_BASIC_MODEL_ID	   {9,'T','S','0','2','0','7','T','-','z'} // TS0207T-z

// Battery & RF Power
#define USE_BATTERY 	BATTERY_CR2032

// DISPLAY
#define	USE_DISPLAY			0

// BUTTON
#define BUTTON1             GPIO_PB7
#define BUTTON1_ON			0
#define BUTTON1_OFF			1
#define PB7_FUNC			AS_GPIO
#define PB7_OUTPUT_ENABLE	0
#define PB7_INPUT_ENABLE	1
#define	PULL_WAKEUP_SRC_PB7	PM_PIN_PULLUP_10K

// I2C: none
#define	USE_I2C_DRV			I2C_DRV_NONE

// Leak probe: the stock firmware leaves the pull floating, so the board has
// its own pull-up and the water pulls the pin to ground
#define GPIO_LEAK			GPIO_PB6
#define LEAK_WET_LEVEL		0
#define PB6_FUNC			AS_GPIO
#define PB6_OUTPUT_ENABLE	0
#define PB6_INPUT_ENABLE	1

// LED on PC4, lit while the pin is low (the stock firmware's "on")
#define GPIO_LED			GPIO_PC4
#define LED_ON				0
#define LED_OFF				1
#define PC4_FUNC	  		AS_GPIO
#define PC4_OUTPUT_ENABLE	1
#define PC4_INPUT_ENABLE	1
#define PC4_DATA_OUT		LED_OFF
#define PULL_WAKEUP_SRC_PC4	PM_PIN_PULLUP_10K	// held off in deep sleep
// LED blinks and keep-awake: the common ones, see app_cfg.h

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

#define init_sensor()		leak_init()

#endif // BOARD == BOARD_TS0207
#endif /* _BOARD_TS0207_H_ */
