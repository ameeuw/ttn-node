// Payloads tab: edit the uplink payload definitions (payloads.h on the device), preview the
// encoding against current or pasted source data, export the TTN uplink formatter.
// Nested Alpine component inside app(): uses the parent's run(), notify(), busy, tab.
import * as codec from "../../../payload-formatters/src/codec";
import { api, post } from "./api";

const clone = (x) => JSON.parse(JSON.stringify(x));
const PSEUDO = [
  { path: "$time", label: "UTC time (s), 0 = clock not set" },
  { path: "$counter", label: "per-payload counter" },
  { path: "$uptime", label: "seconds since boot" },
];
const MAX_PATHS = 400;

// Leaf paths of a JSON value with a sample value each: [{path, value}]
function flattenPaths(value, prefix = "", out = []) {
  if (out.length >= MAX_PATHS) return out;
  if (value !== null && typeof value === "object") {
    const entries = Array.isArray(value) ? value.slice(0, 10).map((v, i) => [String(i), v]) : Object.entries(value);
    for (const [k, v] of entries) flattenPaths(v, prefix ? `${prefix}.${k}` : k, out);
  } else if (prefix) {
    out.push({ path: prefix, value });
  }
  return out;
}

// MQTT topic filter with + and # wildcards
function topicMatches(filter, topic) {
  const f = filter.split("/");
  const t = topic.split("/");
  for (let i = 0; i < f.length; i++) {
    if (f[i] === "#") return true;
    if (i >= t.length || (f[i] !== "+" && f[i] !== t[i])) return false;
  }
  return f.length === t.length;
}
const fullPath = (root, path) => (root ? `${root}.${path}` : path);

// Definition as the firmware stores it: no empty optional members, numbers as numbers
function cleanDef(d) {
  const s = { type: d.source.type };
  if (s.type === "mqtt") {
    s.topic = d.source.topic;
    if (d.source.root) s.root = d.source.root;
    s.minInterval = Number(d.source.minInterval) || 0;
  } else {
    s.interval = Number(d.source.interval);
  }
  const out = { id: d.id, fPort: Number(d.fPort), enabled: !!d.enabled, source: s, fields: [] };
  if (d.name) out.name = d.name;
  for (const f of d.fields) {
    const o = { name: f.name, path: f.path, type: f.type };
    if (f.scale !== "" && f.scale !== undefined && f.scale !== null && Number(f.scale) !== 1) o.scale = Number(f.scale);
    if (f.offset !== "" && f.offset !== undefined && f.offset !== null && Number(f.offset) !== 0) o.offset = Number(f.offset);
    out.fields.push(o);
  }
  return out;
}

