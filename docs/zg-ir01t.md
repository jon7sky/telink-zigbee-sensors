# HOBEIAN ZG-IR01 as an AC thermostat (line powered)

<img src="img/zg-ir01.png" alt="ZG-IR01 IR blaster" width="140">

The [ZG-IR01](zg-ir01.md) IR blaster hardware, powered from a 3.3 V supply
instead of batteries, built as a Zigbee **thermostat** for an air conditioner.
Its IR receiver stays on: when someone uses the air conditioner's own remote,
it decodes the frame and the thermostat follows. Hubitat (or any Zigbee hub)
then shows the unit's mode, setpoint, fan and vanes.

This build is **receive only**: it learns nothing and sends no IR, and the
thermostat attributes are read only. The battery build
[ZG-IR01 thermostat, battery](zg-ir01tb.md) is the sending one.

## Summary

| | |
|---|---|
| Joins Zigbee as | `HOBEIAN` / `ZG-IR01T-z`, device type Thermostat (0x0301) |
| Build name | `ZGIR01T` |
| Board define | `BOARD_ZG_IR01T` (id 201, fork-local) |
| Board header | [src/board_zg_ir01.h](../src/board_zg_ir01.h), shared with `BOARD_ZG_IR01` |
| Chip | TLSR8258 (`Z2`), 1M flash |
| Power | 3.3 V on the battery terminals (or test pads 5 = +3V, 4 = GND). Needs line power: the receiver draws current all the time and the device never sleeps |
| Sensors | SHT40 temperature and humidity, the room temperature of the thermostat |
| Remotes followed | Mitsubishi Electric wall units, 144-bit protocol (KM09E) |

Hardware, pins and test pads are as for the [ZG-IR01](zg-ir01.md). The receiver
power (PC4) is on all the time and its output (PC2) is an input with an
interrupt on every edge.

## How it follows the remote

- Every edge of the receiver output is timestamped by an interrupt, so Zigbee
  keeps running while a code comes in. A code ends after 40 ms of silence.
- The capture is tried against each built-in AC protocol
  ([src/ac_proto/](../src/ac_proto/)); one frame with a valid checksum is
  enough (Mitsubishi sends each press twice).
- A decoded frame becomes the thermostat state, each changed attribute is
  reported to the coordinator, and the LED blinks once.
- The last frame is saved, so the state survives a restart.

Tested 2026-11-17 with a KM09E: 26 of 28 presses decoded, including i-SAVE
(heat 50 °F).

## Zigbee clusters

**Thermostat 0x0201** (all read only, reported on change):

| Attribute | Meaning |
|---|---|
| `0x0000` LocalTemperature | From the SHT40 |
| `0x0011` OccupiedCoolingSetpoint | Set by the remote in cool, dry and auto |
| `0x0012` OccupiedHeatingSetpoint | Set by the remote in heat and auto |
| `0x001C` SystemMode | off 0 (unit off), auto 1, cool 3, heat 4, fan only 7, dry 8 |
| `0x0003`–`0x0006` | Absolute setpoint limits: heat 10–31 °C, cool 16–31 °C |
| `0x001B` ControlSequenceOfOperation | 4, cooling and heating |

Setpoints are 0.01 °C. The unit has one temperature: it is stored as the
setpoint of the mode it was set in. Mitsubishi i-SAVE (10 °C heat, the remote's
50 °F) is reported as a heating setpoint of 10.00 °C.

**Cluster 0xFC49** (read only, reported on change):

| Attribute | Type | Meaning |
|---|---|---|
| `0x0010` fan | uint8 | 0 auto, 1–4 speeds, 15 quiet |
| `0x0011` vane | uint8 | 0 auto, 1 (highest) – 5 (lowest), 15 swing |
| `0x0012` wide vane | uint8 | 0 auto, 1 (far left) – 5 (far right), 14 wide, 15 swing |
| `0x0015` protocol | uint16 | AC protocol followed: 1 = Mitsubishi 144-bit |
| `0x0018` last frame | octet string | Bytes of the last frame decoded |
| `0x0019` power | bool | The unit's power |
| `0x001A` unit mode | enum8 | The unit's mode as a SystemMode value, kept while it is off |
| `0x001B` flags | bitmap8 | Bit 0: i-SAVE |
| `0x001C` frames decoded | uint16 | Since start |
| `0x001D` frames rejected | uint16 | IR captures that were not a known frame |

The thermostat state is one-way: the device can't know whether the unit is
actually heating or cooling, only what the remote last set.

## Hubitat

Driver `drivers/zg-ir01-thermostat.groovy` in
[jon7sky/hubitat-zg-ir01](https://github.com/jon7sky/hubitat-zg-ir01). The
thermostat commands only log that the device is receive only.

## Moving between this build and the IR blaster build

They are different boards, so the app settings and the Zigbee network data are
reset on the first start, and the device has to be paired again. Hubitat keeps
the same device (same IEEE address) with its old driver: change the driver
type, then Configure.

The Zigbee frame counter is kept across that reset. It was not before
2026-11-17: the counter restarted from 0, and the parent router dropped every
frame as a replay of the old ones, so the device paired but was never heard.
This build raises any counter below 0x40000 to 0x40000 to get past that.

The IR blaster's learned codes (flash from 0x80000) are not used or touched by
this build.

## Build

```
make -s -j clean PROJECT_NAME=ZGIR01T POJECT_DEF="-DBOARD=BOARD_ZG_IR01T"
make -s -j VERSION_BIN=_v0140 PROJECT_NAME=ZGIR01T POJECT_DEF="-DBOARD=BOARD_ZG_IR01T" ZNAME="HOBEIAN:ZG-IR01T-z"
```

Always clean between boards: the objects are shared, and a build without a clean
can link another board's objects. Write the `.bin` at address 0 over SWire.

The AC protocol decoders have host tests in
[src/ac_proto/test/](../src/ac_proto/test/) (`sh src/ac_proto/test/run.sh`,
needs a PC C compiler such as gcc).
