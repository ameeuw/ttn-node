import "../css/style.css";
import Alpine from "alpinejs";
import { decodeUplink } from "../../../payload-formatters/dist/uplink-formatters";
import { mqttExplorer } from "./mqtt-explorer";

window.mqttExplorer = mqttExplorer;

// During `npm start` the dev server proxies the API to the board (see webpack.config.js).
const api = (path, options) =>
  fetch(path, options).then(async (res) => {
    const body = await res.json().catch(() => ({}));
    if (!res.ok) throw new Error(body.error || `${res.status} ${res.statusText}`);
    return body;
  });
const post = (path, body) =>
  api(path, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: body === undefined ? undefined : JSON.stringify(body),
  });

// RadioLib status codes that show up in the event log
const STATUS = {
  0: "ok",
  1: "downlink in Rx1",
  2: "downlink in Rx2",
  [-2]: "chip not found",
  [-4]: "payload too long for data rate",
  [-5]: "TX timeout",
  [-1001]: "invalid payload",
  [-1101]: "not joined",
  [-1102]: "downlink malformed",
  [-1108]: "uplink unavailable (duty cycle)",
  [-1116]: "no Join Accept received",
  [-1117]: "session restored",
  [-1118]: "new session",
  [-1119]: "saved nonces discarded",
  [-1120]: "saved session discarded",
};

// EU868 data rates
const DR = ["SF12", "SF11", "SF10", "SF9", "SF8", "SF7", "SF7 250k", "FSK"];

const kb = (b) => `${Math.round(b / 1024)} KB`;
const duration = (ms) => {
  const s = Math.floor(ms / 1000);
  if (s < 60) return `${s}s`;
  if (s < 3600) return `${Math.floor(s / 60)}m ${s % 60}s`;
  if (s < 86400) return `${Math.floor(s / 3600)}h ${Math.floor((s % 3600) / 60)}m`;
  return `${Math.floor(s / 86400)}d ${Math.floor((s % 86400) / 3600)}h`;
};