export function payloadEditor() {
  return {
    saved: [], // definitions on the device
    draft: [], // edited copy
    defaults: false,
    limits: {},
    sources: { mqtt: true, gps: false, interval: true },
    status: {}, // id -> /api/status/payloads entry
    suggestions: { suggestions: [] }, // /api/payloads/suggestions (sensor detection)
    sel: 0,
    loaded: false,
    preview: { input: "", result: null, error: "", paths: [], forId: null },
    types: Object.keys(codec.TYPES),
    typeSize: (t) => codec.TYPES[t]?.size || 0,

    async initPayloads() {
      await this.loadPayloads();
      const refresh = () => this.tab === "payloads" && (this.loadStatus(), this.loadSuggestions());
      setInterval(refresh, 5000);
      this.$watch("tab", refresh);
      window.addEventListener("payloads-changed", () => this.loadPayloads()); // settings import
    },
    async loadPayloads() {
      try {
        const r = await api("/api/payloads");
        this.saved = r.payloads;
        this.draft = clone(r.payloads);
        this.defaults = r.defaults;
        this.limits = r.limits;
        this.sources = r.sources;
        this.sel = Math.min(this.sel, Math.max(0, this.draft.length - 1));
        this.loaded = true;
        this.payloadDefs = r.payloads; // parent: decoding in the LoRaWAN tab
        this.loadStatus();
        if (this.tab === "payloads") this.loadSuggestions();
      } catch (e) {
        this.notify(`Loading payloads failed: ${e.message}`, true);
      }
    },
    async loadStatus() {
      try {
        const r = await api("/api/status/payloads");
        this.status = Object.fromEntries(r.payloads.map((p) => [p.id, p]));
        this.statusUptimeMs = r.uptimeMs;
      } catch (e) {
        /* offline: the header shows it */
      }
    },

    get current() {
      return this.draft[this.sel];
    },
    get dirty() {
      return JSON.stringify(this.draft.map(cleanDef)) !== JSON.stringify(this.saved.map(cleanDef));
    },
    get validation() {
      try {
        return codec.validate(this.draft.map(cleanDef), this.limits.maxBytes);
      } catch (e) {
        return e.message;
      }
    },
    size(d) {
      return d.fields.reduce((n, f) => n + this.typeSize(f.type), 0);
    },
    // over the device's limit (single-channel network) or not sendable at the slowest DRs
    tooBig(d) {
      return this.size(d) > (this.limits.maxBytes || codec.LIMITS.maxBytes);
    },
    sizeWarn(d) {
      return this.tooBig(d) || this.size(d) > codec.DR_MAX_BYTES[0];
    },
    drText(d) {
      if (this.limits.singleChannel)
        return this.tooBig(d) ? `too large for the single-channel network (max ${this.limits.maxBytes} bytes)` : "fits the single-channel network";
      const drs = codec.fittingDataRates(this.size(d));
      if (!drs.length) return "too large for any data rate";
      return drs[0] === 0 ? "fits all data rates" : `needs DR${drs[0]} or faster (max ${codec.DR_MAX_BYTES[drs[0] - 1]} bytes below)`;
    },
    sourceText(d) {
      const s = d.source;
      if (s.type === "mqtt") return `MQTT ${s.topic}${s.minInterval ? `, max every ${s.minInterval} s` : ""}`;
      if (s.type === "gps") return `GPS every ${s.interval} s`;
      return `every ${s.interval} s`;
    },
    stateText(d) {
      const st = this.status[d.id];
      if (!d.enabled) return "disabled";
      if (!st) return "";
      if (st.pending) return "queued, waiting for the radio";
      if (st.note) return st.note;
      if (st.lastUplink) return `sent ${this.sinceText(st.lastUplink.uptimeMs)}`;
      return d.source.type === "mqtt" ? "waiting for a message" : "due";
    },
    sinceText(ms) {
      if (!ms || !this.statusUptimeMs) return "";
      const s = Math.max(0, Math.round((this.statusUptimeMs - ms) / 1000));
      return s < 120 ? `${s} s ago` : s < 7200 ? `${Math.round(s / 60)} min ago` : `${Math.round(s / 3600)} h ago`;
    },

    // ---- editing ----
    select(i) {
      this.sel = i;
      this.loadPreview();
    },
    addPayload() {
      if (this.draft.length >= (this.limits.maxPayloads || 16)) return this.notify("Maximum number of payloads reached", true);
      const used = new Set(this.draft.map((d) => d.fPort));
      let fPort = 20;
      while (used.has(fPort)) fPort++;
      let n = 1;
      while (this.draft.some((d) => d.id === `payload${n}`)) n++;
      this.draft.push({
        id: `payload${n}`,
        name: "",
        fPort,
        enabled: false,
        source: { type: "mqtt", topic: "tele/+/SENSOR", root: "", minInterval: 300 },
        fields: [{ name: "time", path: "$time", type: "u32" }],
      });
      this.select(this.draft.length - 1);
    },
    duplicatePayload() {
      const d = clone(this.current);
      let n = 2;
      while (this.draft.some((x) => x.id === `${d.id.slice(0, 13)}-${n}`)) n++;
      d.id = `${d.id.slice(0, 13)}-${n}`;
      const used = new Set(this.draft.map((x) => x.fPort));
      while (used.has(d.fPort)) d.fPort = (d.fPort % 223) + 1;
      d.enabled = false;
      this.draft.splice(this.sel + 1, 0, d);
      this.select(this.sel + 1);
    },
    async removePayload() {
      if (!(await this.ask(`Remove payload '${this.current.id}'? (Takes effect when saved.)`, { ok: "Remove" }))) return;
      this.draft.splice(this.sel, 1);
      this.sel = Math.max(0, this.sel - 1);
    },
    setSourceType(type) {
      const s = this.current.source;
      s.type = type;
      if (type === "mqtt") {
        s.topic = s.topic || "tele/+/SENSOR";
        s.minInterval = s.minInterval ?? 300;
      } else {
        s.interval = s.interval || (type === "gps" ? 180 : 3600);
      }
      this.preview.result = null;
      this.loadPreview();
    },
    addField() {
      if (this.current.fields.length >= (this.limits.maxFields || 32)) return;
      this.current.fields.push({ name: `field${this.current.fields.length + 1}`, path: "", type: "u16" });
    },
    moveField(i, delta) {
      const f = this.current.fields;
      const j = i + delta;
      if (j < 0 || j >= f.length) return;
      [f[i], f[j]] = [f[j], f[i]];
    },
    removeField(i) {
      this.current.fields.splice(i, 1);
    },
    discard() {
      this.draft = clone(this.saved);
      this.sel = Math.min(this.sel, Math.max(0, this.draft.length - 1));
    },
    async save() {
      const err = this.validation;
      if (err) return this.notify(err, true);
      const res = await this.run(() => post("/api/payloads", { payloads: this.draft.map(cleanDef) }), "Payloads saved");
      if (res?.ok) await this.loadPayloads();
    },
    async resetDefaults() {
      if (!(await this.ask("Replace all payload definitions with the built-in defaults?", { ok: "Replace" }))) return;
      const res = await this.run(() => post("/api/payloads/defaults"), "Defaults restored");
      if (res?.ok) await this.loadPayloads();
    },

    // ---- suggestions (sensor detection) ----
    // The device only watches the broker for new fields while this is polled (Payloads tab open).
    async loadSuggestions() {
      try {
        this.suggestions = await api("/api/payloads/suggestions");
      } catch (e) {
        /* offline, or firmware without sensor detection */
      }
    },
    // The draft definition a suggested topic belongs to: same root, topic filter matches
    suggestionTarget(g) {
      return this.draft.find((d) => d.source.type === "mqtt" && (d.source.root || "") === (g.source.root || "") && topicMatches(d.source.topic, g.source.topic));
    },
    // Suggestions without the fields the draft already has (the device leaves out the saved ones)
    suggestionGroups() {
      return (this.suggestions.suggestions || [])
        .map((g) => {
          const have = new Set();
          for (const d of this.draft)
            if (d.source.type === "mqtt" && topicMatches(d.source.topic, g.source.topic))
              d.fields.forEach((f) => have.add(fullPath(d.source.root, f.path)));
          return { ...g, fields: g.fields.filter((f) => !have.has(fullPath(g.source.root, f.path))) };
        })
        .filter((g) => g.fields.length);
    },
    suggestionAge(g) {
      const s = Math.max(0, Math.round((this.suggestions.uptimeMs - g.uptimeMs) / 1000));
      return s < 120 ? `${s} s ago` : `${Math.round(s / 60)} min ago`;
    },
    // Adds one suggested field (or all of a topic) to the draft: to the definition of that
    // topic, or to a new one. Takes effect when saved, like every other edit.
    addSuggestion(g, field = null) {
      let d = this.suggestionTarget(g);
      if (!d) {
        if (this.draft.length >= (this.limits.maxPayloads || 16)) return this.notify("Maximum number of payloads reached", true);
        const used = new Set(this.draft.map((x) => x.fPort));
        let fPort = 20;
        while (used.has(fPort)) fPort++;
        // tele/<device>/SENSOR -> id "<device>"
        const parts = g.source.topic.split("/");
        const device = parts.length > 2 ? parts[1] : parts[0];
        const base = device.toLowerCase().replace(/[^a-z0-9_-]/g, "").slice(0, 16) || "sensor";
        let id = base;
        for (let n = 2; this.draft.some((x) => x.id === id); n++) id = `${base.slice(0, 13)}-${n}`;
        d = {
          id,
          name: `${device} ${parts.length > 2 ? parts.slice(2).join("/") : ""}`.trim().slice(0, 32),
          fPort,
          enabled: true,
          source: { type: "mqtt", topic: g.source.topic, root: g.source.root || "", minInterval: 300 },
          fields: [{ name: "time", path: "$time", type: "u32" }],
        };
        this.draft.push(d);
      }
      for (const f of field ? [field] : g.fields) {
        if (d.fields.length >= (this.limits.maxFields || 32)) {
          this.notify(`Maximum number of fields reached in '${d.id}'`, true);
          break;
        }
        let name = f.name;
        for (let n = 2; d.fields.some((x) => x.name === name); n++) name = `${f.name.slice(0, 22)}${n}`;
        const o = { name, path: f.path, type: f.type };
        if (f.scale) o.scale = f.scale;
        // keep a trailing $time field last, as in the built-in definitions
        const last = d.fields[d.fields.length - 1];
        d.fields.splice(last && last.path === "$time" ? d.fields.length - 1 : d.fields.length, 0, o);
      }
      this.select(this.draft.indexOf(d));
    },

    // ---- preview ----
    // Encodes the current (unsaved) definition on the device. Without own input the device
    // uses the current source data (last MQTT message / status document).
    async loadPreview(useInput = false, send = false) {
      const d = this.current;
      if (!d) return;
      const body = { payload: cleanDef(d), send };
      if (useInput) {
        try {
          body.input = JSON.parse(this.preview.input);
        } catch (e) {
          this.preview.error = `Input is not valid JSON: ${e.message}`;
          return;
        }
      }
      const forId = d.id;
      try {
        const r = await post("/api/payloads/test", body);
        if (this.current?.id !== forId) return;
        if (!useInput) this.preview.input = JSON.stringify(r.input, null, 2);
        this.preview.paths = flattenPaths(r.input);
        this.preview.result = r;
        this.preview.error = "";
        this.preview.forId = forId;
        if (send) this.notify("Uplink queued");
      } catch (e) {
        if (this.current?.id !== forId) return;
        this.preview.result = null;
        this.preview.error = e.message;
        if (!useInput && d.source.type === "mqtt") this.preview.paths = [];
      }
    },
    pathOptions() {
      return [...PSEUDO.map((p) => ({ path: p.path, value: p.label })), ...this.preview.paths];
    },
    // Rows: field, value read by the device, value decoded from the bytes by the JS codec
    previewRows() {
      const r = this.preview.result;
      if (!r || this.preview.forId !== this.current?.id) return [];
      const def = cleanDef(this.current);
      if (codec.payloadSize(def) !== r.size) return []; // definition edited since
      const decoded = codec.decodePayload(def, r.bytes).data;
      return def.fields.map((f) => ({ name: f.name, input: r.values[f.name], decoded: decoded[f.name] }));
    },
    // Does the JS encoder produce the same bytes as the device? (catches codec drift)
    encoderCheck() {
      const r = this.preview.result;
      if (!r || this.preview.forId !== this.current?.id) return null;
      const def = cleanDef(this.current);
      if (codec.payloadSize(def) !== r.size) return null;
      const ctx = {};
      const values = {};
      def.fields.forEach((f) => {
        if (f.path.startsWith("$")) ctx[f.path.slice(1)] = r.values[f.name];
        values[f.name] = r.values[f.name];
      });
      // encode from the values the device read (same numbers, same rounding rules)
      const flat = { fields: def.fields.map((f) => ({ ...f, path: f.path.startsWith("$") ? f.path : f.name })) };
      const js = codec.encode({ ...def, ...flat }, values, ctx).bytes;
      return JSON.stringify(js) === JSON.stringify(r.bytes);
    },
    hexBytes(bytes) {
      return (bytes || []).map((b) => b.toString(16).padStart(2, "0")).join(" ");
    },
    fmt(v) {
      return v === null || v === undefined ? "null" : typeof v === "number" ? String(+v.toPrecision(10)) : String(v);
    },

    // ---- Tasmota LoRaWAN bridge decoder (Berry) ----
    downloadTasmotaDecoder() {
      const a = document.createElement("a");
      a.href = URL.createObjectURL(new Blob([codec.buildTasmotaDecoder(this.saved)], { type: "text/plain" }));
      a.download = "ttn-node.be";
      a.click();
      URL.revokeObjectURL(a.href);
    },

    // ---- TTN formatter ----
    formatter() {
      return codec.buildFormatter(this.saved);
    },
    async copyFormatter() {
      try {
        await navigator.clipboard.writeText(this.formatter());
        this.notify("Formatter copied");
      } catch (e) {
        this.notify("Copy failed (clipboard needs https or localhost); use Download", true);
      }
    },
    downloadFormatter() {
      const a = document.createElement("a");
      a.href = URL.createObjectURL(new Blob([this.formatter()], { type: "text/javascript" }));
      a.download = "ttn-node-uplink-formatter.js";
      a.click();
      URL.revokeObjectURL(a.href);
    },
  };
}
