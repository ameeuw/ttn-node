// Settings file (Settings > Export and import): the pure logic, without browser or device.
//
// The file is put together in the browser from what the device already serves (GET /api/config,
// GET /api/payloads, GET /api/status/system) and applied through the same checked endpoints the
// Settings and Payloads tabs use (POST /api/config, POST /api/payloads). The device never builds
// or parses the file, so it needs no heap for it and validates every value as before.
//
// No secrets: the API never returns keys, passwords or the password hash, and the file is built
// from a list of known settings (not from "everything except ..."). On import only those known
// settings are sent; a key or password in a hand-edited file is ignored and reported.
//
// CommonJS, like payload-formatters/src/codec.js: bundled by webpack for the web UI and run by
// Node for the tests (node --test web/test/settings-file.test.js).

const FORMAT = "ttn-node-settings";
const FORMAT_MAJOR = 1;
const FORMAT_MINOR = 1; // 1.1: sections.payloadDefaults
const MAX_FILE_BYTES = 256 * 1024; // the largest real file is ~30 KB (16 payloads with 32 fields)

const EUI = "eui"; // 16 hex digits, compared without separators and case

// File section -> settings in it -> where each goes in POST /api/config {wifi, lora, mqtt, auth, gps}.
// The order is the order in which sections are applied:
//  - lora before payloads: the single-channel setting limits the payload size
//  - auth last: a new user name logs every session out
const SECTIONS = [
  {
    id: "identity",
    label: "Board identity",
    hint: "What tells this board apart from others: take it over only for the same or a replacement board.",
    keys: {
      hostname: { group: "wifi", type: "string", label: "Hostname" },
      apSsid: { group: "wifi", type: "string", label: "Access point name" },
      joinEui: { group: "lora", type: EUI, label: "JoinEUI", note: "changing it erases the saved LoRaWAN session and DevNonce counter" },
      devEui: { group: "lora", type: EUI, label: "DevEUI", note: "changing it erases the saved LoRaWAN session and DevNonce counter" },
    },
  },
  {
    id: "wifi",
    label: "WiFi",
    keys: {
      staSsid: { group: "wifi", type: "string", label: "Network to join" },
      apChannel: { group: "wifi", type: "number", label: "Access point channel" },
    },
  },
  {
    id: "lora",
    label: "LoRaWAN options",
    keys: {
      uplinkInterval: { group: "lora", type: "number", label: "Uplink interval (s)" },
      adr: { group: "lora", type: "boolean", label: "ADR" },
      singleChannel: { group: "lora", type: "boolean", label: "Single-channel network", note: "takes effect after a reboot, with a new join" },
      linkCheckEvery: { group: "lora", type: "number", label: "Link check every N uplinks" },
      linkCheckMaxFailures: { group: "lora", type: "number", label: "Rejoin after N unanswered checks" },
    },
  },
  {
    id: "gps",
    label: "GPS",
    keys: {
      minDistance: { group: "gps", type: "number", label: "Minimum distance (m)" },
      maxSilence: { group: "gps", type: "number", label: "Heartbeat (s)" },
    },
  },
  {
    id: "mqtt",
    label: "MQTT",
    keys: {
      prefix: { group: "mqtt", type: "string", label: "Topic prefix" },
      statusInterval: { group: "mqtt", type: "number", label: "Status interval (s)" },
      auth: { group: "mqtt", type: "boolean", label: "Require login" },
    },
  },
  // sections.payloads is the list. sections.payloadDefaults (format 1.1) = true says that the board
  // used the built-in definitions: an import then puts the board back on its built-in definitions
  // (POST /api/payloads/defaults) instead of storing the list, which is in the file to be read
  // and for firmware that only knows format 1.0. Without the flag the list is stored.
  { id: "payloads", label: "Payload definitions", list: true },
  {
    id: "auth",
    label: "Authentication",
    keys: { user: { group: "auth", type: "string", label: "Admin user name", note: "with a password set, changing it logs this browser out" } },
  },
];

