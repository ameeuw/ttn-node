// Tests for web/src/js/settings-file.js: node --test web/test/settings-file.test.js
const test = require("node:test");
const assert = require("node:assert/strict");
const sf = require("../src/js/settings-file");

// What the device serves (shapes of GET /api/config, /api/payloads, /api/status/system)
const config = () => ({
  wifi: { apSsid: "conode_dev", apPasswordSet: true, staSsid: "home", staPasswordSet: true, hostname: "node-1", apChannel: 6 },
  lora: { joinEui: "0000000000000000", devEui: "70B3D57ED0000001", appKeySet: true, nwkKeySet: false, version: "1.0.x", uplinkInterval: 60, adr: true, singleChannel: false, linkCheckEvery: 10, linkCheckMaxFailures: 3 },
  mqtt: { prefix: "ludwig", statusInterval: 30, auth: false },
  auth: { enabled: true, user: "admin" },
  gps: { minDistance: 0, maxSilence: 3600 },
});
const payload = (id, fPort, extra = {}) => ({ id, name: "", fPort, enabled: true, source: { type: "mqtt", topic: `tele/${id}/SENSOR`, minInterval: 300 }, fields: [{ name: "time", path: "$time", type: "u32" }], ...extra });
const payloads = () => ({ payloads: [payload("a", 20), payload("b", 21)], defaults: false, limits: { maxStoredBytes: 6144 }, sources: { mqtt: true, interval: true } });
const system = (env = "ttgo-lora32-v2", mac = "AA:BB:CC:00:00:01") => ({ firmware: { version: "v0.1.1", env }, wifi: { mac } });
const device = (over = {}) => ({ config: config(), payloads: payloads(), system: system(), hasGps: false, ...over });
const exported = () => sf.buildExport({ config: config(), payloads: payloads(), system: system(), now: new Date("2026-12-16T10:20:30.456Z") });
const section = (plan, id) => plan.sections.find((s) => s.id === id);

test("export: marker, version, origin, sections", () => {
  const f = exported();
  assert.equal(f.format, "ttn-node-settings");
  assert.equal(f.formatVersion, "1.1");
  assert.equal(f.exportedAt, "2026-12-16T10:20:30Z");
  assert.deepEqual(f.source, { firmware: "v0.1.1", env: "ttgo-lora32-v2", hostname: "node-1", mac: "AA:BB:CC:00:00:01" });
  assert.deepEqual(Object.keys(f.sections), ["identity", "wifi", "lora", "gps", "mqtt", "payloads", "payloadDefaults", "auth"]);
  assert.equal(f.sections.payloadDefaults, false);
  assert.deepEqual(f.sections.identity, { hostname: "node-1", apSsid: "conode_dev", joinEui: "0000000000000000", devEui: "70B3D57ED0000001" });
  assert.deepEqual(f.sections.wifi, { staSsid: "home", apChannel: 6 });
  assert.deepEqual(f.sections.auth, { user: "admin" });
  assert.equal(f.sections.payloads.length, 2);
  assert.equal(sf.fileName(f), "ttn-node-node-1-2026-12-16.json");
  assert.deepEqual(JSON.parse(sf.serialize(f)), f);
});

test("export: file name falls back to the env and is safe", () => {
  assert.equal(sf.fileName({ source: { env: "tbeam" }, exportedAt: "2026-01-02T00:00:00Z" }), "ttn-node-tbeam-2026-01-02.json");
  assert.equal(sf.fileName({ source: { hostname: "../a b/c" }, exportedAt: "2026-01-02T00:00:00Z" }), "ttn-node-..-a-b-c-2026-01-02.json");
  assert.equal(sf.fileName({}), "ttn-node-settings-undated.json");
});

