import "../css/style.css";
import Alpine from "alpinejs";
import { decode as decodePayload } from "../../../payload-formatters/src/codec";
import { mqttExplorer } from "./mqtt-explorer";
import { payloadEditor } from "./payloads";
import { settingsBackup } from "./settings-backup";
import { api, post } from "./api";

window.mqttExplorer = mqttExplorer;
window.payloadEditor = payloadEditor;
window.settingsBackup = settingsBackup;

// GPS map zoom
const DETAIL_ZOOM = 3; // 1:10m outlines, lakes, rivers, towns from this zoom (~1500 km across)
const LOCAL_ZOOM = 12; // built-up areas and roads from this zoom (~380 km across)
const MAX_LABELS = 40;
const MAX_ZOOM = 300; // ~15 km across
const POSITION_ZOOM = 60; // "center on position": ~75 km across
const KM_PER_DEG_LAT = 111.2;

const volts = (mv) => (mv === null || mv === undefined ? "–" : `${(mv / 1000).toFixed(2)} V`);
// power.battery.warning (firmware plausibility check, see power.h)
const BATTERY_WARNING = {
  "implausible-voltage": "reading above Li-ion maximum: cell disconnected (protection tripped?) or missing",
  "deeply-discharged": "deeply discharged: do not recharge, replace the cell",
};
// AXP2101 charger states
const CHARGE_STATE = {
  trickle: "trickle charging",
  "pre-charge": "pre-charging",
  "constant-current": "charging (constant current)",
  "constant-voltage": "charging (constant voltage)",
  done: "fully charged",
  "not-charging": "not charging",
};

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
    { id: "payloads", label: "Payloads" },
    { id: "system", label: "System" },
    { id: "settings", label: "Settings" },
  ],
  hasGps: false, // board reports a GPS section
  get tabs() {
    return this.allTabs.filter((t) => t.id !== "gps" || this.hasGps);
  },
  // #lora / #gps / #system / #settings in the URL select the tab (bookmarkable, survives reload)
  tab: ["lora", "gps", "mqtt", "payloads", "system", "settings"].includes(location.hash.slice(1)) ? location.hash.slice(1) : "lora",
  dark: localStorage.getItem("dark") !== "false",
  online: true,
  busy: false,
  now: Date.now(),
  toast: { text: "", error: false },
  // GET /api/session: {authEnabled, authenticated, access}; access = API usable
  session: { checked: false, access: true },
  login: { user: "", password: "", error: "" },

  lora: {},
  uptimeMs: 0, // device millis() at the last status response, for "x ago"
  deviceTime: null, // UTC seconds or null (clock not set)
  system: {},
  tasks: [],
  registry: [],
  uplinks: [],
  downlinks: [],
  config: {},
  form: { wifi: {}, lora: {}, mqtt: {}, auth: {}, gps: {} },
  rebootRequired: false,
  rebootPlan: null, // {viaAp, next[]} from GET /api/reboot: what a reboot does, where the board is afterwards
  rebooting: null, // {lines[], viaAp, since, back}: reboot requested, shown until the board answers again
  dialog: null, // {text, lines[], ok, resolve}: in-page confirmation, see ask()
  uplink: { fPort: 1, hex: "01" },
  payloadDefs: [], // saved payload definitions (set by the Payloads tab), for decoding uplinks
  gps: null,
  power: null, // PMU boards (T-Beam): power source, battery, rails; null elsewhere
  powerChecked: false,
  map: null, // lazily loaded europe-map.js module
  mapDetail: null, // lazily loaded europe-map-detail.js (from DETAIL_ZOOM)
  mapLocal: null, // lazily loaded europe-map-local.js (from LOCAL_ZOOM)
  mapLoading: false,
  mapView: null, // visible part of the map {x, y, w, h} in map units; null = whole map
  mapResize: 0, // bumped on window resize: labels and scale bar depend on the rendered size

  init() {
    this.$watch("tab", (v) => history.replaceState(null, "", `#${v}`));
    window.addEventListener("hashchange", () => {
      const t = location.hash.slice(1);
      if (this.allTabs.some((x) => x.id === t)) this.tab = t;
    });
    this.$watch("dark", (v) => localStorage.setItem("dark", v));
    window.addEventListener("resize", () => this.mapResize++);
    window.addEventListener("auth-required", () => this.checkSession());
    this.checkSession().then(() => {
      if (!this.session.access) return;
      this.loadConfig();
      this.refresh();
    });
    setInterval(() => this.refresh(), 5000);
    setInterval(() => (this.now = Date.now()), 1000);
  },

  async refresh() {
    if (!this.session.access) return; // login form is shown
    try {
      if (this.tab === "system") {
        const s = await api("/api/status");
        this.uptimeMs = s.uptimeMs;
        this.deviceTime = s.time;
        this.lora = s.lora;
        this.system = s.system;
        this.power = s.power;
        this.powerChecked = true;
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
      // header battery badge: keep power fresh on all tabs, but only on boards that have it
      if (this.tab !== "system" && (!this.powerChecked || this.power)) {
        this.power = (await api("/api/status/power")).power;
        this.powerChecked = true;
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
        lora: { joinEui: c.lora.joinEui, devEui: c.lora.devEui, appKey: "", nwkKey: "", version: c.lora.version, uplinkInterval: c.lora.uplinkInterval, adr: c.lora.adr, singleChannel: !!c.lora.singleChannel, linkCheckEvery: c.lora.linkCheckEvery, linkCheckMaxFailures: c.lora.linkCheckMaxFailures },
        mqtt: { prefix: c.mqtt.prefix, statusInterval: c.mqtt.statusInterval, auth: c.mqtt.auth },
        auth: { user: c.auth.user, password: "", password2: "", disable: false },
        gps: { minDistance: c.gps?.minDistance ?? 0, maxSilence: c.gps?.maxSilence ?? 0 },
      };
    } catch (e) {
      this.notify(`Loading settings failed: ${e.message}`, true);
    }
  },

  // ---- login (session cookie, see web.h) ----
  async checkSession() {
    try {
      this.session = { checked: true, ...(await api("/api/session")) };
      if (!this.login.user) this.login.user = "admin";
    } catch (e) {
      this.session = { checked: true, access: true }; // offline: keep the UI, refresh() shows "offline"
    }
  },
  async doLogin() {
    this.busy = true;
    this.login.error = "";
    try {
      await post("/api/login", { user: this.login.user, password: this.login.password });
      this.login.password = "";
      await this.checkSession();
      await this.loadConfig();
      this.refresh();
    } catch (e) {
      this.login.error = e.message;
    } finally {
      this.busy = false;
    }
  },
  async logout() {
    await post("/api/logout").catch(() => {});
    await this.checkSession();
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
  // In-page confirmation instead of window.confirm(): the captive-portal window that phones and
  // laptops open on the setup access point shows no JavaScript dialogs, confirm() just returns
  // false there and the button seems dead.
  ask(text, { ok = "OK", lines = [] } = {}) {
    this.dialog?.resolve(false);
    return new Promise((resolve) => (this.dialog = { id: Math.random(), text, ok, lines, resolve }));
  },
  answer(yes) {
    const d = this.dialog;
    this.dialog = null;
    d?.resolve(yes);
  },
  async rejoin() {
    if (!(await this.ask("Forget the current session and join again?", { ok: "Rejoin" }))) return;
    return this.run(() => post("/api/lora/rejoin"), "Rejoin requested").then(() => this.refresh());
  },
  async saveConfig(section) {
    const f = this.form[section];
    const body = {};
    if (section === "wifi") {
      body.wifi = { apSsid: f.apSsid, apChannel: f.apChannel, staSsid: f.staSsid, hostname: f.hostname, apPassword: f.apPassword, staPassword: f.staPassword, apOpen: f.apOpen };
    } else if (section === "gps") {
      body.gps = { minDistance: f.minDistance, maxSilence: f.maxSilence };
    } else if (section === "mqtt") {
      body.mqtt = { prefix: f.prefix, statusInterval: f.statusInterval, auth: f.auth };
    } else if (section === "auth") {
      if (!f.disable && f.password !== f.password2) return this.notify("Passwords do not match", true);
      if (!f.disable && !f.password && !this.config.auth.enabled) return this.notify("Enter a password to enable authentication", true);
      body.auth = f.disable ? { disable: true } : { user: f.user, password: f.password };
    } else {
      body.lora = { joinEui: f.joinEui, devEui: f.devEui, appKey: f.appKey, uplinkInterval: f.uplinkInterval, adr: f.adr, singleChannel: f.singleChannel, linkCheckEvery: f.linkCheckEvery, linkCheckMaxFailures: f.linkCheckMaxFailures };
      if (f.version === "1.1") body.lora.nwkKey = f.nwkKey;
      else body.lora.clearNwkKey = true;
      if (f.version === "1.1" && !f.nwkKey && !this.config.lora.nwkKeySet) return this.notify("NwkKey is required for LoRaWAN 1.1", true);
    }
    const res = await this.run(() => post("/api/config", body), "Saved");
    if (res?.ok) {
      this.rebootRequired = this.rebootRequired || res.rebootRequired;
      if (this.rebootRequired) await this.loadRebootPlan(); // the "Saved" card says what the reboot does
      if (section === "auth") await this.checkSession(); // a new password logs this browser in
      await this.loadConfig();
    }
  },
  async loadRebootPlan() {
    this.rebootPlan = await api("/api/reboot").catch(() => null);
    return this.rebootPlan?.next || [];
  },
  // confirmed = the button sits next to the explanation already (the "Saved" card).
  async reboot(confirmed = false) {
    if (!confirmed) {
      // The question is on the page at once; the steps are filled in when the board has answered.
      const answer = this.ask("Reboot the device now?", { ok: "Reboot", lines: this.rebootPlan?.next || [] });
      const id = this.dialog.id;
      this.loadRebootPlan().then((lines) => this.dialog?.id === id && (this.dialog.lines = lines));
      if (!(await answer)) return;
    }
    const res = await this.run(() => post("/api/reboot"));
    if (!res?.ok) return;
    this.rebootRequired = false;
    const id = Date.now();
    this.rebooting = { id, lines: res.next || [], viaAp: !!res.viaAp, since: id, back: false };
    this.watchReboot(id);
  },
  // The board restarts 1 s after the request. It is back when it answers with an uptime shorter
  // than the time since the request (or asks for a login: sessions do not survive a reboot).
  // A client on the setup access point usually never sees that (the access point drops, the
  // phone changes network): the steps stay on the page until the user closes them.
  async watchReboot(id) {
    const mine = () => this.rebooting?.id === id;
    while (mine() && !this.rebooting.back) {
      await new Promise((done) => setTimeout(done, 2000));
      const ctl = new AbortController();
      const timer = setTimeout(() => ctl.abort(), 3000);
      try {
        const res = await fetch("/api/status/system", { signal: ctl.signal });
        const back = res.status === 401 || (await res.json()).uptimeMs < Date.now() - id;
        if (mine()) this.rebooting.back = back;
      } catch (e) {
        // restarting, or out of reach
      } finally {
        clearTimeout(timer);
      }
    }
    if (!mine()) return; // closed by the user
    await this.checkSession();
    if (this.session.access) await this.loadConfig();
    this.refresh();
  },
  rebootHint() {
    const r = this.rebooting;
    if (!r) return "";
    if (r.back) return "It answers again from this page.";
    if (this.now - r.since < 30000) return "Waiting for the board to answer again…";
    return r.viaAp
      ? "The board does not answer this page. If your device has left the access point, follow the steps above."
      : "The board does not answer this page yet. If its address or network changed, follow the steps above.";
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
  // Uplinks are decoded with the saved payload definitions (same codec as the TTN formatter).
  decode(m, isUplink) {
    if (!isUplink) return "";
    try {
      const r = decodePayload(this.payloadDefs, m.fPort, m.bytes);
      if (r.errors) return r.errors.join("\n");
      return Object.keys(r.data).length ? JSON.stringify(r.data, null, 1) : "";
    } catch (e) {
      return "";
    }
  },
  // ---- GPS map: zoom and pan ----
  // The map is one SVG; zooming changes its viewBox. From DETAIL_ZOOM the 1:10m outlines,
  // lakes, rivers and towns replace the 1:50m overview; from LOCAL_ZOOM built-up areas and
  // roads are added. Both layer files are only downloaded when first needed.
  mapBox() {
    const e = this.map.EUROPE;
    return this.mapView || { x: 0, y: 0, w: e.width, h: e.height };
  },
  mapZoom() {
    return this.map ? this.map.EUROPE.width / this.mapBox().w : 1;
  },
  showDetail() {
    return !!this.mapDetail && this.mapZoom() >= DETAIL_ZOOM;
  },
  showLocal() {
    return !!this.mapLocal && this.mapZoom() >= LOCAL_ZOOM;
  },
  mapLoadLayers() {
    const zoom = this.mapZoom();
    const want = [];
    if (zoom >= DETAIL_ZOOM && !this.mapDetail) want.push(["mapDetail", () => import(/* webpackChunkName: "europe-map-detail" */ "./europe-map-detail")]);
    if (zoom >= LOCAL_ZOOM && !this.mapLocal) want.push(["mapLocal", () => import(/* webpackChunkName: "europe-map-local" */ "./europe-map-local")]);
    if (!want.length || this.mapLoading) return;
    this.mapLoading = true;
    Promise.all(want.map(([key, load]) => load().then((m) => (this[key] = m))))
      .catch(() => this.notify("Could not load the detailed map", true))
      .finally(() => {
        this.mapLoading = false;
        this.mapLoadLayers(); // zoomed further while loading
      });
  },
  setMapView(x, y, w) {
    const e = this.map.EUROPE;
    w = Math.min(e.width, Math.max(e.width / MAX_ZOOM, w));
    const h = (w * e.height) / e.width;
    x = Math.max(0, Math.min(e.width - w, x));
    y = Math.max(0, Math.min(e.height - h, y));
    this.mapView = { x, y, w, h };
    this.mapLoadLayers();
  },
  // Zoom by factor f, keeping map point (px, py) under the same screen position
  mapZoomAt(f, px, py) {
    const v = this.mapBox();
    const e = this.map.EUROPE;
    // clamp the factor first: clamping the width afterwards would move the anchor point
    f = Math.min(f, v.w / (e.width / MAX_ZOOM));
    f = Math.max(f, v.w / e.width);
    this.setMapView(px - (px - v.x) / f, py - (py - v.y) / f, v.w / f);
  },
  mapZoomCenter(f) {
    const v = this.mapBox();
    this.mapZoomAt(f, v.x + v.w / 2, v.y + v.h / 2);
  },
  mapReset() {
    this.mapView = null;
  },
  mapCenterOnPosition() {
    const pt = this.gpsPoint();
    if (!pt?.inside) return;
    const w = this.map.EUROPE.width / POSITION_ZOOM;
    const h = (w * this.map.EUROPE.height) / this.map.EUROPE.width;
    this.setMapView(pt.x - w / 2, pt.y - h / 2, w);
  },
  // Screen pixels per map unit (the SVG keeps its aspect ratio)
  mapPxPerUnit(el) {
    const v = this.mapBox();
    return Math.min(el.clientWidth / v.w, el.clientHeight / v.h) || 1;
  },
  mapClientToMap(el, cx, cy) {
    const r = el.getBoundingClientRect();
    const v = this.mapBox();
    const k = this.mapPxPerUnit(el);
    // centred content (preserveAspectRatio xMidYMid meet)
    const ox = (r.width - v.w * k) / 2, oy = (r.height - v.h * k) / 2;
    return [v.x + (cx - r.left - ox) / k, v.y + (cy - r.top - oy) / k];
  },
  mapWheel(ev) {
    const [px, py] = this.mapClientToMap(ev.currentTarget, ev.clientX, ev.clientY);
    this.mapZoomAt(Math.exp(-ev.deltaY * 0.002), px, py);
  },
  mapDblClick(ev) {
    const [px, py] = this.mapClientToMap(ev.currentTarget, ev.clientX, ev.clientY);
    this.mapZoomAt(ev.shiftKey ? 0.5 : 2, px, py);
  },
  // Drag to pan, two fingers to pinch-zoom. Pointer state lives on the element (not reactive).
  mapPointerDown(ev) {
    const el = ev.currentTarget;
    el.setPointerCapture(ev.pointerId);
    (el._pointers ||= new Map()).set(ev.pointerId, [ev.clientX, ev.clientY]);
  },
  mapPointerMove(ev) {
    const el = ev.currentTarget;
    const pts = el._pointers;
    if (!pts?.has(ev.pointerId)) return;
    const prev = [...pts.values()];
    const [lx, ly] = pts.get(ev.pointerId);
    pts.set(ev.pointerId, [ev.clientX, ev.clientY]);
    if (pts.size === 1) {
      const k = this.mapPxPerUnit(el);
      const v = this.mapBox();
      this.setMapView(v.x - (ev.clientX - lx) / k, v.y - (ev.clientY - ly) / k, v.w);
    } else if (pts.size === 2) {
      const now = [...pts.values()];
      const dist = (a) => Math.hypot(a[0][0] - a[1][0], a[0][1] - a[1][1]);
      const f = dist(now) / (dist(prev) || 1);
      const [px, py] = this.mapClientToMap(el, (now[0][0] + now[1][0]) / 2, (now[0][1] + now[1][1]) / 2);
      this.mapZoomAt(f, px, py);
    }
  },
  mapPointerUp(ev) {
    ev.currentTarget._pointers?.delete(ev.pointerId);
  },
  // Scale bar: a round distance that is at most ~120 px long
  mapScale(el) {
    if (!el || !this.map) return null;
    void this.mapView, this.mapResize;
    const pxPerKm = this.mapPxPerUnit(el) * (this.map.EUROPE.scale / KM_PER_DEG_LAT);
    const km = [1, 2, 5, 10, 20, 50, 100, 200, 500, 1000].filter((d) => d * pxPerKm <= 120).pop() || 1;
    return { label: `${km} km`, px: Math.round(km * pxPerKm) };
  },
  // Town labels: drawn by hand into the SVG (no Alpine templates inside <svg>). Only towns in
  // view, more of them (by Natural Earth scalerank) the further in, skipping overlapping labels.
  renderPlaces(g, svg) {
    const d = this.mapDetail;
    if (!d || !svg || !this.showDetail()) return (g.innerHTML = "");
    const v = this.mapBox();
    const k = this.mapPxPerUnit(svg); // px per map unit
    const f = d.DETAIL_FACTOR;
    const maxRank = Math.min(10, Math.floor(Math.log2(this.mapZoom()) * 1.8));
    const fontPx = 12;
    const placed = [];
    let out = "";
    for (const [name, dx, dy, rank] of d.PLACES) {
      if (rank > maxRank) break; // sorted by rank
      const x = dx / f, y = dy / f;
      if (x < v.x || x > v.x + v.w || y < v.y || y > v.y + v.h) continue;
      // label box in screen px, right of the dot
      const bx = (x - v.x) * k + 4, by = (y - v.y) * k - fontPx / 2, bw = name.length * fontPx * 0.58, bh = fontPx;
      if (placed.some((p) => bx < p[0] + p[2] && bx + bw > p[0] && by < p[1] + p[3] && by + bh > p[1])) continue;
      placed.push([bx - 4, by, bw + 4, bh]);
      const esc = name.replace(/&/g, "&amp;").replace(/</g, "&lt;");
      out += `<circle cx="${x}" cy="${y}" r="${2 / k}" class="map-place-dot"/>` + `<text x="${x + 4 / k}" y="${y}" dy="0.35em" font-size="${fontPx / k}" stroke-width="${3 / k}" class="map-place">${esc}</text>`;
      if (placed.length >= MAX_LABELS) break;
    }
    g.innerHTML = out;
  },
  // Marker radius in map units for a constant size on screen
  markerR(px) {
    return this.map ? (px * this.mapBox().w) / this.map.EUROPE.width : px;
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
      {
        label: "Last sent",
        value: g.lastSent ? `${g.lastSent.lat.toFixed(5)}, ${g.lastSent.lng.toFixed(5)}` : "-",
        hint: g.lastSent ? `${this.ago(g.lastSent.uptimeMs)}${g.lastSent.distanceM !== null ? `, moved ${g.lastSent.distanceM.toFixed(0)} m since` : ""}` : "no position uplink since boot",
      },
      { label: "Clock", value: g.clockSynced ? "from GPS" : "not from GPS", hint: `NMEA: ${g.nmea.chars} chars, ${g.nmea.failedChecksums} checksum errors` },
    ];
  },

  // lora.keys.missing (first value that is not set) as the Settings form names it
  keysMissingLabel() {
    return { devEui: "DevEUI", appKey: "AppKey", nwkKey: "NwkKey", devAddr: "DevAddr", nwkSKey: "NwkSKey", appSKey: "AppSKey" }[this.lora.keys?.missing] ?? "keys";
  },

  loraCards() {
    const l = this.lora;
    if (!l.fCnt) return [];
    const waiting = (l.queue?.uplink ?? 0) + (l.retry?.pending ?? 0); // manual uplinks and retries
    return [
      {
        label: "Session",
        value: l.joined ? "joined" : l.state === "waiting_for_keys" ? "waiting for keys" : l.running ? "not joined" : "LoRaWAN off",
        hint: l.joined ? `DevAddr ${l.devAddr}` : l.state === "waiting_for_keys" ? (l.keys?.rebootToJoin ? "keys saved: reboot to join" : "nothing is transmitted (Settings > LoRaWAN)") : `${l.joinAttempts} join attempts`,
      },
      { label: "Data rate", value: l.dataRate !== null ? `DR${l.dataRate}` : "-", hint: l.dataRate !== null ? DR[l.dataRate] : "" },
      { label: "Frame counters", value: `↑ ${l.fCnt.up}  ↓ ${l.fCnt.down}`, hint: l.lastUplink ? `last uplink ${this.ago(l.lastUplink.uptimeMs)}` : "no uplink yet" },
      { label: "Last downlink", value: l.lastDownlink ? `${l.lastDownlink.rssi.toFixed(0)} dBm` : "-", hint: l.lastDownlink ? `SNR ${l.lastDownlink.snr.toFixed(1)} dB, ${this.ago(l.lastDownlink.uptimeMs)}` : "none yet" },
      { label: "Queues", value: `↑ ${l.queue.uplink}  ↓ ${l.queue.downlink}`, hint: `uplink interval ${this.config.lora?.uplinkInterval ?? "-"} s` },
      {
        label: "Duty cycle",
        value: !l.dutyCycle?.msPerHour ? "no limit" : l.dutyCycle.waitMs ? `wait ${duration(l.dutyCycle.waitMs)}` : "free",
        hint: !l.dutyCycle?.msPerHour ? "" : `limit ${(l.dutyCycle.msPerHour / 36000).toFixed(2)} %, last airtime ${l.dutyCycle.lastAirtimeMs} ms${waiting ? `, ${waiting} uplink${waiting == 1 ? "" : "s"} waiting` : ""}`,
      },
      { label: "Last status", value: `${l.lastState}`, hint: STATUS[l.lastState] || "" },
      { label: "Activation", value: this.config.lora?.version ? `OTAA ${this.config.lora.version}` : "-", hint: this.config.lora ? `${this.config.lora.singleChannel ? "single-channel, " : ""}DevEUI ${this.config.lora.devEui}` : "" },
      {
        label: "Link check",
        value: !l.linkCheck.every ? "off" : l.linkCheck.last ? `${l.linkCheck.last.margin} dB, ${l.linkCheck.last.gateways} GW` : "no answer yet",
        hint: !l.linkCheck.every ? "" : `${l.linkCheck.failures ? `${l.linkCheck.failures} unanswered, ` : ""}every ${l.linkCheck.every} uplinks${l.linkCheck.last ? `, ${this.ago(l.linkCheck.last.uptimeMs)}` : ""}`,
      },
    ];
  },
  // Header badge: "bat 85%", "bat 3.92 V", "USB"; null without power monitoring
  powerBadge() {
    const p = this.power;
    if (!p) return null;
    const b = p.battery;
    if (!b.present) return { text: "USB", hint: "no battery", level: "ok" };
    const warn = b.warning ? BATTERY_WARNING[b.warning] || b.warning : null;
    const text = warn ? "bat ?" : b.percent !== null ? `bat ${b.percent}%` : `bat ${volts(b.voltageMv)}`;
    const low = !!warn || (!p.usb.present && ((b.percent !== null && b.percent < 15) || b.voltageMv < 3400 * (b.cells || 1)));
    const hint = warn ? `${volts(b.voltageMv)}: ${warn}` : `${volts(b.voltageMv)}, ${b.charging ? "charging" : p.usb.present ? "USB powered" : p.usb.present === null ? "no charger" : "discharging"}`;
    return { text: b.charging ? `${text} \u2191` : text, hint, level: low ? "low" : "ok" };
  },

  powerCards() {
    const p = this.power;
    if (!p) return [];
    const b = p.battery;
    const charge = b.chargeState ? CHARGE_STATE[b.chargeState] || b.chargeState : b.charging ? "charging" : p.pmu ? "not charging" : "no charger";
    const cells = b.cells > 1 ? `${b.cells}S, ` : "";
    return [
      { label: "Power source", value: p.source === "usb" ? "USB" : p.source === "battery" ? "Battery" : "unknown", hint: p.systemVoltageMv !== null ? `system ${volts(p.systemVoltageMv)}` : "" },
      b.present
        ? {
            label: "Battery",
            value: b.warning ? "check" : b.percent !== null ? `${b.percent} %` : volts(b.voltageMv),
            hint: b.warning ? `${cells}${volts(b.voltageMv)}: ${BATTERY_WARNING[b.warning] || b.warning}` : `${cells}${volts(b.voltageMv)}, ${charge}`,
            pct: b.percent ?? undefined,
          }
        : { label: "Battery", value: "none", hint: "not connected" },
      p.usb.present === null
        ? { label: "USB input", value: "not measured", hint: "no PMU on this board" }
        : { label: "USB input", value: p.usb.present ? volts(p.usb.voltageMv) : "not connected", hint: p.usb.present ? "VBUS" : "" },
      p.pmu
        ? { label: "Power management", value: p.pmu.model, hint: p.pmu.temperatureC !== null ? `chip temperature ${p.pmu.temperatureC} °C` : "" }
        : { label: "Board temperature", value: p.boardTemperatureC != null ? `${p.boardTemperatureC} °C` : "–", hint: "NTC sensor (no PMU on this board)" },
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
      ...(s.firmware ? [{ label: "Firmware", value: s.firmware.version, hint: `build ${s.firmware.env}` }] : []),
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
