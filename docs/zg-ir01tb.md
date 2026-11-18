# HOBEIAN ZG-IR01 as an AC thermostat (battery, sends to the unit)

<img src="img/zg-ir01.png" alt="ZG-IR01 IR blaster" width="140">

The [ZG-IR01](zg-ir01.md) IR blaster hardware on its two AAA batteries, built as
a Zigbee **thermostat** that drives an air conditioner. When the hub changes the
mode, a setpoint, the fan or the vanes, the device builds the matching frame
itself and sends it through its IR LED. No codes are learned.

It only sends: the receiver stays off to save the batteries, so it does not
notice when someone uses the unit's own remote. For that, see the line-powered
[ZG-IR01 thermostat](zg-ir01t.md).

## Summary

| | |
|---|---|
| Joins Zigbee as | `HOBEIAN` / `ZG-IR01TB-z`, device type Thermostat (0x0301) |
| Build name | `ZGIR01TB` |
| Board define | `BOARD_ZG_IR01TB` (id 202, fork-local) |
| Board header | [src/board_zg_ir01.h](../src/board_zg_ir01.h), shared with the other ZG-IR01 builds |
| Chip | TLSR8258 (`Z2`), 1M flash |
| Battery | 2 x AAA |
| Sensors | SHT40 temperature and humidity, the room temperature of the thermostat |
| Units driven | Mitsubishi Electric wall units, 144-bit protocol (remote KM09E) |

## How it sends

- The hub writes SystemMode, a setpoint, the fan or a vane. After 1 s without
  another write, the state is encoded into one frame and sent (twice, as the
  remote does), so a mode and a setpoint written back to back go out as one
  frame and one beep.
- The values are checked first: setpoints go to the nearest 0.5 °C in 16–31 °C,
  and a heating setpoint below 13 °C becomes 10 °C (Mitsubishi i-SAVE). The
  attributes are then reported back as the frame has them.
- Command `0x07` on cluster 0xFC49 sends the current state again, for when the
  unit missed one.
- The state is saved, so a battery change keeps it.
- The frame follows what a KM09E sends where it differs from IRremoteESP8266:
  fan auto is fan field 0 with byte 9 bit 7 clear, byte 9 bit 6 is always set,
  and the wide vane defaults to 3 (middle). The clock byte is sent as 0. Not yet
  confirmed against the KM09E: quiet fan and swing.

## Battery and response time

The device sleeps between polls. It polls every idle interval (attribute
`0xFC49/0x0006`, in 1/4 s, default 1 s) and every 250 ms for 15 s after any
change, so the first change after a quiet spell waits up to one interval and
the next ones are quick. Sending a frame takes about 0.5 s with the LED on.

## Zigbee clusters

As for the [line-powered build](zg-ir01t.md#zigbee-clusters), except that
these are writable:

| Cluster / attribute | |
|---|---|
| `0x0201/0x001C` SystemMode | off 0, auto 1, cool 3, heat 4, fan only 7, dry 8; others are refused |
| `0x0201/0x0011` OccupiedCoolingSetpoint | 0.01 °C |
| `0x0201/0x0012` OccupiedHeatingSetpoint | 0.01 °C; 10.00 = i-SAVE |
| `0xFC49/0x0010` fan | 0 auto, 1–4, 15 quiet |
| `0xFC49/0x0011` vane | 0 auto, 1 (highest) – 5 (lowest), 15 swing |
| `0xFC49/0x0012` wide vane | 0 auto, 1 (far left) – 5 (far right), 14 wide |
| `0xFC49/0x0006` idle poll | 1/4 s, 1–40 |

Also `0xFC49/0x001E` frames sent, and `0xFC49/0x001F` features: bit 1 set (sends).

In auto the unit has one temperature, so writing either setpoint sets both.

## Hubitat

The same driver as the line-powered build, `drivers/zg-ir01-thermostat.groovy` in
[jon7sky/hubitat-zg-ir01](https://github.com/jon7sky/hubitat-zg-ir01). It reads
the features attribute and sends the thermostat commands to this build. The
setpoint commands snap to a value the unit takes, in the direction of the change,
so the up and down buttons step from 61 °F straight to 50 °F and back.

## Testing on the bench

The receive build has a self-test (`-DAC_SELFTEST=1` on `BOARD_ZG_IR01T`): it
sends a table of states through the LED and checks that its own receiver decodes
each one back to the same bytes, which tests the encoder, the timing and the
LED without the unit. Results are in `ac_dbg` (read over SWire).

## Build

```
make -s -j clean PROJECT_NAME=ZGIR01TB POJECT_DEF="-DBOARD=BOARD_ZG_IR01TB"
make -s -j VERSION_BIN=_v0140 PROJECT_NAME=ZGIR01TB POJECT_DEF="-DBOARD=BOARD_ZG_IR01TB" ZNAME="HOBEIAN:ZG-IR01TB-z"
```

Always clean between boards. Moving a device to this build from another board
resets its settings and pairing (the Zigbee frame counter is kept); pair it
again, change the Hubitat driver if needed, and Configure.