// What is deliberately not in the file. `was` reads the "set" flag of GET /api/config.
const SECRETS = [
  { id: "appKey", label: "LoRaWAN AppKey", was: (c) => !!c.lora?.appKeySet },
  { id: "nwkKey", label: "LoRaWAN NwkKey (LoRaWAN 1.1)", was: (c) => !!c.lora?.nwkKeySet },
  { id: "staPassword", label: "WiFi network password", was: (c) => !!c.wifi?.staPasswordSet },
  { id: "apPassword", label: "Access point password", was: (c) => !!c.wifi?.apPasswordSet },
  { id: "adminPassword", label: "Admin password (web UI, API, MQTT login)", was: (c) => !!c.auth?.enabled },
];
const NOT_INCLUDED = "Keys and passwords are not in this file: LoRaWAN AppKey/NwkKey, the LoRaWAN session and join counters, WiFi and access point passwords, the admin password. 'secrets' only says which of them were set on the board; enter them again by hand.";

const TOP_LEVEL = ["format", "formatVersion", "exportedAt", "source", "note", "secrets", "sections"];
const PAYLOAD_KEYS = ["id", "name", "fPort", "enabled", "source", "fields"];
const SOURCE_KEYS = ["type", "topic", "root", "minInterval", "interval"];
const FIELD_KEYS = ["name", "path", "type", "scale", "offset"];
// Never taken from a file, wherever it stands and whatever it holds
const SECRET_NAME = /pass(word|phrase)?|secret|token|hash|(app|nwk|apps|nwks|fnwksint|snwksint)s?key|^psk$|^pw$/i;

const isObject = (v) => v !== null && typeof v === "object" && !Array.isArray(v);
const normEui = (v) => String(v).replace(/[\s:-]/g, "").toUpperCase();
const sectionById = (id) => SECTIONS.find((s) => s.id === id);
const PAYLOAD_DEFAULTS = "payloadDefaults"; // sibling of sections.payloads, see SECTIONS

function typeOk(type, v) {
  if (type === EUI) return typeof v === "string" && /^[0-9A-F]{16}$/.test(normEui(v));
  if (type === "number") return typeof v === "number" && Number.isFinite(v);
  return typeof v === type;
}
const same = (type, a, b) => (type === EUI ? normEui(a) === normEui(b) : a === b);

// JSON with sorted object keys: equal content gives equal text
function canonical(v) {
  if (Array.isArray(v)) return `[${v.map(canonical).join(",")}]`;
  if (isObject(v)) return `{${Object.keys(v).sort().map((k) => `${JSON.stringify(k)}:${canonical(v[k])}`).join(",")}}`;
  return JSON.stringify(v);
}

// Paths of members whose name looks like a secret and that hold a text (the "...Set" flags and
// the `secrets` block hold booleans only). Used as a last check on every export, and by the tests.
function findSecrets(value, path = "") {
  const out = [];
  if (Array.isArray(value)) value.forEach((v, i) => out.push(...findSecrets(v, `${path}[${i}]`)));
  else if (isObject(value))
    for (const [k, v] of Object.entries(value)) {
      const p = path ? `${path}.${k}` : k;
      if (typeof v === "string" && SECRET_NAME.test(k)) out.push(p);
      else out.push(...findSecrets(v, p));
    }
  return out;
}

// ---- export ----

// The settings of one section as GET /api/config reports them
function sectionFromConfig(section, config) {
  const out = {};
  for (const [key, k] of Object.entries(section.keys)) {
    const v = config?.[k.group]?.[key];
    if (v !== undefined && v !== null) out[key] = v;
  }
  return out;
}

// One payload definition with the known members only; `unknown` collects the others
function cleanPayload(p, unknown, where) {
  const pick = (from, keys, at) => {
    const out = {};
    for (const [k, v] of Object.entries(from)) {
      if (keys.includes(k)) out[k] = v;
      else unknown?.push(`${at}.${k}`);
    }
    return out;
  };
  if (!isObject(p)) return p; // not a definition: the device says so
  const out = pick(p, PAYLOAD_KEYS, where);
  if (isObject(out.source)) out.source = pick(out.source, SOURCE_KEYS, `${where}.source`);
  if (Array.isArray(out.fields)) out.fields = out.fields.map((f, i) => (isObject(f) ? pick(f, FIELD_KEYS, `${where}.fields[${i}]`) : f));
  return out;
}

