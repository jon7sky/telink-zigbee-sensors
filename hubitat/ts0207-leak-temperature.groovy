/**
 * Tuya TS0207 water leak sensor with temperature (custom firmware) -- Hubitat driver
 *
 * Version 0.2.1
 *
 * Copyright (c) 2026 John Sevinsky
 *
 * This program is free software: you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation, either version 3 of the License, or (at your option) any later
 * version. This program is distributed WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See
 * the GNU General Public License for details: https://www.gnu.org/licenses/
 *
 * ONLY for a TS0207 reflashed with the TS0207T firmware from
 *   https://github.com/jon7sky/telink-zigbee-sensors  (board TS0207)
 * which joins as Tuya / TS0207T-z.
 *
 * The device
 *   - reports a leak at once (IAS Zone, water sensor): the probe wakes it up
 *   - reads its chip's own temperature every 20 s and reports it through the
 *     temperature cluster, as the reporting settings below ask: at least every
 *     "report interval", and sooner when it changes by "report change"
 *   - keeps its temperature calibration on the device (thermostat UI config
 *     cluster 0x0204): offset 0x0100 (int16, 0.01 C) and gain 0x0108 (uint16,
 *     1/10000); it reports T * gain + offset
 *
 * Calibration: the chip's own sensor differs from chip to chip in slope as
 * well as offset, so set two points. Leave the sensor next to a thermometer
 * somewhere warm until "uncalibratedTemperature" settles, note both, then do
 * the same somewhere cold (a freezer; the further apart the better), and
 * enter all four numbers. The offset setting is added on top.
 *
 * It sleeps between polls, so a settings change only reaches it while it is
 * awake: press its button once after Save Preferences or Configure (that keeps
 * it listening for 30 s). The driver also sends the settings again the next
 * time the device reports, until the device confirms them.
 */

import groovy.transform.Field
import hubitat.zigbee.clusters.iaszone.ZoneStatus

metadata {
    definition (name: "TS0207 Leak + Temperature (custom firmware)",
                namespace: "jon7sky",
                author: "John Sevinsky",
                importUrl: "https://raw.githubusercontent.com/jon7sky/telink-zigbee-sensors/master/hubitat/ts0207-leak-temperature.groovy") {
        capability "WaterSensor"
        capability "TemperatureMeasurement"
        capability "Battery"
        capability "Sensor"
        capability "Configuration"
        capability "Refresh"

        attribute "firmware", "string"
        attribute "settings", "string"
        attribute "uncalibratedTemperature", "number"

        fingerprint profileId: "0104", endpointId: "01",
                    inClusters: "0000,0001,0003,0020,0204,0402,0500", outClusters: "0019",
                    manufacturer: "Tuya", model: "TS0207T-z",
                    deviceJoinName: "TS0207 Leak + Temperature"
    }

    preferences {
        input name: "tempInterval", type: "enum", title: "Temperature report interval",
              description: "Longest time between temperature reports",
              options: ["300": "5 minutes", "600": "10 minutes", "900": "15 minutes",
                        "1800": "30 minutes", "3600": "1 hour", "7200": "2 hours"],
              defaultValue: "900", required: true
        input name: "tempChange", type: "enum", title: "Report sooner on a change of",
              description: "A change this big is reported at once (at most once a minute)",
              options: ["50": "0.5 °C (0.9 °F)", "100": "1 °C (1.8 °F)", "200": "2 °C (3.6 °F)",
                        "0": "never, only on the interval"],
              defaultValue: "100", required: true
        input name: "tempOffset", type: "decimal", title: "Temperature offset (°${location?.temperatureScale ?: 'F'})",
              description: "Added to the reading, to match a thermometer. Kept on the device.",
              defaultValue: 0, range: "-10..10"
        input name: "calWarmRef", type: "decimal", title: "Calibration, warm point: thermometer",
              description: "Leave the four calibration settings blank for none"
        input name: "calWarmRead", type: "decimal", title: "Calibration, warm point: uncalibratedTemperature",
              description: "Read at the same time as the thermometer"
        input name: "calColdRef", type: "decimal", title: "Calibration, cold point: thermometer"
        input name: "calColdRead", type: "decimal", title: "Calibration, cold point: uncalibratedTemperature"
        input name: "logLevel", type: "enum", title: "Log Level",
              description: "DEBUG resets to INFO after 30 minutes",
              options: ["DEBUG", "INFO", "WARN", "ERROR"], defaultValue: "INFO", required: true
    }
}