test("export: only known settings, never a secret", () => {
  // An API that (wrongly) returned secrets: none of it reaches the file
  const c = config();
  c.wifi.staPassword = "hunter2-wifi";
  c.wifi.apPassword = "hunter2-ap";
  c.lora.appKey = "000102030405060708090A0B0C0D0E0F";
  c.lora.nwkKey = "0F0E0D0C0B0A09080706050403020100";
  c.auth.password = "hunter2-admin";
  c.auth.hash = "pbkdf2-sha256$1000$abc$def";
  c.session = { devNonce: 12, appSKey: "AAAA" };
  const p = payloads();
  p.payloads[0].password = "hunter2-payload";
  const text = sf.serialize(sf.buildExport({ config: c, payloads: p, system: system() }));
  for (const s of ["hunter2", "000102030405060708090A0B0C0D0E0F", "0F0E0D0C0B0A09080706050403020100", "pbkdf2", "devNonce", "AAAA"]) assert.ok(!text.includes(s), s);
  // only "set" flags
  assert.deepEqual(JSON.parse(text).secrets, { appKey: true, nwkKey: false, staPassword: true, apPassword: true, adminPassword: true });
});

test("findSecrets: names that look like secrets with a text value", () => {
  assert.deepEqual(sf.findSecrets({ a: { staPassword: "x", appKey: "y", ok: [{ nwkSKey: "z" }], authHash: "h" }, secrets: { appKey: true }, hostname: "n" }), ["a.staPassword", "a.appKey", "a.ok[0].nwkSKey", "a.authHash"]);
  assert.deepEqual(sf.findSecrets(exported()), []);
});

test("parse: wrong files are refused with a reason", () => {
  const bad = (text, re) => {
    const r = sf.parseFile(text);
    assert.equal(r.ok, false);
    assert.match(r.error, re);
  };
  bad("", /empty/);
  bad('{"format": "ttn-node-settings", "formatVersion": "1.0", "sections": {', /not valid JSON/);
  bad("[1,2]", /format.*missing/);
  bad('{"sections": {}}', /format.*missing/);
  bad('{"format": "tasmota", "formatVersion": "1.0", "sections": {}}', /Not a ttn-node settings file/);
  bad('{"format": "ttn-node-settings", "sections": {}}', /formatVersion/);
  bad('{"format": "ttn-node-settings", "formatVersion": 1, "sections": {}}', /formatVersion/);
  bad('{"format": "ttn-node-settings", "formatVersion": "2.0", "sections": {}}', /format version 2\.0.*Update the firmware/);
  bad('{"format": "ttn-node-settings", "formatVersion": "0.9", "sections": {}}', /cannot read/);
  bad('{"format": "ttn-node-settings", "formatVersion": "1.0"}', /sections/);
  bad('{"format": "ttn-node-settings", "formatVersion": "1.0", "sections": []}', /sections/);
  bad(" ".repeat(sf.MAX_FILE_BYTES + 1) + "{}", /too large/);
});

test("parse: own export, newer minor version and unknown top-level entries", () => {
  const r = sf.parseFile(sf.serialize(exported()));
  assert.equal(r.ok, true);
  assert.deepEqual(r.notes, []);
  const newer = sf.parseFile(JSON.stringify({ ...exported(), formatVersion: "1.9", colour: "blue" }));
  assert.equal(newer.ok, true);
  assert.match(newer.notes[0], /newer firmware/);
  assert.match(newer.notes[1], /colour/);
});

test("plan: the board's own export changes nothing", () => {
  const plan = sf.planImport(exported(), device());
  assert.equal(plan.sameDevice, true);
  assert.equal(plan.sameEnv, true);
  assert.deepEqual(plan.warnings, []);
  for (const s of plan.sections) {
    assert.equal(s.present, true, s.id);
    assert.deepEqual(s.changes, [], s.id);
    assert.equal(s.checked, false, s.id);
  }
});

