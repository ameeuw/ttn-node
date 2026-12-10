#pragma once

// Payload definitions used until others are saved (web UI > Payloads, POST /api/payloads)
// and after "Reset to defaults". Format: see payload-formatters/src/codec.js and README.
// The codec tests (payload-formatters) read this file as well.
//
// Paths of gps/interval sources refer to the device status document
// {gps, power, system, lora} (same content as GET /api/status).
static const char DEFAULT_PAYLOADS_JSON[] = R"json([
  {"id": "gps", "name": "GPS position", "fPort": 15, "enabled": true,
   "source": {"type": "gps", "interval": 180},
   "fields": [
    {"name": "latitude", "path": "gps.position.lat", "type": "i32", "scale": 10000000},
    {"name": "longitude", "path": "gps.position.lng", "type": "i32", "scale": 10000000},
    {"name": "altitude", "path": "gps.position.altM", "type": "i16"},
    {"name": "speed", "path": "gps.position.speedKmh", "type": "u16", "scale": 10},
    {"name": "satellites", "path": "gps.satellites", "type": "u8"},
    {"name": "hdop", "path": "gps.hdop", "type": "u8", "scale": 10},
    {"name": "time", "path": "$time", "type": "u32"}]},
  {"id": "power", "name": "Power and battery", "fPort": 17, "enabled": false,
   "source": {"type": "interval", "interval": 3600},
   "fields": [
    {"name": "batteryMv", "path": "power.battery.voltageMv", "type": "u16"},
    {"name": "batteryPercent", "path": "power.battery.percent", "type": "u8"},
    {"name": "charging", "path": "power.battery.charging", "type": "u8"},
    {"name": "usb", "path": "power.usb.present", "type": "u8"},
    {"name": "usbMv", "path": "power.usb.voltageMv", "type": "u16"},
    {"name": "systemMv", "path": "power.systemVoltageMv", "type": "u16"},
    {"name": "pmuTemperature", "path": "power.pmu.temperatureC", "type": "i16", "scale": 10},
    {"name": "time", "path": "$time", "type": "u32"}]},
  {"id": "system", "name": "System and link", "fPort": 18, "enabled": false,
   "source": {"type": "interval", "interval": 3600},
   "fields": [
    {"name": "uptime", "path": "$uptime", "type": "u32"},
    {"name": "heapFree", "path": "system.memory.heap.free", "type": "u16", "scale": 0.01},
    {"name": "rssi", "path": "lora.lastDownlink.rssi", "type": "i16", "scale": 10},
    {"name": "snr", "path": "lora.lastDownlink.snr", "type": "i8", "scale": 4},
    {"name": "linkMargin", "path": "lora.linkCheck.last.margin", "type": "u8"},
    {"name": "gateways", "path": "lora.linkCheck.last.gateways", "type": "u8"},
    {"name": "wifiClients", "path": "system.wifi.ap.clients", "type": "u8"},
    {"name": "time", "path": "$time", "type": "u32"}]},
  {"id": "tracer", "name": "EPEver Tracer (Tasmota)", "fPort": 12, "enabled": true,
   "source": {"type": "mqtt", "topic": "stat/TRACER/STATUS8", "root": "StatusSNS", "minInterval": 300},
   "fields": [
    {"name": "batteryTemperature", "path": "TRACER.batteryTemperature", "type": "i16", "scale": 10},
    {"name": "batterySoc", "path": "TRACER.batterySoc", "type": "u8"},
    {"name": "batteryVoltage", "path": "TRACER.batteryVoltage", "type": "u16", "scale": 100},
    {"name": "batteryCurrent", "path": "TRACER.batteryCurrent", "type": "i16", "scale": 100},
    {"name": "pvVoltage", "path": "TRACER.pvVoltage", "type": "u16", "scale": 100},
    {"name": "pvCurrent", "path": "TRACER.pvCurrent", "type": "u16", "scale": 100},
    {"name": "pvPower", "path": "TRACER.pvPower", "type": "u16", "scale": 10},
    {"name": "loadVoltage", "path": "TRACER.loadVoltage", "type": "u16", "scale": 100},
    {"name": "loadCurrent", "path": "TRACER.loadCurrent", "type": "u16", "scale": 100},
    {"name": "loadPower", "path": "TRACER.loadPower", "type": "u16", "scale": 10},
    {"name": "consumptionDay", "path": "TRACER.consumptionDay", "type": "u16", "scale": 100},
    {"name": "consumptionSum", "path": "TRACER.consumptionSum", "type": "u32", "scale": 100},
    {"name": "productionSum", "path": "TRACER.productionSum", "type": "u32", "scale": 100},
    {"name": "batteryMaxVoltage", "path": "TRACER.batteryMaxVoltage", "type": "u16", "scale": 100},
    {"name": "time", "path": "$time", "type": "u32"}]},
  {"id": "meter", "name": "Meter (Tasmota)", "fPort": 13, "enabled": false,
   "source": {"type": "mqtt", "topic": "stat/METER/STATUS8", "root": "StatusSNS", "minInterval": 300},
   "fields": [
    {"name": "batteryMv", "path": "ANALOG.Range", "type": "u16"},
    {"name": "power", "path": "meter.power", "type": "i32", "scale": 10},
    {"name": "consumption", "path": "meter.consumption", "type": "u32", "scale": 100},
    {"name": "time", "path": "$time", "type": "u32"}]},
  {"id": "co2", "name": "CO2 sensor (Tasmota)", "fPort": 14, "enabled": true,
   "source": {"type": "mqtt", "topic": "stat/CO2/STATUS8", "root": "StatusSNS", "minInterval": 300},
   "fields": [
    {"name": "co2", "path": "S8.CarbonDioxide", "type": "u16"},
    {"name": "illuminance", "path": "ANALOG.Illuminance", "type": "u16"},
    {"name": "time", "path": "$time", "type": "u32"}]},
  {"id": "coolbox", "name": "Coolbox (Tasmota)", "fPort": 16, "enabled": true,
   "source": {"type": "mqtt", "topic": "stat/COOLBOX/STATUS8", "root": "StatusSNS", "minInterval": 300},
   "fields": [
    {"name": "inflowTemperature", "path": "ANALOG.Temperature1", "type": "i16", "scale": 100},
    {"name": "outflowTemperature", "path": "ANALOG.Temperature2", "type": "i16", "scale": 100},
    {"name": "flowCounter", "path": "COUNTER.C1", "type": "u32"},
    {"name": "tec1Current", "path": "ANALOG.Range3", "type": "u16"},
    {"name": "tec2Current", "path": "ANALOG.Range4", "type": "u16"},
    {"name": "waterTemperature", "path": "DS18B20.Temperature", "type": "i16", "scale": 100},
    {"name": "airTemperature", "path": "AM2301.Temperature", "type": "i16", "scale": 100},
    {"name": "humidity", "path": "AM2301.Humidity", "type": "u16", "scale": 10},
    {"name": "time", "path": "$time", "type": "u32"}]}
])json";