@Field static final int POWER_CLUSTER       = 0x0001
@Field static final int UI_CFG_CLUSTER      = 0x0204
@Field static final int TEMPERATURE_CLUSTER = 0x0402
@Field static final int IAS_CLUSTER         = 0x0500

@Field static final int UI_ATTR_TEMP_OFFSET = 0x0100
@Field static final int UI_ATTR_TEMP_GAIN   = 0x0108
@Field static final int GAIN_ONE            = 10000

/*********
 * ACTIONS
 */

def installed() {
    info "installed()"
    sendEvent(name: "water", value: "dry")
}

def updated() {
    info "updated()"
    if (logLevel == "DEBUG") {
        debug "log level is DEBUG; it resets to INFO in 30 minutes"
        runIn(1800, "resetLogLevel")
    }
    state.pending = true
    calibration(true)
    sendSettings()
    info "press the sensor's button once so it picks up the new settings"
}

def configure() {
    info "configure()"
    state.pending = true
    final List cmds = []
    // the hub as the IAS CIE: the device then asks to enroll
    cmds += "he wattr 0x${device.deviceNetworkId} 0x01 0x0500 0x0010 0xF0 {${location.hub.zigbeeEui}}".toString()
    cmds += "delay 200"
    cmds += zigbee.enrollResponse()
    cmds += zigbee.configureReporting(POWER_CLUSTER, 0x0021, DataType.UINT8, 3600, 43200, 2)
    cmds += settingsCmds()
    cmds += refreshCmds()
    sendCmds(cmds)
    info "press the sensor's button once so it picks up the settings"
}

def refresh() {
    info "refresh()"
    sendCmds(refreshCmds())
}

List refreshCmds() {
    return zigbee.readAttribute(IAS_CLUSTER, 0x0002) +
           zigbee.readAttribute(TEMPERATURE_CLUSTER, 0x0000) +
           zigbee.readAttribute(POWER_CLUSTER, 0x0021) +
           zigbee.readAttribute(UI_CFG_CLUSTER, [UI_ATTR_TEMP_OFFSET, UI_ATTR_TEMP_GAIN]) +
           zigbee.readAttribute(0x0000, [0x0006, 0x4000])
}

int intervalSec() {
    return safeInt(tempInterval, 900)
}

int changeCenti() {
    return safeInt(tempChange, 100)
}

/** The offset preference in 0.01 °C. */
int userOffsetCenti() {
    BigDecimal off = (tempOffset ?: 0) as BigDecimal
    if (location.temperatureScale == "F") {
        off = off * 5 / 9
    }
    return roundInt(off * 100)
}

/** A temperature preference in °C, or null when blank. */
BigDecimal prefCelsius(final def v) {
    if (v == null || v.toString().trim() == "") {
        return null
    }
    BigDecimal t = v as BigDecimal
    return (location.temperatureScale == "F") ? (t - 32) * 5 / 9 : t
}

/**
 * [gain (1/10000), offset (0.01 °C)] from the two calibration points:
 * thermometer = uncalibrated * gain + offset. [GAIN_ONE, 0] when not set
 * or not usable.
 */
List calibration(final boolean report = false) {
    final BigDecimal wRef = prefCelsius(calWarmRef), wRd = prefCelsius(calWarmRead)
    final BigDecimal cRef = prefCelsius(calColdRef), cRd = prefCelsius(calColdRead)
    if (wRef == null && wRd == null && cRef == null && cRd == null) {
        return [GAIN_ONE, 0]
    }
    if (wRef == null || wRd == null || cRef == null || cRd == null) {
        if (report) warn "calibration needs all four numbers; not using it"
        return [GAIN_ONE, 0]
    }
    if ((wRd - cRd).abs() < 5) {
        if (report) warn "calibration points are less than 5 °C apart; not using them"
        return [GAIN_ONE, 0]
    }
    final BigDecimal gain = (wRef - cRef) / (wRd - cRd)
    final BigDecimal off = cRef - gain * cRd
    if (gain < 0.25 || gain > 4 || off.abs() > 300) {
        if (report) warn "calibration gives gain ${gain}, offset ${off} °C, which can't be right; not using it"
        return [GAIN_ONE, 0]
    }
    final List cal = [roundInt(gain * GAIN_ONE), roundInt(off * 100)]
    if (report) info "calibration: gain ${cal[0] / (double) GAIN_ONE}, offset ${cal[1] / 100.0} °C"
    return cal
}

