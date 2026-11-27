# Devices

One page per device this fork has its own firmware for. The source tree still
builds every board upstream ([pvvx/ZigbeeTLc](https://github.com/pvvx/ZigbeeTLc))
supports, selected at build time with `-DBOARD=...`; those boards are not
documented here, see upstream's
[list of supported devices](https://github.com/pvvx/pvvx.github.io/blob/master/README.md).
The [main README](../README.md) covers what is common to every board: flashing,
button actions, LED patterns, settings and OTA.

## Devices

| Device | Joins Zigbee as | What it is | Build name |
|---|---|---|---|
| [HOBEIAN ZG-IR01](zg-ir01.md) | `HOBEIAN` / `ZG-IR01-z` | Battery IR blaster with a temperature and humidity sensor | `ZGIR01` |
| [HOBEIAN ZG-IR01 thermostat](zg-ir01t.md) | `HOBEIAN` / `ZG-IR01T-z` | The same hardware, line powered, as an AC thermostat that follows the unit's remote | `ZGIR01T` |
| [HOBEIAN ZG-IR01 thermostat, battery](zg-ir01tb.md) | `HOBEIAN` / `ZG-IR01TB-z` | The same hardware on batteries, as an AC thermostat that sends the hub's settings to the unit | `ZGIR01TB` |
| [HOBEIAN ZG-IR01 learned-code thermostat](zg-ir01.md#learned-code-thermostat-zgir01tl) | `HOBEIAN` / `ZG-IR01TL-z` | The IR blaster firmware under its own model, so Hubitat picks the learned-code thermostat driver | `ZGIR01TL` |
| [Tuya TS0210 garage door tilt sensor](ts0210.md) | `Third Reality, Inc` / `3RDTS01056Z` | The TS0210 vibration sensor as a contact sensor that reads the door's angle | `TS0210T` |

## Adding a page

Copy [_template.md](_template.md) to `docs/<device>.md`, fill it in, and add a
row to the table above. Pictures go in `docs/img/`, named after the page (`<device>-board.jpg`).