test("plan: changed settings become the request bodies, per section", () => {
  const d = device();
  d.config.wifi.hostname = "other";
  d.config.lora.devEui = "0000000000000000";
  d.config.lora.uplinkInterval = 300;
  d.config.lora.adr = false;
  d.config.mqtt.prefix = "x";
  d.config.gps.minDistance = 50;
  d.config.auth.user = "root";
  const plan = sf.planImport(exported(), d);
  assert.deepEqual(section(plan, "identity").body, { wifi: { hostname: "node-1" }, lora: { devEui: "70B3D57ED0000001" } });
  assert.deepEqual(section(plan, "identity").changes.map((c) => [c.key, c.from, c.to]), [["hostname", "other", "node-1"], ["devEui", "0000000000000000", "70B3D57ED0000001"]]);
  assert.match(section(plan, "identity").changes[1].note, /erases the saved LoRaWAN session/);
  assert.deepEqual(section(plan, "wifi").body, {});
  assert.deepEqual(section(plan, "lora").body, { lora: { uplinkInterval: 60, adr: true } });
  assert.deepEqual(section(plan, "mqtt").body, { mqtt: { prefix: "ludwig" } });
  assert.deepEqual(section(plan, "auth").body, { auth: { user: "admin" } });
  assert.equal(section(plan, "identity").checked, true);
  // GPS setting on a board without GPS: shown, not selected
  assert.deepEqual(section(plan, "gps").body, { gps: { minDistance: 0 } });
  assert.equal(section(plan, "gps").checked, false);
  assert.equal(sf.planImport(exported(), { ...d, hasGps: true }).sections.find((s) => s.id === "gps").checked, true);
  // apply order: LoRaWAN options before payloads, authentication last
  const order = plan.sections.map((s) => s.id);
  assert.ok(order.indexOf("lora") < order.indexOf("payloads"));
  assert.equal(order[order.length - 1], "auth");
});

test("plan: EUIs compare without separators and case", () => {
  const f = exported();
  f.sections.identity.devEui = "70:b3:d5:7e:d0:00:00:01";
  assert.deepEqual(section(sf.planImport(f, device()), "identity").changes, []);
});

test("plan: no request ever carries a secret", () => {
  const f = exported();
  f.sections.identity.appKey = "000102030405060708090A0B0C0D0E0F";
  f.sections.wifi.staPassword = "hunter2-wifi";
  f.sections.wifi.apPassword = "hunter2-ap";
  f.sections.wifi.apOpen = true;
  f.sections.lora.nwkKey = "0F0E0D0C0B0A09080706050403020100";
  f.sections.lora.clearNwkKey = true;
  f.sections.auth.password = "hunter2-admin";
  f.sections.auth.disable = true;
  const d = device();
  d.config.mqtt.prefix = "x";
  const plan = sf.planImport(f, d);
  const sent = JSON.stringify(plan.sections.map((s) => [s.body, s.payloads]));
  for (const s of ["hunter2", "0001020304", "0F0E0D0C", "apOpen", "clearNwkKey", "disable", "assword", "Key"]) assert.ok(!sent.includes(s), s);
  assert.match(section(plan, "wifi").ignored.join("\n"), /wifi\.staPassword \(keys and passwords are never imported\)/);
  assert.match(section(plan, "identity").ignored.join("\n"), /identity\.appKey \(keys and passwords are never imported\)/);
  assert.ok(section(plan, "auth").ignored.includes("auth.disable"));
  assert.deepEqual(section(plan, "mqtt").body, { mqtt: { prefix: "ludwig" } });
});

test("plan: unknown sections and keys and wrong types are ignored and named", () => {
  const f = exported();
  f.sections.display = { type: "ssd1306", rotation: 2 };
  f.sections.lora.txPower = 14;
  f.sections.lora.adr = "yes";
  f.sections.lora.uplinkInterval = 120;
  f.sections.identity.devEui = "70B3";
  f.sections.payloads[0].colour = "blue";
  f.sections.payloads[0].fields[0].unit = "s";
  f.sections.payloads[0].source.qos = 1;
  f.sections.mqtt = "on";
  const plan = sf.planImport(f, device());
  assert.match(plan.notes.join("\n"), /unknown sections\): display/);
  assert.deepEqual(section(plan, "lora").ignored, ["lora.adr (expected a boolean)", "lora.txPower"]);
  assert.deepEqual(section(plan, "lora").body, { lora: { uplinkInterval: 120 } });
  assert.deepEqual(section(plan, "identity").ignored, ["identity.devEui (expected 16 hex digits)"]);
  assert.deepEqual(section(plan, "payloads").ignored, ["payloads[0].colour", "payloads[0].source.qos", "payloads[0].fields[0].unit"]);
  assert.deepEqual(section(plan, "payloads").changes, []); // the unknown members are no change
  assert.equal(section(plan, "mqtt").present, false);
  assert.match(section(plan, "mqtt").summary, /not usable/);
});