int gainSetting() {
    return calibration()[0]
}

/** The offset sent to the device: the calibration's plus the offset preference. */
int offsetCenti() {
    return Math.max(-32768, Math.min(32767, calibration()[1] + userOffsetCenti()))
}

List settingsCmds() {
    final int maxSec = intervalSec()
    final int change = changeCenti()
    // minimum 60 s keeps a fast change from sending a report every 20 s;
    // with no change threshold, only the interval sends
    final int minSec = (change == 0) ? maxSec : 60
    final int chg = (change == 0) ? 0x7FFF : change
    return zigbee.configureReporting(TEMPERATURE_CLUSTER, 0x0000, DataType.INT16, minSec, maxSec, chg) +
           zigbee.writeAttribute(UI_CFG_CLUSTER, UI_ATTR_TEMP_OFFSET, DataType.INT16, offsetCenti() & 0xFFFF) +
           zigbee.writeAttribute(UI_CFG_CLUSTER, UI_ATTR_TEMP_GAIN, DataType.UINT16, gainSetting()) +
           zigbee.readAttribute(UI_CFG_CLUSTER, [UI_ATTR_TEMP_OFFSET, UI_ATTR_TEMP_GAIN])
}

def sendSettings() {
    sendCmds(settingsCmds())
}

/*********
 * MESSAGES
 */

def parse(final String description) {
    debug "parse: ${description}"
    if (description.startsWith("zone status")) {
        handleZoneStatus(zigbee.parseZoneStatus(description))
        afterMessage()
        return
    }
    if (description.startsWith("enroll request")) {
        info "enroll request"
        sendCmds(zigbee.enrollResponse())
        return
    }
    final Map descMap = zigbee.parseDescriptionAsMap(description)
    switch (descMap.clusterInt) {
    case IAS_CLUSTER:
        if (descMap.command == "01" && descMap.isClusterSpecific?.toString() == "true") {
            info "enroll request"
            sendCmds(zigbee.enrollResponse())
        } else if (descMap.attrInt == 0x0002 && descMap.value) {
            handleZoneStatus(new ZoneStatus(Integer.parseInt(descMap.value, 16)))
        }
        break
    case TEMPERATURE_CLUSTER:
        if (descMap.command == "07") {
            handleReportingRsp(descMap)
        } else {
            handleTemperature(descMap)
        }
        break
    case POWER_CLUSTER:
        handleBattery(descMap)
        break
    case UI_CFG_CLUSTER:
        handleUiCfg(descMap)
        break
    case 0x0000:
        handleBasic(descMap)
        break
    default:
        debug "ignoring cluster ${descMap.cluster ?: descMap.clusterId}"
    }
    afterMessage()
}

/** The device is awake right after it sends something: retry settings it has not confirmed. */
def afterMessage() {
    if (state.pending && !state.retrying) {
        state.retrying = true
        runIn(1, "retrySettings")
    }
}

def retrySettings() {
    state.retrying = false
    if (state.pending) {
        debug "sending the settings again"
        sendSettings()
    }
}

/** The device's offset and gain, as it reads them back. */
def handleUiCfg(final Map descMap) {
    final List attrs = [[attrInt: descMap.attrInt, value: descMap.value]]
    if (descMap.additionalAttrs) { attrs.addAll(descMap.additionalAttrs) }
    attrs.each { a ->
        if (a.value == null) { return }
        int v = Integer.parseInt(a.value, 16)
        if (a.attrInt == UI_ATTR_TEMP_OFFSET) {
            if (v > 0x7FFF) { v -= 0x10000 }
            state.devOffset = v
            info "offset on the device: ${v / 100.0} °C"
        } else if (a.attrInt == UI_ATTR_TEMP_GAIN) {
            state.devGain = v
            info "gain on the device: ${v / (double) GAIN_ONE}"
        }
    }
    if (state.devOffset == offsetCenti() && state.devGain == gainSetting()) {
        settingsConfirmed()
    }
}

def settingsConfirmed() {
    if (state.pending) {
        info "the device has the new settings"
    }
    state.pending = false
    final String s = "report every ${intervalSec() / 60} min, change ${changeCenti() ? (changeCenti() / 100.0) + ' °C' : 'off'}, offset ${tempOffset ?: 0}°${location.temperatureScale}, " +
                     (gainSetting() == GAIN_ONE && calibration()[1] == 0 ? "not calibrated" : "calibrated")
    sendEvent(name: "settings", value: s)
}

