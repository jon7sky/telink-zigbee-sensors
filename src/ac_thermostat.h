/*
 * ac_thermostat.h
 *
 * The blaster as a Zigbee thermostat for an air conditioner. Two parts, chosen
 * by the board:
 *   AC_THERMOSTAT_RX  an always-powered IR receiver decodes the real remote's
 *                     frames and the thermostat follows them (needs line power)
 *   AC_THERMOSTAT_TX  writes from the hub become a frame built here and sent
 *                     through the IR LED (fine on batteries)
 */
#ifndef _AC_THERMOSTAT_H_
#define _AC_THERMOSTAT_H_

#if USE_AC_THERMOSTAT

#ifndef AC_THERMOSTAT_RX
#define AC_THERMOSTAT_RX		0
#endif
#ifndef AC_THERMOSTAT_TX
#define AC_THERMOSTAT_TX		0
#endif

/* Manufacturer specific cluster for what the Thermostat cluster has no room for.
 * Same ID as the IR blaster cluster: the two will share it once a board has both. */
#define ZCL_CLUSTER_AC						0xFC49

/* Attributes, reported to the coordinator when they change.
 * Fan, vanes and poll are writable on a sending (TX) build. */
#define ZCL_ATTRID_AC_POLL_IDLE				0x0006 // UINT8 RW: idle poll interval in 1/4 s (saved)
#define ZCL_ATTRID_AC_FAN					0x0010 // UINT8: 0 auto, 1..N speeds, 15 quiet
#define ZCL_ATTRID_AC_VANE					0x0011 // UINT8: 0 auto, 1..N top to bottom, 15 swing
#define ZCL_ATTRID_AC_WIDE_VANE				0x0012 // UINT8: 0 auto, 1..N left to right, 14 wide, 15 swing
#define ZCL_ATTRID_AC_PROTOCOL				0x0015 // UINT16: AC_PROTO_ID_* this device follows / sends
#define ZCL_ATTRID_AC_LAST_FRAME			0x0018 // OCTET_STR: bytes of the last frame decoded or sent
#define ZCL_ATTRID_AC_POWER					0x0019 // BOOLEAN
#define ZCL_ATTRID_AC_MODE					0x001A // ENUM8: the unit's mode as a SystemMode value, kept while off
#define ZCL_ATTRID_AC_FLAGS					0x001B // BITMAP8: AC_FLAG_* (bit 0 = i-SAVE)
#define ZCL_ATTRID_AC_FRAMES_OK				0x001C // UINT16: frames decoded since start
#define ZCL_ATTRID_AC_FRAMES_BAD			0x001D // UINT16: IR captures that were not a known frame
#define ZCL_ATTRID_AC_FRAMES_SENT			0x001E // UINT16: frames sent since start
#define ZCL_ATTRID_AC_FEATURES				0x001F // BITMAP8: bit 0 follows the remote (RX), bit 1 sends (TX)
#define ZCL_AC_ATTR_NUM						14     // + cluster revision

/* Cluster specific commands, client to server */
#define AC_ZCL_CMD_RESEND					0x07   // -: send the current state again

#define ZCL_THERMOSTAT_ATTR_NUM				10     // + cluster revision

extern const zclAttrInfo_t ac_attrTbl[ZCL_AC_ATTR_NUM];
extern const zclAttrInfo_t ac_thermostat_attrTbl[ZCL_THERMOSTAT_ATTR_NUM];

status_t zcl_ac_register(u8 endpoint, u16 manuCode, u8 attrNum, const zclAttrInfo_t attrTbl[], cluster_forAppCb_t cb);

void ac_thermostat_init(void);
int  ac_thermostat_task(void);		// != 0: do not sleep
u32  ac_thermostat_poll_rate_ms(void);
void ac_thermostat_write(u16 clusterId, u16 attrId);	// after the stack stored a written value

#endif // USE_AC_THERMOSTAT
#endif // _AC_THERMOSTAT_H_