test("plan: a file without some sections (partial file)", () => {
  const f = exported();
  delete f.sections.wifi;
  delete f.sections.payloads;
  const plan = sf.planImport(f, device());
  assert.equal(section(plan, "wifi").present, false);
  assert.equal(section(plan, "payloads").present, false);
  assert.equal(section(plan, "payloads").payloads, undefined);
});

test("plan: payload list diff by id", () => {
  const f = exported();
  f.sections.payloads = [payload("a", 20, { enabled: false }), payload("c", 22)];
  const s = section(sf.planImport(f, device()), "payloads");
  assert.deepEqual(s.changes.map((c) => [c.key, c.note.split(":")[0]]), [["a", "changed"], ["c", "fPort 22, MQTT tele/c/SENSOR, 1 fields"], ["b", "removed"]]);
  assert.equal(s.changes[1].to, "added");
  assert.equal(s.checked, true);
  assert.equal(s.payloads.length, 2);
  assert.match(s.summary, /2 definitions replace the 2 on the board/);
  // only the order differs
  const g = exported();
  g.sections.payloads.reverse();
  assert.deepEqual(section(sf.planImport(g, device()), "payloads").changes.map((c) => c.key), ["order"]);
  // key order inside a definition is no change
  const h = exported();
  h.sections.payloads = h.sections.payloads.map((p) => Object.fromEntries(Object.entries(p).reverse()));
  assert.deepEqual(section(sf.planImport(h, device()), "payloads").changes, []);
});

test("plan: a list larger than the board stores, and GPS payloads without GPS, are announced", () => {
  const f = exported();
  f.sections.payloads = Array.from({ length: 16 }, (_, i) =>
    payload(`p${i}`, 30 + i, { fields: Array.from({ length: 32 }, (_, j) => ({ name: `field_number_${j}`, path: `SENSOR.some.long.path.value${j}`, type: "f32", scale: 0.01 })) })
  );
  f.sections.payloads.push({ id: "pos", fPort: 99, enabled: true, source: { type: "gps", interval: 180 }, fields: [{ name: "lat", path: "position.lat", type: "f32" }] });
  const s = section(sf.planImport(f, device()), "payloads");
  assert.match(s.notes[0], /at most 6144: it will refuse this list and keep its own/);
  assert.match(s.notes[1], /no GPS/);
  assert.equal(s.payloads.length, 17); // still sent if selected: the device decides
});

test("plan: file from another board type or another board", () => {
  const f = exported();
  const d = device({ system: system("tbeam", "AA:BB:CC:00:00:02"), hasGps: true });
  d.config.wifi.hostname = "tbeam-1";
  d.config.gps.minDistance = 100;
  d.config.mqtt.prefix = "x";
  const plan = sf.planImport(f, d);
  assert.equal(plan.sameEnv, false);
  assert.match(plan.warnings[0], /another board type \(ttgo-lora32-v2; this board is tbeam\)/);
  assert.equal(section(plan, "identity").checked, false);
  assert.equal(section(plan, "identity").changes.length, 1); // still shown, can be ticked
  assert.equal(section(plan, "mqtt").checked, true);
  assert.equal(section(plan, "gps").checked, true);

  const twin = sf.planImport(f, { ...d, system: system("ttgo-lora32-v2", "AA:BB:CC:00:00:02") });
  assert.equal(twin.sameEnv, true);
  assert.equal(twin.sameDevice, false);
  assert.match(twin.warnings[0], /another board of the same type/);
  assert.equal(section(twin, "identity").checked, false);

  // origin unknown (hand-written file): nothing is held back, nothing is claimed
  delete f.source;
  const unknown = sf.planImport(f, d);
  assert.equal(unknown.sameDevice, null);
  assert.deepEqual(unknown.warnings, []);
  assert.equal(section(unknown, "identity").checked, true);
});