def handleReportingRsp(final Map descMap) {
    if (descMap.data && descMap.data[0] == "00") {
        debug "temperature reporting accepted"
    } else {
        warn "the device refused the temperature reporting settings: ${descMap.data}"
    }
}

def handleZoneStatus(final ZoneStatus zs) {
    final String v = zs.isAlarm1Set() ? "wet" : "dry"
    if (v == "wet") {
        warn "${device} is wet"
    } else {
        info "${device} is dry"
    }
    sendEvent(name: "water", value: v, descriptionText: "${device} is ${v}".toString())
}

/** Signed 16-bit, hundredths of a degree C. */
def handleTemperature(final Map descMap) {
    if (descMap.attrInt != 0x0000 || descMap.value == null) {
        return
    }
    int raw = Integer.parseInt(descMap.value, 16)
    if (raw == 0x8000) {
        return  // not read yet
    }
    if (raw > 0x7FFF) { raw -= 0x10000 }
    final String scale = location.temperatureScale
    final double t = toScale(raw / 100.0d)
    sendEvent(name: "temperature", value: t, unit: "°${scale}",
              descriptionText: "${device} temperature is ${t}°${scale}".toString())
    // undo the device's calibration, for setting the calibration points
    if (state.devGain && state.devOffset != null) {
        final double u = toScale((raw - (int) state.devOffset) / 100.0d * GAIN_ONE / (int) state.devGain)
        sendEvent(name: "uncalibratedTemperature", value: u, unit: "°${scale}")
    }
}

/** °C to the hub's scale, to 0.1. */
double toScale(final double celsius) {
    final double t = (location.temperatureScale == "F") ? (celsius * 9.0d / 5.0d + 32.0d) : celsius
    return Math.round(t * 10.0d) / 10.0d
}

/** Percentage in half percent steps. */
def handleBattery(final Map descMap) {
    final List attrs = [[attrInt: descMap.attrInt, value: descMap.value]]
    if (descMap.additionalAttrs) { attrs.addAll(descMap.additionalAttrs) }
    attrs.each { a ->
        if (a.attrInt == 0x0021 && a.value != null) {
            int pct = (int) Math.round(Integer.parseInt(a.value, 16) / 2.0d)
            pct = Math.max(0, Math.min(100, pct))
            sendEvent(name: "battery", value: pct, unit: "%",
                      descriptionText: "${device} battery is ${pct}%".toString())
        }
    }
}

/** Date code (0x0006) and software build (0x4000): the firmware version and build date. */
def handleBasic(final Map descMap) {
    final List attrs = [[attrInt: descMap.attrInt, value: descMap.value]]
    if (descMap.additionalAttrs) { attrs.addAll(descMap.additionalAttrs) }
    attrs.each { a ->
        if (a.value == null) { return }
        if (a.attrInt == 0x4000) {
            state.swBuild = a.value
        } else if (a.attrInt == 0x0006) {
            state.dateCode = a.value
        }
    }
    if (state.swBuild || state.dateCode) {
        sendEvent(name: "firmware", value: "${state.swBuild ?: '?'} ${state.dateCode ?: ''}".trim())
    }
}

/*********
 * UTILS
 */

def sendCmds(final List cmds) {
    if (cmds) {
        sendHubCommand(new hubitat.device.HubMultiAction(cmds, hubitat.device.Protocol.ZIGBEE))
    }
}

int roundInt(final BigDecimal v) {
    return v.setScale(0, java.math.RoundingMode.HALF_UP).intValue()
}

int safeInt(final def v, final int dflt) {
    try {
        return Integer.parseInt(v.toString())
    } catch (ignored) {
        return dflt
    }
}

def resetLogLevel() {
    info "log level reset to INFO"
    device.updateSetting("logLevel", [value: "INFO", type: "enum"])
}

def error(msg) { log.error "${device}: ${msg}" }
def warn(msg)  { if (logLevel in [null, "WARN", "INFO", "DEBUG"]) { log.warn "${device}: ${msg}" } }
def info(msg)  { if (logLevel in [null, "INFO", "DEBUG"]) { log.info "${device}: ${msg}" } }
def debug(msg) { if (logLevel == "DEBUG") { log.debug "${device}: ${msg}" } }