// config: GET /api/config, payloads: GET /api/payloads, system: GET /api/status/system (.system)
function buildExport({ config, payloads, system, now = new Date() }) {
  const sections = {};
  for (const s of SECTIONS) {
    sections[s.id] = s.list ? (payloads?.payloads || []).map((p) => cleanPayload(p)) : sectionFromConfig(s, config);
    if (s.list) sections[PAYLOAD_DEFAULTS] = payloads?.defaults === true;
  }
  const file = {
    format: FORMAT,
    formatVersion: `${FORMAT_MAJOR}.${FORMAT_MINOR}`,
    exportedAt: now.toISOString().replace(/\.\d+Z$/, "Z"),
    source: {
      firmware: system?.firmware?.version ?? null,
      env: system?.firmware?.env ?? null,
      hostname: config?.wifi?.hostname ?? null,
      mac: system?.wifi?.mac ?? null,
    },
    note: NOT_INCLUDED,
    secrets: Object.fromEntries(SECRETS.map((s) => [s.id, s.was(config || {})])),
    sections,
  };
  const leaked = findSecrets(file);
  if (leaked.length) throw new Error(`refusing to export: ${leaked.join(", ")} looks like a secret`);
  return file;
}

const serialize = (file) => `${JSON.stringify(file, null, 2)}\n`;

// ttn-node-<hostname or env>-<date>.json
function fileName(file) {
  const name = String(file.source?.hostname || file.source?.env || "settings").replace(/[^0-9A-Za-z._-]+/g, "-").replace(/^-+|-+$/g, "").slice(0, 40) || "settings";
  return `ttn-node-${name}-${String(file.exportedAt || "").slice(0, 10) || "undated"}.json`;
}

// ---- import: read ----

// {ok: true, file, notes[]} or {ok: false, error}
function parseFile(text) {
  const fail = (error) => ({ ok: false, error });
  if (typeof text !== "string" || !text.trim()) return fail("The file is empty.");
  if (text.length > MAX_FILE_BYTES) return fail(`The file is too large for a settings file (${text.length} bytes, at most ${MAX_FILE_BYTES}).`);
  let file;
  try {
    file = JSON.parse(text);
  } catch (e) {
    return fail(`Not a settings file: it is not valid JSON (${e.message}).`);
  }
  if (!isObject(file) || file.format !== FORMAT) return fail(`Not a ttn-node settings file: "format": "${FORMAT}" is missing.`);
  const m = /^(\d+)\.(\d+)$/.exec(typeof file.formatVersion === "string" ? file.formatVersion : "");
  if (!m) return fail('Not a usable settings file: "formatVersion" is missing or not of the form "1.0".');
  const major = Number(m[1]);
  const minor = Number(m[2]);
  if (major > FORMAT_MAJOR) return fail(`This file has format version ${file.formatVersion}; this firmware reads version ${FORMAT_MAJOR}.x. Update the firmware of this board first.`);
  if (major < FORMAT_MAJOR) return fail(`This file has format version ${file.formatVersion}, which this firmware cannot read (it reads ${FORMAT_MAJOR}.x).`);
  if (!isObject(file.sections)) return fail('Not a usable settings file: "sections" is missing.');
  const notes = [];
  if (minor > FORMAT_MINOR) notes.push(`The file was written by a newer firmware (format ${file.formatVersion}): entries this firmware does not know are ignored.`);
  const extra = Object.keys(file).filter((k) => !TOP_LEVEL.includes(k));
  if (extra.length) notes.push(`Ignored (unknown): ${extra.join(", ")}`);
  return { ok: true, file, notes };
}

// ---- import: preview ----