window.app = () => ({
  allTabs: [
    { id: "lora", label: "LoRaWAN" },
    { id: "gps", label: "GPS" },
    { id: "mqtt", label: "MQTT" },
    { id: "system", label: "System" },
    { id: "settings", label: "Settings" },
  ],
  hasGps: false, // board reports a GPS section
  get tabs() {
    return this.allTabs.filter((t) => t.id !== "gps" || this.hasGps);
  },
  // #lora / #gps / #system / #settings in the URL select the tab (bookmarkable, survives reload)
  tab: ["lora", "gps", "mqtt", "system", "settings"].includes(location.hash.slice(1)) ? location.hash.slice(1) : "lora",
  dark: localStorage.getItem("dark") !== "false",
  online: true,
  busy: false,
  now: Date.now(),
  toast: { text: "", error: false },

  lora: {},
  uptimeMs: 0, // device millis() at the last status response, for "x ago"
  deviceTime: null, // UTC seconds or null (clock not set)
  system: {},
  tasks: [],
  registry: [],
  uplinks: [],
  downlinks: [],
  config: {},
  form: { wifi: {}, lora: {}, mqtt: {}, auth: {} },
  rebootRequired: false,
  uplink: { fPort: 1, hex: "01" },
  gps: null,
  map: null, // lazily loaded europe-map.js module

  init() {
    this.$watch("tab", (v) => history.replaceState(null, "", `#${v}`));
    window.addEventListener("hashchange", () => {
      const t = location.hash.slice(1);
      if (this.allTabs.some((x) => x.id === t)) this.tab = t;
    });
    this.$watch("dark", (v) => localStorage.setItem("dark", v));
    this.loadConfig();
    this.refresh();
    setInterval(() => this.refresh(), 5000);
    setInterval(() => (this.now = Date.now()), 1000);
  },

  async refresh() {
    try {
      if (this.tab === "system") {
        const s = await api("/api/status");
        this.uptimeMs = s.uptimeMs;
        this.deviceTime = s.time;
        this.lora = s.lora;
        this.system = s.system;
        this.tasks = s.tasks.slice().sort((a, b) => a.stackFree - b.stackFree);
        this.registry = [
          ...s.registry.clients.map((r) => ({ type: "http", ...r })),
          ...s.registry.tasmota.map((r) => ({ type: "tasmota", ...r })),
        ];
      } else {
        const s = await api("/api/status/lora");
        this.uptimeMs = s.uptimeMs;
        this.deviceTime = s.time;
        this.lora = s.lora;
      }
      if (this.tab === "gps" || !this.gpsChecked) {
        const g = await api("/api/status/gps");
        this.gps = g.gps;
        this.hasGps = g.gps !== null;
        this.gpsChecked = true;
        if (this.tab === "gps" && !this.hasGps) this.tab = "lora";
        if (this.tab === "gps" && !this.map) this.map = await import(/* webpackChunkName: "europe-map" */ "./europe-map");
      }
      if (this.tab === "lora") {
        this.uplinks = (await api("/api/lora/uplinks")).items;
        this.downlinks = (await api("/api/lora/downlinks")).items;
      }
      this.online = true;
    } catch (e) {
      this.online = false;
    }
  },

  async loadConfig() {
    try {
      this.config = await api("/api/config");
      const c = this.config;
      this.form = {
        wifi: { apSsid: c.wifi.apSsid, apPassword: "", apOpen: false, apChannel: c.wifi.apChannel, staSsid: c.wifi.staSsid, staPassword: "", hostname: c.wifi.hostname },
        lora: { joinEui: c.lora.joinEui, devEui: c.lora.devEui, appKey: "", nwkKey: "", version: c.lora.version, uplinkInterval: c.lora.uplinkInterval, adr: c.lora.adr, linkCheckEvery: c.lora.linkCheckEvery, linkCheckMaxFailures: c.lora.linkCheckMaxFailures },
        mqtt: { prefix: c.mqtt.prefix, statusInterval: c.mqtt.statusInterval },
        auth: { user: c.auth.user, password: "", password2: "", disable: false },
      };
    } catch (e) {
      this.notify(`Loading settings failed: ${e.message}`, true);
    }
  },

  // ---- actions ----
  async run(fn, okText) {
    this.busy = true;
    try {
      const res = await fn();
      if (okText) this.notify(okText);
      return res;
    } catch (e) {
      this.notify(e.message, true);
    } finally {
      this.busy = false;
    }
  },
  notify(text, error = false) {
    this.toast = { text, error };
    clearTimeout(this._toastTimer);
    this._toastTimer = setTimeout(() => (this.toast = { text: "" }), error ? 8000 : 3000);
  },
  sendUplink() {
    return this.run(() => post("/api/lora/uplink", { fPort: this.uplink.fPort, hex: this.uplink.hex.replace(/[\s:]/g, "") }), "Uplink queued").then(() => this.refresh());
  },
  rejoin() {
    if (!confirm("Forget the current session and join again?")) return;
    return this.run(() => post("/api/lora/rejoin"), "Rejoin requested").then(() => this.refresh());
  },
  async saveConfig(section) {
    const f = this.form[section];
    const body = {};
    if (section === "wifi") {
      body.wifi = { apSsid: f.apSsid, apChannel: f.apChannel, staSsid: f.staSsid, hostname: f.hostname, apPassword: f.apPassword, staPassword: f.staPassword, apOpen: f.apOpen };
    } else if (section === "mqtt") {
      body.mqtt = { prefix: f.prefix, statusInterval: f.statusInterval };
    } else if (section === "auth") {
      if (!f.disable && f.password !== f.password2) return this.notify("Passwords do not match", true);
      if (!f.disable && !f.password && !this.config.auth.enabled) return this.notify("Enter a password to enable authentication", true);
      body.auth = f.disable ? { disable: true } : { user: f.user, password: f.password };
    } else {
      body.lora = { joinEui: f.joinEui, devEui: f.devEui, appKey: f.appKey, uplinkInterval: f.uplinkInterval, adr: f.adr, linkCheckEvery: f.linkCheckEvery, linkCheckMaxFailures: f.linkCheckMaxFailures };
      if (f.version === "1.1") body.lora.nwkKey = f.nwkKey;
      else body.lora.clearNwkKey = true;
      if (f.version === "1.1" && !f.nwkKey && !this.config.lora.nwkKeySet) return this.notify("NwkKey is required for LoRaWAN 1.1", true);
    }
    const res = await this.run(() => post("/api/config", body), "Saved");
    if (res?.ok) {
      this.rebootRequired = this.rebootRequired || res.rebootRequired;
      await this.loadConfig();
    }
  },
  reboot() {
    if (!confirm("Reboot the device now?")) return;
    return this.run(() => post("/api/reboot"), "Rebooting… the page reconnects automatically").then(() => (this.rebootRequired = false));
  },
  setTime() {
    // The device keeps UTC; the UI shows local time.
    return this.run(() => post("/api/time", { time: Math.round(Date.now() / 1000) }), "Time set").then(() => this.refresh());
  },

  // ---- view helpers ----
  statusName: (s) => STATUS[s] || "",
  // Event log detail: most events carry a RadioLib status code, link-check events a number.
  eventDetail(e) {
    if (e.event === "link_check_ok") return `margin ${e.state} dB`;
    if (e.event === "link_check_failed" || e.event === "link_lost") return `${e.state} unanswered in a row`;
    if (e.event === "time_from_network" || e.event === "rejoin_requested") return "";
    return `${e.state} ${STATUS[e.state] || ""}`;
  },
  hex: (bytes) => (bytes || []).map((b) => b.toString(16).padStart(2, "0")).join(" "),
  // Relative time from a device uptimeMs stamp (works without a set clock).
  ago(ms) {
    if (!ms || !this.uptimeMs) return "-";
    return `${duration(Math.max(0, this.uptimeMs - ms))} ago`;
  },
  // Absolute local time from a UTC stamp, or "" if the device clock was not set.
  localTime(t) {
    return t ? new Date(t * 1000).toLocaleString() : "";
  },
  decode(m) {
    try {
      const r = decodeUplink({ fPort: m.fPort, bytes: m.bytes });
      return r.data ? JSON.stringify(r.data, null, 1) : "";
    } catch (e) {
      return "";
    }
  },
  // ---- GPS ----
  gpsPoint() {
    const p = this.gps?.position;
    if (!p || !this.map) return null;
    const [x, y] = this.map.projectEurope(p.lng, p.lat);
    const e = this.map.EUROPE;
    return { x, y, inside: x >= 0 && y >= 0 && x <= e.width && y <= e.height };
  },
  osmLink() {
    const p = this.gps?.position;
    return p ? `https://www.openstreetmap.org/?mlat=${p.lat}&mlon=${p.lng}#map=15/${p.lat}/${p.lng}` : "#";
  },
  gpsCards() {
    const g = this.gps;
    if (!g) return [];
    const p = g.position;
    const fmt = (v, unit, d = 0) => (v === null || v === undefined ? "-" : `${v.toFixed(d)} ${unit}`);
    return [
      { label: "Fix", value: g.fix ? "yes" : g.present ? "searching" : "no receiver data", hint: `${g.satellites} satellites${g.hdop !== null ? `, HDOP ${g.hdop.toFixed(1)}` : ""}` },
      { label: "Position", value: p ? `${p.lat.toFixed(5)}, ${p.lng.toFixed(5)}` : "-", hint: p ? (g.fix ? "current" : `last known, ${this.ago(p.uptimeMs)}`) : "never had a fix" },
      { label: "Altitude / speed", value: p ? fmt(p.altM, "m") : "-", hint: p ? `${fmt(p.speedKmh, "km/h", 1)}${p.courseDeg !== null ? `, ${p.courseDeg.toFixed(0)}°` : ""}` : "" },
      { label: "Clock", value: g.clockSynced ? "from GPS" : "not from GPS", hint: `NMEA: ${g.nmea.chars} chars, ${g.nmea.failedChecksums} checksum errors` },
    ];
  },

  loraCards() {
    const l = this.lora;
    if (!l.fCnt) return [];
    return [
      { label: "Session", value: l.joined ? "joined" : l.running ? "not joined" : "LoRaWAN off", hint: l.joined ? `DevAddr ${l.devAddr}` : `${l.joinAttempts} join attempts` },
      { label: "Data rate", value: l.dataRate !== null ? `DR${l.dataRate}` : "-", hint: l.dataRate !== null ? DR[l.dataRate] : "" },
      { label: "Frame counters", value: `↑ ${l.fCnt.up}  ↓ ${l.fCnt.down}`, hint: l.lastUplink ? `last uplink ${this.ago(l.lastUplink.uptimeMs)}` : "no uplink yet" },
      { label: "Last downlink", value: l.lastDownlink ? `${l.lastDownlink.rssi.toFixed(0)} dBm` : "-", hint: l.lastDownlink ? `SNR ${l.lastDownlink.snr.toFixed(1)} dB, ${this.ago(l.lastDownlink.uptimeMs)}` : "none yet" },
      { label: "Queues", value: `↑ ${l.queue.uplink}  ↓ ${l.queue.downlink}`, hint: `uplink interval ${this.config.lora?.uplinkInterval ?? "-"} s` },
      { label: "Last status", value: `${l.lastState}`, hint: STATUS[l.lastState] || "" },
      { label: "Activation", value: this.config.lora?.version ? `OTAA ${this.config.lora.version}` : "-", hint: this.config.lora ? `DevEUI ${this.config.lora.devEui}` : "" },
      {
        label: "Link check",
        value: !l.linkCheck.every ? "off" : l.linkCheck.last ? `${l.linkCheck.last.margin} dB, ${l.linkCheck.last.gateways} GW` : "no answer yet",
        hint: !l.linkCheck.every ? "" : `${l.linkCheck.failures ? `${l.linkCheck.failures} unanswered, ` : ""}every ${l.linkCheck.every} uplinks${l.linkCheck.last ? `, ${this.ago(l.linkCheck.last.uptimeMs)}` : ""}`,
      },
    ];
  },
  systemCards() {
    const s = this.system;
    if (!s.chip) return [];
    const pct = (a, b) => Math.round((a / b) * 100);
    const m = s.memory;
    const heapUsed = m.heap.size - m.heap.free;
    const features = Object.entries(s.chip.features).filter(([, v]) => v).map(([k]) => k.toUpperCase()).join(", ");
    return [
      { label: "Chip", value: `${s.chip.model} rev ${s.chip.revision}`, hint: `${s.chip.cores} cores, ${s.chip.cpuMHz} MHz, ${features}` },
      { label: "Uptime", value: duration(this.uptimeMs), hint: `last reset: ${s.reset.reason}${s.reset.wakeup ? `, wake-up: ${s.reset.wakeup}` : ""}` },
      { label: "WiFi (station)", value: s.wifi.sta ? (s.wifi.sta.connected ? s.wifi.sta.ip : "not connected") : "off", hint: s.wifi.sta ? `${s.wifi.sta.ssid}${s.wifi.sta.connected ? `, ${s.wifi.sta.rssi} dBm` : ""}` : "no network configured" },
      { label: "WiFi (access point)", value: s.wifi.ap.ip, hint: `${s.wifi.ap.ssid}, channel ${s.wifi.ap.channel}, ${s.wifi.ap.clients} clients` },
      { label: "Heap (internal)", value: `${kb(heapUsed)} / ${kb(m.heap.size)}`, hint: `min free ${kb(m.heap.minFree)}`, pct: pct(heapUsed, m.heap.size) },
      { label: "Program", value: `${kb(m.app.used)} / ${kb(m.app.size)}`, hint: "app partition", pct: pct(m.app.used, m.app.size) },
      { label: "File system", value: `${kb(m.fs.used)} / ${kb(m.fs.size)}`, hint: "LittleFS (web UI)", pct: pct(m.fs.used, m.fs.size) },
      m.psram
        ? { label: "PSRAM", value: `${kb(m.psram.size - m.psram.free)} / ${kb(m.psram.size)}`, hint: `flash ${kb(m.flash.size)}, ${m.flash.speedMHz} MHz`, pct: pct(m.psram.size - m.psram.free, m.psram.size) }
        : { label: "Flash", value: kb(m.flash.size), hint: `${m.flash.speedMHz} MHz` },
    ];
  },
});

window.Alpine = Alpine;
Alpine.start();