test("plan: MQTT login is not switched on without an admin password", () => {
  const f = exported();
  f.sections.mqtt.auth = true;
  const open = device();
  open.config.auth.enabled = false;
  const s = section(sf.planImport(f, open), "mqtt");
  assert.deepEqual(s.body, {});
  assert.match(s.notes[0], /no admin password/);
  assert.deepEqual(section(sf.planImport(f, device()), "mqtt").body, { mqtt: { auth: true } });
});

test("re-enter list: what the source had and this board lacks", () => {
  const f = exported();
  f.secrets.nwkKey = true;
  f.sections.mqtt.auth = true;
  const fresh = { wifi: { apSsid: "conode_dev", apPasswordSet: false, staSsid: "", staPasswordSet: false }, lora: { joinEui: "0000000000000000", devEui: "0000000000000000", appKeySet: false, nwkKeySet: false }, auth: { enabled: false } };
  const after = JSON.parse(JSON.stringify(fresh));
  after.wifi.staSsid = "home";
  after.lora.devEui = "70B3D57ED0000001";
  const list = sf.reenterList(f, fresh, after);
  assert.equal(list.length, 5);
  assert.match(list[0], /AppKey: enter it/);
  assert.match(list[1], /NwkKey/);
  assert.match(list[2], /WiFi password for 'home': enter it/);
  assert.match(list[3], /Access point password/);
  assert.match(list[4], /Admin password.*require login/);
});

test("re-enter list: nothing to do on the board the file came from", () => {
  assert.deepEqual(sf.reenterList(exported(), config(), config()), []);
  // the source had no secrets either: a fresh board needs none
  const f = exported();
  f.secrets = { appKey: false, nwkKey: false, staPassword: false, apPassword: false, adminPassword: false };
  const fresh = { wifi: { staSsid: "open-net", staPasswordSet: false, apPasswordSet: false }, lora: { appKeySet: false, nwkKeySet: false, devEui: "0", joinEui: "0" }, auth: { enabled: false } };
  assert.deepEqual(sf.reenterList(f, fresh, fresh), []);
});

test("re-enter list: stored secrets that now belong to something else", () => {
  const before = config();
  const after = config();
  after.wifi.staSsid = "office";
  after.lora.devEui = "70B3D57ED0000099";
  const list = sf.reenterList(exported(), before, after);
  assert.equal(list.length, 2);
  assert.match(list[0], /AppKey: the stored key belongs to the previous DevEUI/);
  assert.match(list[1], /WiFi password for 'office': the stored password belongs to 'home'/);
});

// ---- built-in payload definitions (format 1.1: sections.payloadDefaults) ----

const onDefaults = (list) => ({ ...payloads(), payloads: list || payloads().payloads, defaults: true });
const exportedFrom = (p) => sf.buildExport({ config: config(), payloads: p, system: system() });

test("export: records whether the board uses the built-in definitions, and still lists them", () => {
  const f = exportedFrom(onDefaults());
  assert.equal(f.sections.payloadDefaults, true);
  assert.equal(f.sections.payloads.length, 2);
  assert.equal(exportedFrom(payloads()).sections.payloadDefaults, false);
  assert.equal(sf.buildExport({ config: config(), payloads: undefined, system: system() }).sections.payloadDefaults, false);
});