// What importing `file` would change on a device.
// device: {config (GET /api/config), payloads (GET /api/payloads), system (GET /api/status/system .system), hasGps}
// Returns {source, sameDevice, sameEnv, warnings[], notes[], sections[]}; a section:
//   {id, label, hint, present, checked, changes: [{key, label, from, to, note}], ignored[], notes[],
//    body (POST /api/config) or payloads (POST /api/payloads) or defaults (POST /api/payloads/defaults),
//    summary}; sectionRequest() turns one into its request
function planImport(file, device) {
  const config = device.config || {};
  const src = isObject(file.source) ? file.source : {};
  const env = device.system?.firmware?.env ?? null;
  const mac = device.system?.wifi?.mac ?? null;
  const sameEnv = !src.env || !env || src.env === env;
  const sameDevice = !!src.mac && !!mac ? String(src.mac).toUpperCase() === String(mac).toUpperCase() : null; // null = unknown
  const warnings = [];
  const notes = [];
  if (!sameEnv) warnings.push(`This file comes from another board type (${src.env}; this board is ${env}). Settings that do not fit this board are not selected: check the list before applying.`);
  else if (sameDevice === false) warnings.push("This file comes from another board of the same type. Its identity (hostname, access point name, DevEUI, JoinEUI) is not selected: two boards must not share a DevEUI.");

  const unknownSections = Object.keys(file.sections).filter((id) => !sectionById(id) && id !== PAYLOAD_DEFAULTS);
  if (unknownSections.length) notes.push(`Ignored (unknown sections): ${unknownSections.join(", ")}`);

  const sections = SECTIONS.map((s) => {
    const raw = file.sections[s.id];
    const out = { id: s.id, label: s.label, hint: s.hint || "", present: raw !== undefined, checked: false, changes: [], ignored: [], notes: [], summary: "" };
    if (!out.present) return { ...out, summary: "not in the file" };

    if (s.list) {
      if (!Array.isArray(raw)) return { ...out, present: false, summary: "not usable: expected a list", ignored: [s.id] };
      const unknown = [];
      const next = raw.map((p, i) => cleanPayload(p, unknown, `payloads[${i}]`));
      out.ignored = unknown;
      const current = (device.payloads?.payloads || []).map((p) => cleanPayload(p));
      const onDefaults = device.payloads?.defaults === true;
      const flag = file.sections[PAYLOAD_DEFAULTS];
      if (flag !== undefined && typeof flag !== "boolean") out.ignored.push(`${PAYLOAD_DEFAULTS} (expected a boolean)`);
      if (flag === true) {
        // The source board used the built-in definitions: so does this board afterwards. Its own
        // built-in ones, which another firmware version may define differently than the file lists.
        if (onDefaults) return { ...out, summary: "built-in definitions, as on this board: no change" };
        out.defaults = true;
        out.changes.push({ key: "defaults", label: "Definitions", from: `own list (${current.length})`, to: "built-in definitions", note: "the list stored on the board is dropped" });
        out.summary = `the built-in definitions replace the ${current.length} on the board`;
        out.checked = true;
        return out;
      }
      const byId = new Map(current.map((p) => [p.id, p]));
      const ids = new Set();
      for (const p of next) {
        const id = isObject(p) ? p.id : undefined;
        ids.add(id);
        const old = byId.get(id);
        if (!old) out.changes.push({ key: String(id), label: `'${id}'`, from: null, to: "added", note: describePayload(p) });
        else if (canonical(old) !== canonical(p)) out.changes.push({ key: String(id), label: `'${id}'`, from: describePayload(old), to: describePayload(p), note: "changed" });
      }
      for (const p of current) if (!ids.has(p.id)) out.changes.push({ key: String(p.id), label: `'${p.id}'`, from: describePayload(p), to: null, note: "removed: it is not in the file" });
      // Same definitions in another order: the order is kept in the list, so it is a change too
      if (!out.changes.length && canonical(current) !== canonical(next)) out.changes.push({ key: "order", label: "order", from: null, to: "as in the file", note: "" });
      out.payloads = next;
      const bytes = JSON.stringify(next).length;
      const max = device.payloads?.limits?.maxStoredBytes;
      if (max && bytes > max) out.notes.push(`About ${bytes} bytes to store, the board keeps at most ${max}: it will refuse this list and keep its own.`);
      if (!device.hasGps && next.some((p) => p?.source?.type === "gps")) out.notes.push("The file has payloads with a GPS source; this board has no GPS, they will not be sent.");
      out.summary = out.changes.length ? `${next.length} definitions replace the ${onDefaults ? "built-in definitions" : current.length} on the board` : "no change";
      out.checked = out.changes.length > 0;
      return out;
    }

    if (!isObject(raw)) return { ...out, present: false, summary: "not usable: expected an object", ignored: [s.id] };
    const body = {};
    for (const [key, v] of Object.entries(raw)) {
      const k = s.keys[key];
      if (!k) {
        out.ignored.push(SECRET_NAME.test(key) ? `${s.id}.${key} (keys and passwords are never imported)` : `${s.id}.${key}`);
        continue;
      }
      if (!typeOk(k.type, v)) {
        out.ignored.push(`${s.id}.${key} (expected ${k.type === EUI ? "16 hex digits" : `a ${k.type}`})`);
        continue;
      }
      const from = config[k.group]?.[key];
      if (from !== undefined && same(k.type, from, v)) continue;
      // MQTT login uses the admin password, which is not in the file
      if (s.id === "mqtt" && key === "auth" && v === true && !config.auth?.enabled) {
        out.notes.push("'Require login' is not switched on: this board has no admin password. Set one, then switch it on under Settings > MQTT.");
        continue;
      }
      out.changes.push({ key, label: k.label, from: from ?? null, to: k.type === EUI ? normEui(v) : v, note: k.note || "" });
      (body[k.group] ||= {})[key] = k.type === EUI ? normEui(v) : v;
    }
    out.body = body;
    out.summary = out.changes.length ? `${out.changes.length} change${out.changes.length === 1 ? "" : "s"}` : "no change";
    out.checked = out.changes.length > 0;
    // Not selected by default: what belongs to one board
    if (s.id === "identity" && (sameDevice === false || !sameEnv)) out.checked = false;
    if (s.id === "gps" && !device.hasGps) {
      out.checked = false;
      out.notes.push("This board has no GPS.");
    }
    return out;
  });

  return { source: src, exportedAt: typeof file.exportedAt === "string" ? file.exportedAt : null, sameDevice, sameEnv, warnings, notes, sections };
}

