# ttn-node

ESP32 firmware that keeps a group of local devices (mostly [Tasmota](https://tasmota.github.io/)
nodes) connected to [The Things Network](https://www.thethingsnetwork.org/) without internet:
the node runs a WiFi access point and an MQTT broker for the local devices and forwards their
data over **LoRaWAN** (EU868, OTAA). Time comes from GPS or the network, and a web UI shows and
configures everything.

```
Tasmota nodes ──MQTT──▶ ttn-node ──LoRaWAN──▶ TTN
   (WiFi AP)        broker, web UI, GPS     ◀── downlinks
```

## Supported boards

| env (`platformio.ini`) | Board | Radio | Extras |
|---|---|---|---|
| `tbeam` | TTGO T-Beam (v1.x) | SX1276 | AXP192/AXP2101 PMU, GPS (NEO-6M), SSD1306 |
| `tbeam-1w` | LilyGO T-Beam 1W (ESP32-S3) | SX1262 + 1 W PA + LNA | GPS (L76K), SH1106, 16 MB flash, 8 MB PSRAM |
| `heltec-wireless-paper` | Heltec Wireless Paper (ESP32-S3) | SX1262 | 2.13" e-paper (panel per board revision: `EPAPER_PANEL`), 8 MB flash |
| `ttgo-lora32-v2` | TTGO LoRa32 v2.0 | SX1276 | SSD1306, DS1307 RTC (DIO1 must be wired to GPIO33) |
| `lopy` | Pycom LoPy (LoPy4: add `-D RADIO_SX1276`) | SX1272 | – |
| `lolin_d32` | WEMOS LOLIN D32 | – | web/MQTT development only, LoRaWAN disabled |

All boards share one platform (pioarduino 55.03.39 = Arduino-ESP32 3.3.9 / ESP-IDF 5.5) and
one library set. Everything board-specific lives in `src/boards/<env>/`, see
[Adding a board](#adding-a-board).

> **T-Beam 1W:** never transmit without an antenna – it can destroy the power amplifier.
> The firmware drives the SX1262 10 dB below the LoRaWAN EIRP target so that the PA output
> stays near the EU868 limit (`TX_PA_GAIN_DB`). At that legal power the link budget is
> correspondingly smaller than with the board's full 1 W.

## Getting started

1. **Keys and defaults:** copy `keyfiles/lorawan-keys_example.h` to `keyfiles/lorawan-keys.h`
   (gitignored) and fill in the OTAA values exactly as the TTN console shows them (msb).
   Optional: access point password, home WiFi (station mode), MQTT prefix, admin password.
   Everything in this file is only a default – it can be changed later in the web UI.
   Several boards on one desk: give each board env its own TTN device in
   `keyfiles/lorawan-keys-<env>.h` (e.g. `lorawan-keys-ttgo-lora32-v2.h`, also gitignored);
   it is used instead of `lorawan-keys.h` when present. Keys saved in the web UI (NVS) still
   take precedence over both.
2. **Firmware:** `pio run -e <env> -t upload`
3. **Web UI:** `pio run -e <env> -t uploadfs` – builds `web/` with npm (Node.js needed) into
   `data/` and flashes it to LittleFS.
4. Connect to the access point (default `LUDWIG`). Its password is generated on first boot and
   shown on the display and the serial console (unless `WIFI_PASSWORD` is set). Open
   http://192.168.4.1 and set an admin password under Settings → Authentication; until then the
   device is in setup mode (see [Security](#security)). After that the UI is also reachable over
   station mode at `http://<hostname>.local`.

TTN device settings: frequency plan `EU_863_870_TTN`, LoRaWAN 1.0.x or 1.1. The node stores its
DevNonce counter and session in flash; after erasing the flash or changing keys, reset the used
DevNonces of the device in the TTN console.

### Adding a board

A board is one folder in `src/boards/` with two files; `include/board.h` describes the interface.

- `board-config.h` – macros only: `DEVICEID_DEFAULT`, pins (`BOARD_LORA_NSS`, …) and what
  the board has (`HAS_GPS` + `GPS_RX`/`GPS_TX`, `HAS_AXP_PMU`, `BATTERY_ADC_PIN`,
  `BOARD_LED_PIN`, `USE_EPAPER`, `NO_RADIO`).
- `board.cpp` – the RadioLib module, the display, `boardInit()` (power rails, buses, sets
  `radio`) and `boardRadioBegin()` (TCXO, RF switch, external PA). Start from the closest
  existing board: `ttgo-lora32-v2` for an SX127x, `heltec-wireless-paper` for an SX126x.

Then add an env to `platformio.ini`:

```ini
[env:my-board]
board = <platformio board>
build_flags =
	${env.build_flags}
	-I src/boards/my-board
	-D USE_DISPLAY
build_src_filter = ${env.build_src_filter} +<boards/my-board/>
```

The region is not a board property: `LORAWAN_REGION` (RadioLib band, default `EU868`) and
`LORAWAN_SUBBAND`. Only EU868 is tested; another region also needs matching
`LORAWAN_JOIN_DRS` and `RADIO_INIT_FREQUENCY_KHZ`, and the web UI's data-rate labels and
payload size limits assume EU868.

## Web UI

Single page (Alpine.js + Tailwind, ~30 KB gzipped, served from LittleFS):

- **LoRaWAN** – session, data rate, frame counters, last downlink, link check, event log, last
  uplinks decoded with the payload definitions; send an uplink, rejoin.
- **GPS** – fix, position, satellites, built-in map of Europe (works without internet): zoom
  and pan (wheel, pinch, drag), towns, rivers and lakes when zoomed in, roads and built-up
  areas from ~400 km across. The detail layers are only downloaded when first needed.
- **MQTT** – explorer for the device's broker (topic tree, values, history, publish), modelled
  on [MQTT-Explorer](https://github.com/thomasnordquist/MQTT-Explorer).
- **Payloads** – edit the uplink payload definitions (source, fields, types, scaling), preview
  the encoding with current or pasted data, send one now, export the TTN uplink formatter.
- **System** – chip, uptime, WiFi, memory, power (source, battery, USB input, PMU, power rails;
  boards with a power management chip), tasks, registered clients, set the clock. A battery
  badge in the header shows the charge on every tab.
- **Settings** – WiFi, LoRaWAN, MQTT and authentication (stored in NVS, apply without
  reflashing).

Development: `cd web && BOARD=http://<device-ip> npm start` (dev server on :3000, API proxied to
the board) or `npm run build && python3 scripts/mock-api.py build` (mocked API, no board).
The Europe map is generated by `node scripts/build-europe-map.js` (Natural Earth, public domain;
the 1:10m source layers are downloaded once into `web/.cache/`, the generated files are committed).

## REST API

All endpoints are under `/api`. Every document carries `time` (UTC seconds, `null` while the
clock is not set) and `uptimeMs` (ms since boot); unknown values are `null`. Errors:
`{"ok": false, "error": "..."}`. Every endpoint except the first three needs a login (see
[Security](#security)); scripts use HTTP Basic: `curl -u admin:<password> http://<ip>/api/status`.

| Method | Path | |
|---|---|---|
| GET | `/api/session` | `{authEnabled, authenticated, access, setup, apSsid}` – public |
| POST | `/api/login` | `{user, password}` → session cookie (`HttpOnly`, `SameSite=Strict`) – public |
| POST | `/api/logout` | drop the session – public |
| GET | `/api/status` | `{time, uptimeMs, lora, gps, power, system, payloads, tasks, registry}` |
| GET | `/api/status/lora` \| `gps` \| `power` \| `payloads` \| `system` \| `tasks` \| `registry` | one section (`gps`/`power` are `null` on boards without them) |
| GET | `/api/lora/uplinks` \| `downlinks` | last 10: `{items: [{fPort, bytes[], uptimeMs, time}]}` |
| POST | `/api/lora/uplink` | `{fPort, hex}` – queue an uplink |
| POST | `/api/lora/rejoin` | forget the session and join again |
| GET / POST | `/api/payloads` | payload definitions `{payloads[], defaults, limits, sources}` / replace all `{payloads[]}` |
| POST | `/api/payloads/defaults` | back to the built-in definitions |
| POST | `/api/payloads/test` | `{payload, input?, send?}` – encode a (possibly unsaved) definition → `{input, values, bytes[], size}`; without `input` the source's current data is used |
| GET / POST | `/api/config` | settings (secrets only as "set" flags; never the password or its hash) / partial update `{wifi, lora, mqtt, auth}` |
| POST | `/api/time` | `{time}` – set the clock (UTC seconds) |
| POST | `/api/reboot` | |

### Power status

Boards with a power management chip (T-Beam: AXP192 or AXP2101) report `power`; the PMU is
read every 10 s by the status task (`POWER_UPDATE_S`):

```json
{"source": "usb", "pmu": {"model": "AXP2101", "temperatureC": 31.5},
 "usb": {"present": true, "voltageMv": 4894}, "systemVoltageMv": 4885,
 "battery": {"present": true, "voltageMv": 3948, "percent": 72, "charging": true,
             "discharging": false, "chargeState": "constant-current", "warning": null},
 "rails": [{"name": "ALDO2", "enabled": true, "voltageMv": 3300, "use": "LoRa"}],
 "updatedMs": 99000}
```

`chargeState` (AXP2101 only): `trickle`, `pre-charge`, `constant-current`, `constant-voltage`,
`done`, `not-charging`. `warning`: `null`, `implausible-voltage` (reading above the Li-ion
maximum: the PMU measures its charger output, the cell is disconnected - protection tripped,
bad contact - or missing) or `deeply-discharged` (below 3.0 V: replace, don't recharge).
`percent` is `null` until the PMU has learnt the battery (after a full
charge/discharge cycle) or when it is out of range.

## MQTT

Broker on the device: TCP **1883**, WebSocket **8080**. Published by the device
(`<prefix>` is a setting, default `ludwig`):

| Topic | Payload |
|---|---|
| `<prefix>/status/lora` \| `gps` \| `power` \| `payloads` \| `system` \| `tasks` \| `registry` | same as the REST status documents, every status interval and when a client connects |
| `<prefix>/lora/event` | `{uptimeMs, time, event, state}` |
| `<prefix>/lora/uplink`, `<prefix>/lora/downlink` | `{fPort, bytes[], uptimeMs, time}` |
| `cmnd/<tasmota-topic>/time` | UTC epoch, every 180 s to registered Tasmota nodes |

Subscribed: all topics (`#`). `tasmota/discovery/+/config` feeds the Tasmota registry; any
other message (up to 2 KB) goes to the payload definitions with an MQTT source.

## Security

**Admin password.** One user (default `admin`) and password protect the REST API and the MQTT
broker (TCP and WebSocket); the static UI files are public. The device stores only a salted hash:
PBKDF2-HMAC-SHA256 (mbedTLS), 16-byte random salt, record
`pbkdf2-sha256$<iterations>$<salt>$<hash>` in NVS. The iteration count is calibrated on the
chip at the first hash to ~250 ms per check (logged on the serial console; fix it with
`-D AUTH_PBKDF2_ITERATIONS=<n>`). Once a user/password pair has been verified, the device keeps an
HMAC of it under a random per-boot key in RAM, so repeated MQTT connects and Basic requests are
fast. Comparisons are constant-time. The browser logs in once (`POST /api/login`) and then uses a
random session cookie (RAM only, 12 h idle timeout, all sessions end when the password changes);
scripts send HTTP Basic with every request. MQTT clients such as Tasmota nodes need the same
credentials.

**Setup mode.** Until a password is set, the API only answers clients on the device's own
access point (403 `{setup: true}` on the station network), and the MQTT broker accepts no
clients. Removing the password in Settings returns to setup mode.

**Access point.** WPA2 with a random 12-character password generated on first boot and stored
in NVS (shown on the display and printed on the serial console at every boot until it is
changed), unless `WIFI_PASSWORD` is set. An open access point is only possible by choosing it
explicitly in Settings → WiFi. Physical access (display, serial console, flash) is trusted.

**Updating boards that ran earlier firmware** (no flash erase needed):
- A plaintext admin password saved in NVS is hashed on the first boot and the plaintext deleted.
- Boards without an admin password come up in **setup mode**: REST and MQTT over the station
  network stop working until a password is set. Either connect to the access point and set it
  in Settings → Authentication, or put `#define AUTH_PASSWORD "<password>"` (and optionally
  `AUTH_USER`) into the board's keyfile before flashing; it is hashed into NVS on the first boot
  and only applies while no password is stored. Then add `-u admin:<password>` to scripts.
- The access point gets a generated password unless one was set before (earlier firmware stored
  the open default the same way as an explicit choice). It is on the display/serial console;
  re-select "open access point" in Settings → WiFi to keep it open.
- Browsers: the old HTTP Digest dialog is replaced by the UI's login form.

**TLS (not implemented).** The web server is plain HTTP, so the password crosses the network in
clear text at login and with every Basic request, and the session cookie can be sniffed. Use a
WPA2 network you trust (the access point is WPA2 by default). Assessment for HTTPS on these
boards:
- ESPAsyncWebServer/AsyncTCP have no TLS server on the ESP32. HTTPS would mean a second server:
  ESP-IDF's `esp_https_server` (included in the precompiled Arduino-ESP32 libs, mbedTLS is
  already linked for the hash) for the API, or moving the whole UI to it.
- RAM: each TLS connection needs ~35–45 KB heap: the precompiled libs fix
  `MBEDTLS_SSL_MAX_CONTENT_LEN` at 16 KB with static buffers (16 KB in + 16 KB out) plus the
  handshake. With the free heap of a running node (System tab, on the order of 100–150 KB) that
  allows 2–3 parallel browser connections next to WiFi, the web server and MQTT. A handshake with ECDSA P-256 takes roughly 0.5–1 s on an ESP32.
- Flash: estimated +50–100 KB (TLS server code paths, certificate handling, the second server);
  the 2.25 MB app partition (4 MB boards) has ~0.9 MB free, so flash is not the constraint.
- The device can only use a self-signed certificate (no public name; `.local` and IP
  addresses), so browsers warn on every new device unless a local CA is installed, and the
  captive portal does not work over HTTPS. MQTT over TLS (8883) would need a TLS socket server, which Arduino-ESP32 does not provide.
- Recommendation: do not add TLS to the device for now. Keep plain HTTP on a WPA2 network with
  the hashed password and session cookie. Where remote access or untrusted networks matter, put a
  TLS-terminating reverse proxy (e.g. Caddy, nginx, Home Assistant) in front of the station-mode
  address. Revisit if the UI moves to `esp_https_server` for other reasons.

**Limits.** No rate limit beyond the cost of PBKDF2 (~4 guesses per second); use a long
password. Passwords in a keyfile (`AUTH_PASSWORD`, `WIFI_PASSWORD`) end up in the firmware image.
NVS is not encrypted: the WiFi passwords and LoRaWAN keys are readable with flash access, and a
migrated plaintext admin password stays in flash as an erased NVS entry until the page is
reused (erase the flash if that matters).

## LoRaWAN

- [RadioLib](https://github.com/jgromes/RadioLib) 8.0.0, one FreeRTOS task owns the radio.
- OTAA join with data-rate back-off (DR5 → DR3 → DR1 → DR0) and duty-cycle-aware retries;
  DevNonces and the session persist in NVS (namespace `ttn-node`).
- Link check every N uplinks (setting) with automatic rejoin after M unanswered checks;
  network time (DeviceTimeReq) while the clock is not set.
- Rx windows get 60 ms extra padding (`LORAWAN_SCAN_GUARD_A`): downlinks via the TTN gateway
  used for testing arrive ~28 ms after the nominal time, and RadioLib 8 keeps SF7–SF9 windows
  open for only ~6 symbols.
- Workarounds for RadioLib 8.0.0 (`include/radiolib-node.h`): SX127x boards also wake on DIO1
  (RxTimeout), otherwise an empty Rx1 window at SF10–12 overlaps Rx2; the session is saved again
  after a join (fixed upstream after 8.0.0, #1960), otherwise a reboot before the first uplink
  forces a new join.

## Uplink payloads

What is sent is configured at runtime (web UI > Payloads, `/api/payloads`; stored in NVS, so a
LittleFS upload keeps it). Each definition has an fPort, a source and a list of fields:

```json
{ "id": "tracer", "name": "EPEver Tracer", "fPort": 12, "enabled": true,
  "source": { "type": "mqtt", "topic": "stat/TRACER/STATUS8", "root": "StatusSNS", "minInterval": 300 },
  "fields": [
    { "name": "batteryVoltage", "path": "TRACER.batteryVoltage", "type": "u16", "scale": 100 },
    { "name": "time", "path": "$time", "type": "u32" } ] }
```

| Source | Sends |
|---|---|
| `mqtt` | when a message arrives on `topic` (`+`/`#` wildcards); paths inside `root` if present; the newest message wins, at most every `minInterval` s |
| `gps` | every `interval` s while there is a fix outside the geofences |
| `interval` | every `interval` s |

Paths of `gps`/`interval` sources refer to the status document `{gps, power, system, lora}`
(as in `GET /api/status`, e.g. `power.battery.voltageMv`). `$time` (UTC, 0 = clock not set),
`$counter` and `$uptime` are filled in by the device.

Fields are packed little endian without padding. Integer types `u8 i8 u16 i16 u32 i32` carry
`round((value − offset) × scale)`, clamped to the type; the type's largest value means "no
value" (missing, `null` or not a number) and decodes to `null`. `f32`/`f64` use NaN for that.
Limits: 16 definitions, 32 fields, 222 bytes (EU868: ≤ 51 bytes fit every data rate, ≤ 115
bytes need DR3+).

Built-in defaults (`include/default-payloads.h`): GPS position (fPort 15, 18 bytes), power and
battery (17, off), system and link (18, off), and the Tasmota nodes TRACER (12), METER (13, off),
CO2 (14) and COOLBOX (16).

Pending payloads are sent one per uplink interval (Settings > LoRaWAN), the longest waiting
first; uplinks queued by hand (web UI, API) go first.

The codec (`payload-formatters/src/codec.js`) decodes uplinks in the web UI and generates the
TTN uplink formatter (web UI > Payloads > TTN formatter; paste it into the TTN console after
every change). Tests: `cd payload-formatters && npm test`. The firmware encoder
(`src/payloads.cpp`) follows the same rules; the preview in the web UI compares both.

## Architecture

| Task | Job |
|---|---|
| RadioLib | join, uplink queue → `sendReceive`, downlinks → downlink queue, link check |
| Handle Downlink | downlinks → MQTT, commands on fPort 100 (`0xC1` + epoch = set time) |
| MQTT | PicoMQTT broker loop |
| GPS | NMEA parsing, clock sync |
| Status | WiFi client registry, MQTT status, Tasmota time sync, due gps/interval payloads |

`uplinkQueue` (manual uplinks) / `downlinkQueue` carry `linkMessage *`; the consumer frees
them. When `uplinkQueue` is empty the RadioLib task takes the next pending payload
(`payloadsTakeUplink`).

## Open todos

- [ ] Retry failed uplinks on temporary errors (they are dropped today).
- [ ] Poll registered Tasmota nodes with `STATUS 8` on a schedule instead of relying on
      rules/teleperiod on each node.
- [ ] Suggest payload definitions from messages seen on the broker (sensor detection).
- [ ] Push the generated formatter to TTN from the web UI (needs an API key on the device).
- [ ] Minimum distance before a GPS uplink (`DISTANCE MOVED`).
- [ ] Confirm downlinks at application level (RadioLib already ACKs confirmed downlinks).
- [ ] OTA updates: the 4 MB layout has no second app slot; with the small web UI two slots
      would fit again.
- [ ] Drop the RadioLib 8.0.0 workarounds once fixed upstream (#1960 is merged after 8.0.0;
      SX127x DIO1 RxTimeout is not reported yet).
- [ ] TLS: not on the device for now (see [Security](#security)); revisit with `esp_https_server`.
- [ ] Verify on air: link check / rejoin, GPS clock sync and position uplink (T-Beam 1W).
- [ ] Add a LICENSE file (`web/LICENSE` belongs to the former TailAdmin template).

Done from the earlier list: hashed admin password (PBKDF2) with secure defaults (generated AP
password, setup mode), RadioLib 8, Tasmota and WiFi client registries, configurable payloads (replace
the C structs; newest message per payload wins), payload formatter export, fPort mapping, GPS time sync, time push to nodes via MQTT,
downlinks and LoRaWAN events forwarded to MQTT, key management, status website (now the web
UI, including GPS map).

## Acknowledgments

- [TTN Mapper T-Beam](https://github.com/bitconnector/ttn_mapper_t-beam) – T-Beam power
  management and GPS
- [LMIC-node](https://github.com/lnlp/LMIC-node) – original board support structure
- [RadioLib](https://github.com/jgromes/RadioLib), [PicoMQTT](https://github.com/mlesniew/PicoMQTT),
  [ESPAsyncWebServer](https://github.com/ESP32Async/ESPAsyncWebServer),
  [mqtt.js](https://github.com/mqttjs/MQTT.js), [Natural Earth](https://www.naturalearthdata.com/)