test("plan: file on built-in definitions, board on built-in definitions: no change", () => {
  const s = section(sf.planImport(exportedFrom(onDefaults()), device({ payloads: onDefaults() })), "payloads");
  assert.deepEqual(s.changes, []);
  assert.equal(s.checked, false);
  assert.match(s.summary, /built-in definitions, as on this board: no change/);
  // also when this firmware's built-in definitions differ from the list in the file
  const other = section(sf.planImport(exportedFrom(onDefaults()), device({ payloads: onDefaults([payload("z", 99)]) })), "payloads");
  assert.deepEqual(other.changes, []);
  assert.equal(other.defaults, undefined);
  assert.equal(other.payloads, undefined);
});

test("plan: file on built-in definitions, board on an own list: back to the built-in ones", () => {
  const plan = sf.planImport(exportedFrom(onDefaults()), device());
  const s = section(plan, "payloads");
  assert.equal(s.defaults, true);
  assert.equal(s.payloads, undefined); // the list is not stored
  assert.equal(s.checked, true);
  assert.deepEqual(s.changes.map((c) => [c.key, c.from, c.to]), [["defaults", "own list (2)", "built-in definitions"]]);
  assert.match(s.summary, /the built-in definitions replace the 2 on the board/);
  assert.deepEqual(plan.notes, []); // payloadDefaults is no unknown section
  assert.deepEqual(sf.sectionRequest(s), { path: "/api/payloads/defaults", body: undefined });
  // the same list on both sides is still a change: the board follows its firmware again
  const same = section(sf.planImport(exportedFrom(onDefaults()), device({ payloads: { ...payloads(), defaults: false } })), "payloads");
  assert.equal(same.defaults, true);
});

test("plan: file with an own list, board on built-in definitions: the list is stored", () => {
  const f = exportedFrom(payloads());
  f.sections.payloads = [payload("a", 20), payload("c", 22)];
  const s = section(sf.planImport(f, device({ payloads: onDefaults() })), "payloads");
  assert.equal(s.defaults, undefined);
  assert.equal(s.payloads.length, 2);
  assert.equal(s.checked, true);
  assert.match(s.summary, /2 definitions replace the built-in definitions on the board/);
  assert.deepEqual(sf.sectionRequest(s), { path: "/api/payloads", body: { payloads: s.payloads } });
});

test("plan: file with an own list, board on an own list: as before", () => {
  const same = section(sf.planImport(exportedFrom(payloads()), device()), "payloads");
  assert.deepEqual(same.changes, []);
  const f = exportedFrom(payloads());
  f.sections.payloads.pop();
  const s = section(sf.planImport(f, device()), "payloads");
  assert.match(s.summary, /1 definitions replace the 2 on the board/);
  assert.deepEqual(sf.sectionRequest(s).path, "/api/payloads");
});

test("plan: a 1.0 file (no payloadDefaults) behaves as before, a wrong flag is ignored", () => {
  const f = exportedFrom(onDefaults());
  f.formatVersion = "1.0";
  delete f.sections.payloadDefaults;
  assert.equal(sf.parseFile(JSON.stringify(f)).ok, true);
  // same list as the built-in one: no change, the board stays on its built-in definitions
  assert.deepEqual(section(sf.planImport(f, device({ payloads: onDefaults() })), "payloads").changes, []);
  // board on an own, different list: the file's list is stored
  const s = section(sf.planImport(f, device({ payloads: { ...payloads(), payloads: [payload("x", 50)] } })), "payloads");
  assert.equal(s.defaults, undefined);
  assert.equal(s.payloads.length, 2);
  f.sections.payloadDefaults = "yes";
  const w = section(sf.planImport(f, device({ payloads: { ...payloads(), payloads: [payload("x", 50)] } })), "payloads");
  assert.deepEqual(w.ignored, ["payloadDefaults (expected a boolean)"]);
  assert.equal(w.payloads.length, 2);
});

test("apply: the request of each kind of section", () => {
  const d = device();
  d.config.mqtt.prefix = "x";
  const s = section(sf.planImport(exported(), d), "mqtt");
  assert.deepEqual(sf.sectionRequest(s), { path: "/api/config", body: { mqtt: { prefix: "ludwig" } } });
});