// The request that applies one section of the plan: {path, body}
function sectionRequest(s) {
  if (s.defaults) return { path: "/api/payloads/defaults", body: undefined };
  if (s.payloads) return { path: "/api/payloads", body: { payloads: s.payloads } };
  return { path: "/api/config", body: s.body };
}

function describePayload(p) {
  if (!isObject(p)) return "not a definition";
  const s = isObject(p.source) ? p.source : {};
  const src = s.type === "mqtt" ? `MQTT ${s.topic}` : `${s.type} every ${s.interval} s`;
  return `fPort ${p.fPort}, ${src}, ${Array.isArray(p.fields) ? p.fields.length : 0} fields${p.enabled === false ? ", disabled" : ""}`;
}

// ---- import: what still has to be entered by hand ----

// file: the imported file; before/after: GET /api/config before and after the import.
// Only what the source board had and this board lacks (or holds for something else) is listed.
function reenterList(file, before, after) {
  const had = isObject(file.secrets) ? file.secrets : {};
  const out = [];
  const b = before || {};
  const a = after || {};
  const euiChanged = !!b.lora && !!a.lora && (normEui(b.lora.devEui) !== normEui(a.lora.devEui) || normEui(b.lora.joinEui) !== normEui(a.lora.joinEui));
  if (!a.lora?.appKeySet) {
    if (had.appKey) out.push("LoRaWAN AppKey: enter it under Settings > LoRaWAN (the board transmits nothing without it).");
  } else if (euiChanged) out.push("LoRaWAN AppKey: the stored key belongs to the previous DevEUI/JoinEUI. Enter the key of this device under Settings > LoRaWAN.");
  if (had.nwkKey && !a.lora?.nwkKeySet) out.push("LoRaWAN NwkKey: the source board used LoRaWAN 1.1. Choose version 1.1 and enter the NwkKey under Settings > LoRaWAN.");
  const ssid = a.wifi?.staSsid || "";
  if (ssid) {
    const ssidChanged = !!b.wifi && b.wifi.staSsid !== ssid;
    if (ssidChanged && a.wifi.staPasswordSet) out.push(`WiFi password for '${ssid}': the stored password belongs to ${b.wifi.staSsid ? `'${b.wifi.staSsid}'` : "another network"}. Enter the right one under Settings > WiFi before rebooting.`);
    else if (had.staPassword && !a.wifi.staPasswordSet) out.push(`WiFi password for '${ssid}': enter it under Settings > WiFi before rebooting.`);
  }
  if (had.apPassword && !a.wifi?.apPasswordSet) out.push("Access point password: the source board's access point had one, this one is open. Set it under Settings > WiFi.");
  if (had.adminPassword && !a.auth?.enabled) {
    const mqtt = file.sections?.mqtt?.auth === true ? " Then switch on 'require login' under Settings > MQTT again." : "";
    out.push(`Admin password: the source board had one, this board's web UI and API are open. Set it under Settings > Authentication.${mqtt}`);
  }
  return out;
}

module.exports = {
  FORMAT,
  FORMAT_MAJOR,
  FORMAT_MINOR,
  MAX_FILE_BYTES,
  SECTIONS,
  SECRETS,
  buildExport,
  serialize,
  fileName,
  findSecrets,
  parseFile,
  planImport,
  sectionRequest,
  reenterList,
  canonical,
};
