/*
 * ac_thermostat.h
 *
 * The blaster as a Zigbee thermostat for an air conditioner. This first
 * version only listens: an always-powered IR receiver decodes the real
 * remote's frames and the thermostat follows them. It sends no IR.
 */
#ifndef _AC_THERMOSTAT_H_
#define _AC_THERMOSTAT_H_

#if USE_AC_THERMOSTAT

/* Manufacturer specific cluster for what the Thermostat cluster has no room for.
 * Same ID as the IR blaster cluster: the two will share it once a board has both. */
#define ZCL_CLUSTER_AC						0xFC49

/* Attributes, all read only and reported to the coordinator when they change */
#define ZCL_ATTRID_AC_FAN					0x0010 // UINT8: 0 auto, 1..N speeds, 15 quiet
#define ZCL_ATTRID_AC_VANE					0x0011 // UINT8: 0 auto, 1..N top to bottom, 15 swing
#define ZCL_ATTRID_AC_WIDE_VANE				0x0012 // UINT8: 0 auto, 1..N left to right, 14 wide, 15 swing
#define ZCL_ATTRID_AC_PROTOCOL				0x0015 // UINT16: AC_PROTO_ID_* this device follows
#define ZCL_ATTRID_AC_LAST_FRAME			0x0018 // OCTET_STR: bytes of the last frame decoded
#define ZCL_ATTRID_AC_POWER					0x0019 // BOOLEAN
#define ZCL_ATTRID_AC_MODE					0x001A // ENUM8: the unit's mode as a SystemMode value, kept while off
#define ZCL_ATTRID_AC_FLAGS					0x001B // BITMAP8: AC_FLAG_* (bit 0 = i-SAVE)
#define ZCL_ATTRID_AC_FRAMES_OK				0x001C // UINT16: frames decoded since start
#define ZCL_ATTRID_AC_FRAMES_BAD			0x001D // UINT16: IR captures that were not a known frame
#define ZCL_AC_ATTR_NUM						11     // + cluster revision

#define ZCL_THERMOSTAT_ATTR_NUM				10     // + cluster revision

extern const zclAttrInfo_t ac_attrTbl[ZCL_AC_ATTR_NUM];
extern const zclAttrInfo_t ac_thermostat_attrTbl[ZCL_THERMOSTAT_ATTR_NUM];

status_t zcl_ac_register(u8 endpoint, u16 manuCode, u8 attrNum, const zclAttrInfo_t attrTbl[], cluster_forAppCb_t cb);

void ac_thermostat_init(void);
int  ac_thermostat_task(void);		// != 0: do not sleep (line powered: always)
u32  ac_thermostat_poll_rate_ms(void);

#endif // USE_AC_THERMOSTAT
#endif // _AC_THERMOSTAT_H_
