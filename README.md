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
| `ttgo-lora32-v2` | TTGO LoRa32 T3 V1.6.1 (v2.1), also v2.0 | SX1276 | SSD1306, DS1307 RTC (v2.0 only: DIO1 must be hand-wired to GPIO33) |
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

Two ways to get the firmware onto a board: the prebuilt images of a
[release](#releases-and-web-flasher) (web flasher, no toolchain needed), or a build from source:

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
4. Connect to the access point (default `LUDWIG`; `conode_dev` for `ttgo-lora32-v2` and
   `lolin_d32`, `LOPY_0002` for `lopy`; open unless a password is set) and open
   http://192.168.4.1 – or, with station mode, `http://<hostname>.local`. Set an admin password
   under Settings → Authentication before joining a shared network (see [Security](#security)).
   WiFi settings saved in the web UI apply at the next reboot ("Reboot now" on the page, which
   lists what happens): the board joins the network, the access point drops for the restart
   (your phone returns to its usual WiFi) and then stays on as a way back. The access point
   keeps its name unless "Access point name" is changed.
5. No keys in the key file? Enter them under Settings → LoRaWAN and reboot; until then the
   board stays silent (see [Without keys](#without-keys)).

### Without keys

A board that has no LoRaWAN keys does not transmit: no join request, no uplink. That is the
state after flashing an image built from the example key file (all zeros) until keys are
entered. "Keys" means: DevEUI not 0 and AppKey not all zeros; with LoRaWAN 1.1 also a NwkKey
that is not all zeros (the JoinEUI may be 0). The check is made once at boot
(`include/lora-keys.h`); the radio is put to sleep and the LoRaWAN task is not started.

- Serial log: `[LoRaWAN] waiting for keys (devEui not set): nothing is transmitted, ...`;
  display: `No LoRaWAN keys`.
- `GET /api/status/lora`: `state` is `waiting_for_keys` (otherwise `joining`, `joined`, or `off`
  without a working radio), `running` is `false`, and `keys: {ready, missing, rebootToJoin}`
  describes the saved settings (`missing`: `devEui`, `appKey` or `nwkKey`); the event log has
  one `waiting_for_keys` entry. `POST /api/lora/uplink` and `/rejoin` answer 409.
- Web UI: a notice on every tab with a button to Settings > LoRaWAN.
- Enter DevEUI and AppKey there (or `POST /api/config`) and reboot: as with every change of
  LoRaWAN credentials the join starts after the reboot. Until then `keys.rebootToJoin` is
  `true` and the notice offers the reboot.
- Setting DevEUI and AppKey back to zeros (API) and rebooting puts a board back into this state;
  a saved session is not used then.

Builds with keys in `keyfiles/lorawan-keys.h` join right after boot, as before.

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

## Releases and web flasher

**Web flasher:** https://ameeuw.github.io/ttn-node/ installs a release from the browser over USB
(Chrome or Edge on a desktop computer, Web Serial). Pick the board and the release, connect, done.
It uses [ESP Web Tools](https://esphome.github.io/esp-web-tools/) and serves the images of the
newest 10 releases.

**Images.** Every [release](https://github.com/ameeuw/ttn-node/releases) carries, per board
(`<env>` as in the table above; released: `tbeam`, `tbeam-1w`, `heltec-wireless-paper`,
`ttgo-lora32-v2`, `lopy`):

| File | Content | Flash at |
|---|---|---|
| `ttn-node-<env>.factory.bin` | bootloader, partition table, otadata, app and web UI in one image | `0x0` |
| `ttn-node-<env>.bin` | app only | app offset (`0x10000`) |
| `ttn-node-<env>.littlefs.bin` | web UI file system | offset of the `spiffs` partition |
| `ttn-node-<env>.json` | offsets, sizes and SHA-256 of all parts | – |
| `sha256sums.txt` | checksums of all files | – |

By hand: `esptool --chip auto write-flash 0x0 ttn-node-<env>.factory.bin`.

**No keys in the images.** Release builds always use `keyfiles/lorawan-keys_example.h`
(all-zero LoRaWAN keys, no WiFi or admin password). After flashing, connect to the access point
(open; `LUDWIG`, on the TTGO LoRa32 `conode_dev`, on the LoPy `LOPY_0002`), open
http://192.168.4.1 and enter the keys of the TTN device under Settings;
then set an access point and an admin password. Until keys are entered the node
[transmits nothing](#without-keys); it joins after the reboot that follows saving the keys, so
attach the antenna before that (T-Beam 1W!).

**Erase or keep the settings.** All settings (LoRaWAN keys and session, WiFi, passwords, payload
definitions) live in the NVS partition; the LittleFS partition holds only the web UI.
- The web flasher writes the parts separately and leaves NVS alone: without "erase device" an
  update keeps all settings and replaces bootloader, partition table, app and web UI. With
  "erase device" everything is lost; reset the used DevNonces of the device in the TTN console
  afterwards. The settings without the keys and passwords can be saved to a file before and
  read back afterwards ([export and import](#export-and-import-settings)).
- The factory image written by hand at `0x0` covers the NVS partition with `0xFF`, so it always
  resets the settings. To update by hand and keep them, write `ttn-node-<env>.bin` and
  `ttn-node-<env>.littlefs.bin` at their offsets (listed in `ttn-node-<env>.json`).

**Cutting a release**

1. Merge what should be released into `develop`; CI must be green.
2. Create a GitHub release with a new tag `vMAJOR.MINOR.PATCH` (e.g. `v1.0.0`; mark betas as
   pre-release) on `develop` and publish it: `gh release create v1.0.0 --target develop --generate-notes`.
3. The *Release* workflow builds all boards with the tag as firmware version (shown in the web UI
   under System and in `/api/status/system` as `firmware.version`) and attaches the images.
4. The *Web flasher* workflow then rebuilds the Pages site with the new release.

A manual run of the *Release* workflow is a dry run: the images are only stored as workflow
artifacts. The same images are built for every pull request (*CI*). Locally:

```
TTN_NODE_RELEASE=1 TTN_NODE_VERSION=v1.0.0 pio run -e tbeam
TTN_NODE_RELEASE=1 TTN_NODE_VERSION=v1.0.0 pio run -e tbeam -t buildfs
TTN_NODE_RELEASE=1 TTN_NODE_VERSION=v1.0.0 pio run -e tbeam -t release     # -> dist/
```

**Board features and pictures on the flasher page.** The feature chips of a board (radio chip,
GPS, PMU, battery, display, PSRAM ...) are deduced at build time, not typed by hand: the
`release` target preprocesses `release/features-probe.h` and the board's `board.cpp` with all
flags of the environment (the `-D` flags of `platformio.ini` and of the PlatformIO board
definition, and the macros of `board-config.h`) and writes the list into
`ttn-node-<env>.json`, so every release shows the features its images were built with.
`release/features-probe.h` lists only what the firmware really uses (a `BOARD_SD_CS` or
`BOARD_FAN` pin alone is not a feature); a new capability macro gets a line there and a label in
`release/features.py`. An empty list or a board without a radio chip fails the build.
`summary` and `notes` in `release/boards.json` hold only what cannot be deduced.

A picture of a board is optional: put it into `release/site/boards/` as `<env>.webp` (or
`.jpg`, `.png`, `.svg`) and reference it in `release/boards.json`:
`"image": "boards/tbeam.webp", "imageAlt": "TTGO T-Beam, top view"`. Recommended: 640 × 400
pixels (8:5, shown at up to 320 × 200), board centred on a plain or transparent background,
WebP or JPEG below 60 KB. Other aspect ratios are fitted, not cropped. Without a picture the
card shows a placeholder. Use only your own photos or images whose licence allows it.

**One-time repository setup** (owner): Settings → Pages → Build and deployment → Source:
**GitHub Actions**. Without it the *Web flasher* workflow fails at the deploy step.

Files: `release/boards.json` (released boards, texts of the flasher), `release/pio_release.py`
(`release` target), `release/features-probe.h` and `release/features.py` (feature deduction;
tests: `python3 -m unittest discover -s release`), `release/pages_build.py` and `release/site/`
(flasher page),
`.github/workflows/` (`ci.yml`, `build.yml`, `release.yml`, `pages.yml`). To release another
board, add it to `release/boards.json`.

## Web UI

Single page (Alpine.js + Tailwind, ~30 KB gzipped, served from LittleFS):

- **LoRaWAN** – session, data rate, frame counters, last downlink, link check, event log, last
  uplinks decoded with the payload definitions; send an uplink, rejoin.
- **GPS** – fix, position, satellites, built-in map of Europe (works without internet): zoom
  and pan (wheel, pinch, drag), towns, rivers and lakes when zoomed in, roads and built-up
  areas from ~400 km across. The detail layers are only downloaded when first needed.
- **MQTT** – explorer for the device's broker (topic tree, values, history, publish), modelled
  on [MQTT-Explorer](https://github.com/thomasnordquist/MQTT-Explorer).
- **Payloads** – edit the uplink payload definitions (source, fields, types, scaling), add
  fields from the sensors detected on the broker, preview the encoding with current or pasted
  data, send one now, export the TTN uplink formatter.
- **System** – chip, uptime, WiFi, memory, power (source, battery, USB input, PMU, power rails;
  boards with a power management chip), tasks, registered clients, set the clock. A battery
  badge in the header shows the charge on every tab.
- **Settings** – WiFi, LoRaWAN, MQTT, GPS (minimum distance, heartbeat) and authentication
  (stored in NVS, apply without reflashing); [export and import](#export-and-import-settings)
  of the settings as a file.

Development: `cd web && BOARD=http://<device-ip> npm start` (dev server on :3000, API proxied to
the board) or `npm run build && python3 scripts/mock-api.py build` (mocked API, no board).
The Europe map is generated by `node scripts/build-europe-map.js` (Natural Earth, public domain;
the 1:10m source layers are downloaded once into `web/.cache/`, the generated files are committed).

### Export and import settings

Settings → *Export and import settings* saves the settings of a board as one JSON file and reads
such a file back, for example around a flash with "erase device" (which clears the NVS partition),
or to set up a second board like the first.

```json
{
  "format": "ttn-node-settings",
  "formatVersion": "1.1",
  "exportedAt": "2026-12-16T21:30:00Z",
  "source": { "firmware": "v0.1.1", "env": "ttgo-lora32-v2", "hostname": "node-1", "mac": "AA:BB:CC:00:00:01" },
  "note": "Keys and passwords are not in this file: ...",
  "secrets": { "appKey": true, "nwkKey": false, "staPassword": true, "apPassword": false, "adminPassword": true },
  "sections": {
    "identity": { "hostname": "node-1", "apSsid": "conode_dev", "joinEui": "0000000000000000", "devEui": "70B3D57ED0000001" },
    "wifi": { "staSsid": "home", "apChannel": 6 },
    "lora": { "uplinkInterval": 60, "adr": true, "singleChannel": false, "linkCheckEvery": 10, "linkCheckMaxFailures": 3 },
    "gps": { "minDistance": 0, "maxSilence": 3600 },
    "mqtt": { "prefix": "ludwig", "statusInterval": 30, "auth": false },
    "payloads": [ { "id": "gps", "fPort": 10, "enabled": true, "source": { "type": "gps", "interval": 180 }, "fields": [ ... ] } ],
    "payloadDefaults": false,
    "auth": { "user": "admin" }
  }
}
```

**In the file:** everything Settings and the Payloads tab store, grouped as above. DevEUI and
JoinEUI are identifiers, not secrets (the API shows them too); so is the MAC address under
`source`, which only tells the import whether the file comes from the same board.

**Never in the file:** the LoRaWAN AppKey and NwkKey, the LoRaWAN session and DevNonce/JoinNonce
counters, the WiFi and access point passwords, the admin password and its hash (also the MQTT
login, which uses the admin password). The device has no endpoint that returns them; `secrets`
only records which of them were set on the source board.

**Import:** choose the file (or paste it as text) and the page shows, per section, what would
change on this board. Tick the sections to take over and apply them; each section is one request
to the endpoint the Settings or Payloads tab uses, so the board checks every value as usual and
reports per section *applied*, *skipped* or *failed* with its reason. A section the board refuses
(for example payload definitions larger than it can store) keeps its previous settings; the other
sections are still applied. `payloads` replaces the whole list.

`payloadDefaults: true` records that the board used the built-in payload definitions. The list
is in the file all the same, to be read; an import of such a file does not store it but puts the
board back on its built-in definitions (as Payloads → *Reset to defaults* does), so the board
keeps following the definitions of its firmware. A board that already uses them is not changed.
With `false`, or in a file of format 1.0, which has no such entry, the list is stored.

- A file from another board type (`source.env`) or another board (`source.mac`) gets a warning,
  and `identity` is not ticked: two boards must not share a DevEUI. `gps` is not ticked on a
  board without GPS. Pins, display and radio type are part of the firmware build, not settings,
  so there is nothing board-specific beyond that.
- Sections and settings the firmware does not know are ignored and named on the page, as are keys
  or passwords in a hand-edited file. A file without the `"format": "ttn-node-settings"` marker
  or with a newer major `formatVersion` is refused.
- Keys and passwords stored on the board are neither cleared nor overwritten. After the import
  the page lists what still has to be entered by hand **on this board**: the AppKey (and NwkKey
  for LoRaWAN 1.1) if the source board had one and this one has none, or if the DevEUI/JoinEUI
  changed; the WiFi password if the network to join changed or has no password stored; the access
  point password and the admin password (and with it the MQTT login) if the source board had
  them and this one does not. Enter them before the reboot the page offers.

The file logic is in `web/src/js/settings-file.js`, tested with `node --test web/test/settings-file.test.js`.

## REST API

All endpoints are under `/api`. Every document carries `time` (UTC seconds, `null` while the
clock is not set) and `uptimeMs` (ms since boot); unknown values are `null`. Errors:
`{"ok": false, "error": "..."}`; 503 with such a body means the board had too little free
memory for the answer (try again). Once an admin password is set, every endpoint except the first
three needs a login (see [Security](#security)); scripts use HTTP Basic: `curl -u admin:<password> http://<ip>/api/status`.

| Method | Path | |
|---|---|---|
| GET | `/api/session` | `{authEnabled, authenticated, access}` – public |
| POST | `/api/login` | `{user, password}` → session cookie (`HttpOnly`, `SameSite=Strict`) – public |
| POST | `/api/logout` | drop the session – public |
| GET | `/api/status` | `{time, uptimeMs, lora, gps, power, system, payloads, tasks, registry}` |
| GET | `/api/status/lora` \| `gps` \| `power` \| `payloads` \| `system` \| `tasks` \| `registry` | one section (`gps`/`power` are `null` on boards without them) |
| GET | `/api/lora/uplinks` \| `downlinks` | last 10: `{items: [{fPort, bytes[], uptimeMs, time}]}` |
| POST | `/api/lora/uplink` | `{fPort, hex}` – queue an uplink |
| POST | `/api/lora/rejoin` | forget the session and join again |
| GET / POST | `/api/payloads` | payload definitions `{payloads[], defaults, limits, sources}` / replace all `{payloads[]}` |
| GET | `/api/payloads/suggestions` | [sensor detection](#sensor-detection): `{timeoutS, overflow, suggestions: [{source, uptimeMs, fields[]}]}` |
| POST | `/api/payloads/defaults` | back to the built-in definitions |
| POST | `/api/payloads/test` | `{payload, input?, send?}` – encode a (possibly unsaved) definition → `{input, values, bytes[], size}`; without `input` the source's current data is used |
| GET / POST | `/api/config` | settings (secrets only as "set" flags; never the password or its hash) / partial update `{wifi, lora, mqtt, auth, gps}`; 400 = invalid field, 507 = writing to the settings storage failed |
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

Defaults favour first-time setup: whoever has the device in hand controls it. Without an admin
password the access point is open (unless `WIFI_PASSWORD` or a password in Settings → WiFi is
set), and the web UI and API are open on every interface, as in earlier firmware; the UI shows a
warning banner and the serial console a warning at boot. Set a password before the node joins a
network that others use.

**Admin password** (Settings → Authentication, or `AUTH_PASSWORD` in the keyfile). Once set,
every `/api` route needs a login; the static UI files stay public. The device stores only a
salted hash: PBKDF2-HMAC-SHA256 (mbedTLS), 16-byte random salt, record
`pbkdf2-sha256$<iterations>$<salt>$<hash>` in NVS. The iteration count is calibrated on the chip
at the first hash to ~250 ms per check (logged on the serial console; fix it with
`-D AUTH_PBKDF2_ITERATIONS=<n>`). A verified user/password pair is remembered as an HMAC under a
random per-boot key in RAM, so repeated MQTT connects and Basic requests are fast. Comparisons
are constant-time; `/api/config` reports only `auth.enabled`, never the password or the hash. The
browser logs in once (`POST /api/login`) and then uses a random session cookie (`HttpOnly`,
`SameSite=Strict`, RAM only, 12 h idle timeout, all sessions end when the password changes);
scripts send HTTP Basic with every request (`curl -u admin:<password>`). Removing the password
returns to open access.

**MQTT login** (Settings → MQTT → "require login", or `-D MQTT_AUTH=true`): off by default, so
Tasmota nodes and other clients connect without credentials. When on, clients log in with the
admin user and password (no separate MQTT credential: one password to manage, same hash). It
needs an admin password and turns off when the password is removed.

**Updating boards that ran earlier firmware** (no flash erase, no keyfile change needed): a
plaintext admin password saved in NVS is hashed on the first boot and the plaintext entry
deleted. Boards without a password stay open as before; the access point keeps its setting.
Browsers see the UI's login form instead of the old HTTP Digest dialog.

**TLS (not implemented).** The web server is plain HTTP, so the password crosses the network in
clear text at login and with every Basic request, and the session cookie can be sniffed. Use a
WPA2 network you trust (give the access point a password once set up). Assessment for HTTPS on these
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
  DevNonces and the session persist in NVS (namespace `ttn-node`). No join and no other
  transmission [without keys](#without-keys).
- Link check every N uplinks (setting) with automatic rejoin after M unanswered checks;
  network time (DeviceTimeReq) while the clock is not set.
- Rx windows get 60 ms extra padding (`LORAWAN_SCAN_GUARD_A`): downlinks via the TTN gateway
  used for testing arrive ~28 ms after the nominal time, and RadioLib 8 keeps SF7–SF9 windows
  open for only ~6 symbols.
- The region's duty cycle is enforced, see [Duty cycle](#duty-cycle).
- Failed uplinks are retried when the error is temporary, see [Uplink retries](#uplink-retries).
- Workarounds for RadioLib 8.0.0 (`include/radiolib-node.h`): SX127x boards also wake on DIO1
  (RxTimeout), otherwise an empty Rx1 window at SF10–12 overlaps Rx2; the session is saved again
  after a join (fixed upstream after 8.0.0, #1960), otherwise a reboot before the first uplink
  forces a new join.

### Duty cycle

RadioLib's duty-cycle enforcement is on (`setDutyCycle`), with the limit of the region: 1 % in
EU868 (RadioLib rounds it to the LoRaWAN step 1/128 = 0.78 %; the network can lower it with
DutyCycleReq), none in regions without one such as US915. After an uplink or join request with
airtime T the node stays silent for 127 × T: about 8 s after a short SF7 uplink, 86 s after
115 bytes at SF9, 2.5 to 6 min at SF12. Up to SF9 that is mostly less than the uplink interval,
so nothing changes; above, the interval alone no longer decides when an uplink goes out.

- An uplink that comes too early waits: while the duty cycle forbids an uplink the node takes
  nothing to send. Manual uplinks stay queued, a payload keeps its newest message and retries
  stay in their slots; after the wait they go out in the usual order, one per uplink interval.
- Waiting is not a failed attempt: it uses up no retry and nothing is dropped, also with
  retries off (`LORAWAN_UPLINK_RETRIES` 0 only means that a send that failed is not repeated).
- A join waits for the duty cycle as well.
- RadioLib counts all channels together (stricter than the EU868 sub-bands) and keeps the
  state in RAM: after a reboot the first uplink is not held back.
- `GET /api/status/lora` → `dutyCycle: {msPerHour, lastAirtimeMs, waitMs}`: the airtime budget
  (0 = no limit), the airtime of the last uplink or join request and the time until the next
  uplink is allowed. The web UI shows it under LoRaWAN ("Duty cycle").

### Uplink retries

An uplink that fails for a temporary reason is kept and sent again later
(`include/uplink-retry.h`):

| Error (RadioLib) | |
|---|---|
| TX timeout, radio busy (`SPI_CMD_TIMEOUT`/`FAILED`), rejoin requested just before the uplink, refused by RadioLib for the duty cycle (`UPLINK_UNAVAILABLE`, `NO_CHANNEL_AVAILABLE`; normally the node waits instead, see [Duty cycle](#duty-cycle)) | retried |
| payload too long or invalid fPort for the data rate, not joined, dwell time | dropped |
| any error after the transmission (Rx windows, MIC, downlink) | not retried: the uplink went out |

- Up to 3 retries (`LORAWAN_UPLINK_RETRIES`, 0 = off), the first after 30 s, then doubled up to
  600 s (`LORAWAN_UPLINK_RETRY_BACKOFF_SECONDS`, `…_MAX_BACKOFF_SECONDS`), never before the
  duty cycle allows; given up 15 min after the first failure (`…_MAX_AGE_SECONDS`), so a
  retry also survives a rejoin.
- 4 slots, one per fPort (`LORAWAN_UPLINK_RETRY_SLOTS`, ~230 bytes each): newest wins, a newer
  message of the same payload replaces the waiting one; with all slots in use the oldest is
  dropped. Manual uplinks replace nothing: one stays queued while a retry waits on its fPort or
  all slots are in use, so a burst loses none to the retry of another.
- Retries take turns with the other uplinks (manual uplinks, then due retries, then pending
  payloads) and are paced like them: one uplink per uplink interval, so retries add no airtime
  beyond the fair-use budget. An uplink deferred by a rejoin request sent nothing and does not
  start that interval.
- `GET /api/status/lora` → `retry: {maxRetries, maxAgeS, pending, queued, retried, succeeded,
  superseded, dropped}` (counters since boot); events `uplink_retry` (state = retry number) and
  `uplink_dropped`.

Unit tests on the host: `pio test -e native` (`test/test_uplink_retry`: retries and the choice
of the next uplink; `test/test_payload_uplink`: when a payload counts as sent; the `native`
env only runs tests, `pio run -e native` has nothing to build).

### Without TTN: Tasmota LoRaWAN bridge

A Tasmota device with a LoRa radio can act as a single-channel network server
([LoRaWAN bridge](https://tasmota.github.io/docs/LoRa/)): ttn-node → LoRaWAN → Tasmota →
MQTT, with no gateway or internet. Tested with Tasmota 16.0.0.8 on a TTGO LoRa32 and a Heltec
Wireless Paper.

**ttn-node** (Settings > LoRaWAN): LoRaWAN version 1.0.x, the AppKey you give the bridge, and
**Single-channel network** on (`"lora": {"singleChannel": true}`). The node then sends joins
and uplinks on 868.1 MHz at DR3 (SF9) only (`LORAWAN_SINGLE_CHANNEL_DR`), so payloads are
limited to 115 bytes. ADR stays off in this mode, whatever the ADR setting says: with one
channel and one data rate there is nothing to adapt. Switching the setting needs a reboot and a new join; the DevNonce
counter is kept.

**Bridge** (an ESP32 with an SX127x or SX126x, e.g. a TTGO LoRa32): a tasmota32 build with
`USE_SPI`, `USE_SPI_LORA`, `USE_LORA_SX127X` (or `USE_LORA_SX126X`), `USE_LORAWAN_BRIDGE` and
`USE_UFILESYS` (in `user_config_override.h`). On a TTGO LoRa32 set the GPIOs to SPI MOSI 27,
SPI MISO 19, SPI CLK 5, LoRa CS 18, LoRa Rst 23, LoRa DIO0 26 and LoRa DIO1 33. Then in the console:

```
LoRaConfig 2                     # EU868 LoRaWAN defaults: 868.1 MHz, SF9, sync word 0x34
LoRaWanBridge 1
LoRaWanAppKey1 <AppKey>          # node 1 = this ttn-node
LoRaWanName1 ttn-node
LoRaWanDecoder1 ttn-node.be
```

For decoded values, upload `LwDecode.be` (from `tasmota/berry/lorawan/decoders` in the Tasmota
repository) and `ttn-node.be` (web UI > Payloads > Tasmota LoRaWAN bridge decoder, regenerate
after changing payloads) to the file system, add `load("LwDecode.be")` to `autoexec.be` and run
`BrRestart`. The bridge then publishes on `tele/<topic>/SENSOR`, for example:

```json
{"LwDecoded":{"heltec":{"RSSI":-35,"Node":1,"time":0,"co2":612,"PayloadId":"co2","illuminance":345}}}
```

Limits of the bridge: LoRaWAN 1.0.x OTAA only, up to 16 nodes, one channel. The bridge also
answers LinkCheckReq, DeviceTimeReq and confirmed uplinks (not tested with ttn-node yet). `LoRaWanSend<n>` downlinks are sent
immediately (Class C), so they don't reach a Class A node like ttn-node.

Known problems with the bridge (Tasmota 16.0.0.8):

- After sending a downlink (JoinAccept, LinkADRReq, LinkCheckAns, ...) the bridge sometimes
  stops receiving until it restarts. On ESP32 it sends downlinks from a timer task while the
  main loop keeps polling the radio, and the two corrupt each other's SPI access. Fewer
  downlinks mean fewer chances: ttn-node keeps ADR off in single-channel mode, and a long
  LinkCheck interval helps.
- The bridge sends the same JoinNonce for every join of a node. RadioLib rejects a repeated
  JoinNonce (`-1111`), so ttn-node joins a bridge only once; to join again, wipe the node's
  nonces (change a LoRaWAN key, or switch the LoRaWAN version back and forth) and reboot.

Both are fixed by a patch to the Tasmota LoRa driver (a radio mutex, and a JoinNonce stored per
node). On the bench (LinkCheck on every uplink, 15 uplinks) the unpatched bridge answered 1 of
15 and its rejoin was rejected by the node (-1111); the patched one answered 15 of 15 and the
rejoin worked. The patch is not in a Tasmota release yet.
- Berry computes in single precision: scaled values show rounding noise (`56.099998`).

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
| `gps` | every `interval` s while there is a fix outside the geofences; with a minimum distance only after moving, see [GPS uplinks](#gps-uplinks) |
| `interval` | every `interval` s |

Paths of `gps`/`interval` sources refer to the status document `{gps, power, system, lora}`
(as in `GET /api/status`, e.g. `power.battery.voltageMv`). `$time` (UTC, 0 = clock not set),
`$counter` and `$uptime` are filled in by the device.

Fields are packed little endian without padding. Integer types `u8 i8 u16 i16 u32 i32` carry
`round((value − offset) × scale)`, clamped to the type; the type's largest value means "no
value" (missing, `null` or not a number) and decodes to `null`. `f32`/`f64` use NaN for that.
Limits: 16 definitions, 32 fields, 222 bytes (EU868: ≤ 51 bytes fit every data rate, ≤ 115
bytes need DR3+; a single-channel network allows 115).

All definitions together are stored as one compact JSON text of at most 6144 bytes
(`limits.maxStoredBytes`; the 7 defaults take 4644). A save stores everything or nothing: if it
fails, the definitions in use and the stored ones stay as they were, the web UI shows the
reason and the serial log says `Payloads: NOT saved, ...`.

| `POST /api/payloads` | |
|---|---|
| 400 | a definition is invalid (the message names the payload and field) |
| 413 | more than 6144 bytes to store: remove payloads or fields, or shorten names and paths |
| 503 | not enough free memory at that moment (boards without PSRAM; a large list, or several browser tabs open): try again |
| 507 | the settings storage (NVS) is full or not writable |

The NVS partition (20 KB) cannot hold two large lists at once (from about 6 KB each on a
TTGO LoRa32). NVS normally keeps the old list until the new one is written; when both do not
fit, the old one is removed first (serial log: `replacing in place`), and only if the new one
fits then. A board that loses power in those milliseconds starts with the default definitions.

Built-in defaults (`include/default-payloads.h`): GPS position (fPort 15, 18 bytes), power and
battery (17, off), system and link (18, off), and the Tasmota nodes TRACER (12), METER (13, off),
CO2 (14) and COOLBOX (16).

### Sensor detection

The node suggests fields from the messages on its broker (web UI > Payloads > Detected sensors,
`GET /api/payloads/suggestions`): every numeric value of a JSON message that no definition uses
yet, grouped by topic, with a field name, a type and scale and the last value seen:

```json
{ "source": { "type": "mqtt", "topic": "tele/plug/SENSOR" }, "uptimeMs": 88000,
  "fields": [
    { "name": "energyTotal", "path": "ENERGY.Total", "type": "u32", "scale": 1000, "value": 1234.567, "kind": "energy" },
    { "name": "temperature", "path": "BME280.Temperature", "type": "i16", "scale": 10, "value": 21.4, "kind": "temperature" } ] }
```

`source` and `fields` are in the format of the definitions; "Add" in the web UI puts them into
the definition of that topic (or a new one), to be checked and saved. Tasmota `STATUS` answers
get their `root` (`StatusSNS`). Known quantities (by key, Tasmota naming) get a fixed type:
temperature and dew point `i16` ×10, humidity and pressure `u16` ×10, energy totals `u32` ×1000
(kWh as Wh), power `i32` ×10, voltage `u16` ×100, current `i16` ×100, frequency `u16` ×100,
power factor `i8` ×100, counters `u32`; a wider type if the values seen don't fit. Other values
keep the decimals seen (max 3) in the smallest integer type with room for twice the range seen.
Strings, booleans and `cmnd/` topics are ignored, and so are topics over 47 and paths over 39
characters.

Detection only runs while suggestions are being asked for (Payloads tab open): the first
request starts it, so suggestions appear with the next messages (Tasmota: `TelePeriod`), and
15 minutes after the last request it stops and frees its memory. It keeps no messages, only a
fixed table of 8 topics and 40 values (~3 KB); when that is full, known quantities replace
unknown ones and `overflow` is set. Logic: `include/sensor-detect.h`, host tests:
`pio test -e native`.

Pending payloads are sent one per uplink interval (Settings > LoRaWAN), the longest waiting
first; uplinks queued by hand (web UI, API) go first. A failed uplink is retried on temporary
errors ([Uplink retries](#uplink-retries)). A message that has to wait (uplink interval,
[duty cycle](#duty-cycle)) stays pending and is replaced by a newer one. A payload counts as
sent when its uplink went on air: only then `/api/status/payloads` shows a `lastUplink` and
`minInterval` starts (`include/payload-uplink.h`).

### GPS uplinks

Settings > GPS (`/api/config` `{"gps": {"minDistance": 100, "maxSilence": 3600}}`, NVS, applies
immediately; build defaults `GPS_MIN_DISTANCE_M` = 0, `GPS_MAX_SILENCE_SECONDS` = 3600):

- `minDistance` (m, 0 = off, else 10–100000): a due `gps` payload (its `interval` elapsed, fix
  outside the geofences) is only sent once the position is at least this far (haversine) from
  the position this payload last sent. Off = every `interval`, as before.
- `maxSilence` (s, 0 = never, else 60–86400): heartbeat – with a minimum distance, a parked
  device still sends after this long without an uplink of that payload (checked at the next
  `interval`).
- No fix: nothing is sent (as before). The first fix after boot is always sent (the last sent
  position is not kept across reboots).
- GPS jitter: distances are measured from the last *sent* position, so small wander does not
  add up; fixes with HDOP > 5 (`GPS_MOVE_MAX_HDOP`) never count as movement, only the heartbeat
  sends them. Pick `minDistance` well above the receiver's jitter (≥ 50 m for a parked device).

`/api/status/gps` reports the last sent position and the distance from there to the current
(last known) position; the payloads status `note` says why a position is held back
(`moved 12 of 100 m, heartbeat in 1800 s`):

```json
"lastSent": {"lat": 52.519, "lng": 13.401, "uptimeMs": 60000, "time": 1765650000, "distanceM": 151}
```

The rule (`include/gps-move.h`) has native unit tests: `pio test -e native`.

The codec (`payload-formatters/src/codec.js`) decodes uplinks in the web UI and generates the
TTN uplink formatter (web UI > Payloads > TTN formatter; paste it into the TTN console after
every change) and the Berry decoder for the Tasmota LoRaWAN bridge. Tests:
`cd payload-formatters && npm test`. The firmware encoder
(`src/payloads.cpp`) follows the same rules; the preview in the web UI compares both.

## Architecture

| Task | Job |
|---|---|
| RadioLib | join, uplink queue → `sendReceive`, retries, downlinks → downlink queue, link check |
| Handle Downlink | downlinks → MQTT, commands on fPort 100 (`0xC1` + epoch = set time) |
| MQTT | PicoMQTT broker loop |
| GPS | NMEA parsing, clock sync |
| Status | WiFi client registry, MQTT status, Tasmota time sync, due gps/interval payloads |

`uplinkQueue` (manual uplinks) / `downlinkQueue` carry `linkMessage *`; the consumer frees
them. When `uplinkQueue` is empty the RadioLib task sends a due retry, else takes the next
pending payload (`payloadsTakeUplink`); it takes nothing while the duty cycle forbids an uplink
(`nextUplink` in `include/uplink-retry.h`).

## Open todos

- [x] Retry failed uplinks on temporary errors (see [Uplink retries](#uplink-retries)).
- [x] Enforce the duty cycle (see [Duty cycle](#duty-cycle)).
- [ ] Poll registered Tasmota nodes with `STATUS 8` on a schedule instead of relying on
      rules/teleperiod on each node.
- [x] Suggest payload definitions from messages seen on the broker (sensor detection).
- [ ] Push the generated formatter to TTN from the web UI (needs an API key on the device).
- [ ] Confirm downlinks at application level (RadioLib already ACKs confirmed downlinks).
- [ ] OTA updates: the 4 MB layout has no second app slot; with the small web UI two slots
      would fit again.
- [ ] Drop the RadioLib 8.0.0 workarounds once fixed upstream (#1960 is merged after 8.0.0;
      SX127x DIO1 RxTimeout is not reported yet).
- [ ] TLS: not on the device for now (see [Security](#security)); revisit with `esp_https_server`.
- [ ] Verify on air: link check / rejoin, GPS clock sync and position uplink (T-Beam 1W),
      minimum distance / heartbeat while moving and parked.
- [ ] Add a LICENSE file (`web/LICENSE` belongs to the former TailAdmin template).

Done from the earlier list: hashed admin password (PBKDF2), session login, optional MQTT login, RadioLib 8, Tasmota and WiFi client registries, configurable payloads (replace
the C structs; newest message per payload wins), payload formatter export, fPort mapping, GPS time sync, time push to nodes via MQTT,
downlinks and LoRaWAN events forwarded to MQTT, key management, status website (now the web
UI, including GPS map), minimum distance before a GPS uplink (with heartbeat).

## Acknowledgments

- [TTN Mapper T-Beam](https://github.com/bitconnector/ttn_mapper_t-beam) – T-Beam power
  management and GPS
- [LMIC-node](https://github.com/lnlp/LMIC-node) – original board support structure
- [RadioLib](https://github.com/jgromes/RadioLib), [PicoMQTT](https://github.com/mlesniew/PicoMQTT),
  [ESPAsyncWebServer](https://github.com/ESP32Async/ESPAsyncWebServer),
  [mqtt.js](https://github.com/mqttjs/MQTT.js), [Natural Earth](https://www.naturalearthdata.com/)

## License

MIT, see [LICENSE](LICENSE). The board support files are based on
[LMIC-node](https://github.com/lnlp/LMIC-node) (MIT). The web UI is built on the TailAdmin
template (MIT, see [web/LICENSE](web/LICENSE)).
