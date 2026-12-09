import "../css/style.css";
import Alpine from "alpinejs";
import { decodeUplink } from "../../../payload-formatters/dist/uplink-formatters";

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

const CHIP = { 1: "ESP32", 2: "ESP32-S2", 5: "ESP32-C3", 9: "ESP32-S3", 12: "ESP32-C2", 13: "ESP32-C6", 16: "ESP32-H2", 18: "ESP32-P4" };
const RESET = { 1: "power on", 2: "external pin", 3: "software", 4: "panic", 5: "interrupt WDT", 6: "task WDT", 7: "other WDT", 8: "deep sleep", 9: "brownout", 10: "SDIO", 11: "USB", 12: "JTAG", 13: "eFuse error", 14: "power glitch", 15: "CPU lock-up" };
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
  tabs: [
    { id: "lora", label: "LoRaWAN" },
    { id: "system", label: "System" },
    { id: "settings", label: "Settings" },
  ],
  // #lora / #system / #settings in the URL select the tab (bookmarkable, survives reload)
  tab: ["lora", "system", "settings"].includes(location.hash.slice(1)) ? location.hash.slice(1) : "lora",
  dark: localStorage.getItem("dark") !== "false",
  online: true,
  busy: false,
  now: Date.now(),
  toast: { text: "", error: false },

  lora: {},
  uptimeMs: 0, // device millis() at the last /status/lora, for "x ago"
  system: {},
  tasks: [],
  registry: [],
  uplinks: [],
  downlinks: [],
  config: {},
  form: { wifi: {}, lora: {} },
  rebootRequired: false,
  uplink: { fPort: 1, hex: "01" },

  init() {
    this.$watch("tab", (v) => history.replaceState(null, "", `#${v}`));
    window.addEventListener("hashchange", () => {
      const t = location.hash.slice(1);
      if (this.tabs.some((x) => x.id === t)) this.tab = t;
    });
    this.$watch("dark", (v) => localStorage.setItem("dark", v));
    this.loadConfig();
    this.refresh();
    setInterval(() => this.refresh(), 5000);
    setInterval(() => (this.now = Date.now()), 1000);
  },

  async refresh() {
    try {
      const status = await api("/status/lora");
      this.lora = status.lora;
      this.uptimeMs = status.lora.uptimeMs;
      if (this.tab === "lora") {
        this.uplinks = (await api("/lora/lastUplinks")).last || [];
        this.downlinks = (await api("/lora/lastDownlinks")).last || [];
      }
      if (this.tab === "system") {
        this.system = await api("/status/system");
        const tasks = await api("/status/task");
        this.tasks = Object.values(tasks.tasks || {}).sort((a, b) => a.stack - b.stack);
        const reg = (await api("/status/registry")).registry || {};
        this.registry = [
          ...Object.entries(reg.client || {}).map(([mac, r]) => ({ type: "http", mac, ...r })),
          ...Object.entries(reg.tasmota || {}).map(([mac, r]) => ({ type: "tasmota", mac, ...r })),
        ];
      }
      this.online = true;
    } catch (e) {
      this.online = false;
    }
  },

  async loadConfig() {
    try {
      this.config = await api("/api/config");
      this.form = {
        wifi: { apSsid: this.config.wifi.apSsid, apPassword: "", apOpen: false, staSsid: this.config.wifi.staSsid, staPassword: "", hostname: this.config.wifi.hostname },
        lora: { joinEui: this.config.lora.joinEui, devEui: this.config.lora.devEui, appKey: "", nwkKey: "", version: this.config.lora.version, uplinkInterval: this.config.lora.uplinkInterval, adr: this.config.lora.adr },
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
      body.wifi = { apSsid: f.apSsid, staSsid: f.staSsid, hostname: f.hostname, apPassword: f.apPassword, staPassword: f.staPassword, apOpen: f.apOpen };
    } else {
      body.lora = { joinEui: f.joinEui, devEui: f.devEui, appKey: f.appKey, uplinkInterval: f.uplinkInterval, adr: f.adr };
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
    // The device keeps local time (as before): UTC timestamp minus the browser's offset.
    const d = new Date();
    const local = Math.round(d.getTime() / 1000) - d.getTimezoneOffset() * 60;
    return this.run(() => fetch(`/command?cmd=CMD_SET_TIME&param=${local}`).then((r) => { if (!r.ok) throw new Error("set time failed"); }), "Time set").then(() => this.refresh());
  },

  // ---- view helpers ----
  statusName: (s) => STATUS[s] || "",
  hex: (bytes) => (bytes || []).map((b) => b.toString(16).padStart(2, "0")).join(" "),
  ago(ms) {
    if (!ms || !this.uptimeMs) return "-";
    return `${duration(this.uptimeMs - ms)} ago`;
  },
  decode(m) {
    try {
      const r = decodeUplink({ fPort: m.fPort, bytes: m.bytes });
      return r.data ? JSON.stringify(r.data, null, 1) : "";
    } catch (e) {
      return "";
    }
  },
  loraCards() {
    const l = this.lora;
    return [
      { label: "Session", value: l.joined ? "joined" : "not joined", hint: l.joined ? `DevAddr ${(l.devAddr || "").toUpperCase().padStart(8, "0")}` : `${l.joinAttempts || 0} join attempts` },
      { label: "Data rate", value: l.dataRate !== undefined ? `DR${l.dataRate}` : "-", hint: DR[l.dataRate] || "" },
      { label: "Frame counters", value: `↑ ${l.up ?? "-"}  ↓ ${l.down ?? "-"}`, hint: l.lastUplinkMs ? `last uplink ${this.ago(l.lastUplinkMs)}` : "no uplink yet" },
      { label: "Last downlink", value: l.rssi ? `${l.rssi.toFixed(0)} dBm` : "-", hint: l.rssi ? `SNR ${l.snr.toFixed(1)} dB` : "" },
      { label: "Uplink queue", value: `${l.uplink?.waiting ?? 0} waiting`, hint: `interval ${this.config.lora?.uplinkInterval ?? "-"} s` },
      { label: "Last status", value: `${l.lastState ?? "-"}`, hint: STATUS[l.lastState] || "" },
      { label: "Activation", value: this.config.lora?.version ? `OTAA ${this.config.lora.version}` : "-", hint: this.config.lora ? `DevEUI ${this.config.lora.devEui}` : "" },
      { label: "ADR", value: this.config.lora?.adr ? "on" : "off", hint: "" },
    ];
  },
  systemCards() {
    const s = this.system.system;
    if (!s) return [];
    const pct = (a, b) => Math.round((a / b) * 100);
    const used = s.heap.size - s.heap.free;
    return [
      { label: "Chip", value: CHIP[s.model] || `model ${s.model}`, hint: `${s.cores} cores, ${s.freq.cpu} MHz${s.features.psram ? ", PSRAM" : ""}` },
      { label: "Uptime", value: duration(s.uptimeMs), hint: `last reset: ${RESET[s.resetReason] || s.resetReason}` },
      { label: "WiFi (station)", value: s.wifi.staConnected ? s.wifi.ip : "not connected", hint: s.wifi.staConnected ? `${s.wifi.rssi} dBm, channel ${s.wifi.channel}` : this.config.wifi?.staSsid ? `SSID ${this.config.wifi.staSsid}` : "station mode off" },
      { label: "WiFi (access point)", value: s.wifi.apIp, hint: `${this.config.wifi?.apSsid || ""}, ${s.wifi.apClients} clients` },
      { label: "Heap", value: `${kb(used)} / ${kb(s.heap.size)}`, hint: `min free ${kb(s.heap.minFree)}`, pct: pct(used, s.heap.size) },
      { label: "Program", value: `${kb(s.program.used)} / ${kb(s.program.size)}`, hint: "app partition", pct: pct(s.program.used, s.program.size) },
      { label: "File system", value: `${kb(s.fs.used)} / ${kb(s.fs.size)}`, hint: "LittleFS (web UI)", pct: pct(s.fs.used, s.fs.size) },
      s.psram?.size
        ? { label: "PSRAM", value: `${kb(s.psram.size - s.psram.free)} / ${kb(s.psram.size)}`, hint: `flash ${kb(s.flash.size)}`, pct: pct(s.psram.size - s.psram.free, s.psram.size) }
        : { label: "Flash", value: kb(s.flash.size), hint: `${s.flash.speed / 1e6} MHz` },
    ];
  },
});

window.Alpine = Alpine;
Alpine.start();
