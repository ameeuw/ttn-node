// Tests for codec.js: node src/codec.spec.js
const assert = require("node:assert/strict");
const fs = require("fs");
const path = require("path");
const vm = require("vm");
const codec = require("./codec");

let failures = 0;
function test(name, fn) {
  try {
    fn();
    console.log("ok  ", name);
  } catch (e) {
    failures++;
    console.log("FAIL", name, "\n    ", e.message);
  }
}

// Defaults live in the firmware header; read them from there (single source).
const header = fs.readFileSync(path.join(__dirname, "../../include/default-payloads.h"), "utf8");
const DEFAULTS = JSON.parse(header.match(/R"json\(([\s\S]*?)\)json"/)[1]);
const byId = (id) => DEFAULTS.find((p) => p.id === id);
const ctx = { time: 1765370000, counter: 7, uptime: 3600 };

test("defaults are valid and fit DR0", () => {
  assert.equal(codec.validate(DEFAULTS), null);
  for (const p of DEFAULTS) assert.ok(codec.payloadSize(p) <= 51, `${p.id}: ${codec.payloadSize(p)} bytes`);
});

test("gps round trip", () => {
  const input = { gps: { position: { lat: 53.551086, lng: 9.993682, altM: 12.4, speedKmh: 47.3 }, satellites: 9, hdop: 0.97 } };
  const { bytes } = codec.encode(byId("gps"), input, ctx);
  assert.equal(bytes.length, 18);
  const r = codec.decode(DEFAULTS, 15, bytes);
  assert.deepEqual(r.data, { latitude: 53.551086, longitude: 9.993682, altitude: 12, speed: 47.3, satellites: 9, hdop: 1, time: 1765370000 });
});

test("missing values decode to null (integer sentinel)", () => {
  const { bytes } = codec.encode(byId("power"), { power: null }, ctx);
  const r = codec.decode(DEFAULTS, 17, bytes);
  assert.equal(r.data.batteryMv, null);
  assert.equal(r.data.pmuTemperature, null);
  assert.equal(r.data.time, 1765370000);
});

test("negative values and clamping", () => {
  const p = { id: "t", fPort: 1, source: { type: "interval", interval: 60 }, fields: [
    { name: "a", path: "a", type: "i8" }, { name: "b", path: "b", type: "u8" }, { name: "c", path: "c", type: "i16", scale: 100 }] };
  const { bytes } = codec.encode(p, { a: -500, b: 300, c: -12.345 });
  assert.deepEqual(bytes.slice(0, 2), [0x80, 0xfe]); // i8 min, u8 max-1 (max = no value)
  assert.deepEqual(codec.decode([p], 1, bytes).data, { a: -128, b: 254, c: -12.35 }); // -12.345 * 100 = -1234.5 exactly, rounded away from zero
  assert.deepEqual(codec.encode(p, { a: -2.5, b: 2.5 }).bytes.slice(0, 2), [0xfd, 3]); // like round()
  const c = (x) => codec.decode([p], 1, codec.encode(p, { c: x }).bytes).data.c;
  assert.equal(c(-1.255), -1.26); // -125.49999999999999 before rounding to 12 digits
  assert.equal(c(1.005), 1.01);
});

test("floats, offset, strings and booleans", () => {
  const p = { id: "f", fPort: 2, source: { type: "mqtt", topic: "x" }, fields: [
    { name: "f", path: "f", type: "f32" }, { name: "d", path: "d", type: "f64" },
    { name: "o", path: "o", type: "u8", scale: 2, offset: -40 }, { name: "s", path: "s", type: "u16" },
    { name: "b", path: "b", type: "u8" }, { name: "n", path: "n", type: "f32" }] };
  const { bytes } = codec.encode(p, { f: 21.37, d: -1234.5678901, o: -12.5, s: "512", b: true });
  assert.deepEqual(codec.decode([p], 2, bytes).data, { f: 21.37, d: -1234.5678901, o: -12.5, s: 512, b: 1, n: null });
});

test("unknown fPort and short payload", () => {
  assert.deepEqual(codec.decode(DEFAULTS, 99, [1]).warnings, ["no payload definition for fPort 99"]);
  assert.ok(codec.decode(DEFAULTS, 15, [1, 2, 3]).errors[0].includes("needs 18 bytes"));
});

test("validation errors", () => {
  const ok = byId("co2");
  assert.match(codec.validate([ok, { ...ok, id: "co2b" }]), /fPort 14 used by/);
  assert.match(codec.validate([{ ...ok, fields: [{ name: "x", path: "y", type: "u12" }] }]), /type one of/);
  assert.match(codec.validate([{ ...ok, source: { type: "interval", interval: 5 } }]), /interval 30-86400/);
  const big = { ...ok, fields: Array.from({ length: 30 }, (_, i) => ({ name: "f" + i, path: "x", type: "f64" })) };
  assert.match(codec.validate([big]), /240 bytes, max 222/);
});

test("data rates", () => {
  assert.deepEqual(codec.fittingDataRates(51), [0, 1, 2, 3, 4, 5]);
  assert.deepEqual(codec.fittingDataRates(52), [3, 4, 5]);
  assert.deepEqual(codec.fittingDataRates(116), [4, 5]);
});

test("generated TTN formatter decodes like decode()", () => {
  const src = codec.buildFormatter(DEFAULTS);
  const sandbox = {};
  vm.runInNewContext(src, sandbox);
  for (const p of DEFAULTS) {
    const { bytes } = codec.encode(p, { gps: { position: { lat: 1.5, lng: -2.25 } }, TRACER: { batteryVoltage: 13.37 } }, ctx);
    assert.deepEqual(JSON.parse(JSON.stringify(sandbox.decodeUplink({ fPort: p.fPort, bytes }))),
      JSON.parse(JSON.stringify(codec.decode(DEFAULTS, p.fPort, bytes))), p.id);
  }
  // ES5 only (TTN's JavaScript engine)
  assert.doesNotMatch(src, /=>|\blet\b|\bconst\b|`/);
});

test("device limit (single-channel network)", () => {
  const p = { ...byId("gps"), fields: Array.from({ length: 15 }, (_, i) => ({ name: "f" + i, path: "x", type: "f64" })) };
  assert.equal(codec.validate([p]), null); // 120 bytes <= 222
  assert.match(codec.validate([p], 115), /120 bytes, max 115/);
});

test("Tasmota (Berry) decoder lists every payload with its layout", () => {
  const src = codec.buildTasmotaDecoder(DEFAULTS);
  assert.match(src, /^class LwDecoTtnNode$/m);
  assert.match(src, /^LwDeco = LwDecoTtnNode$/m);
  assert.match(src, /static def decodeUplink\(Name, Node, RSSI, FPort, Bytes\)/);
  assert.match(src, /static def add_web_sensor\(\)/);
  for (const p of DEFAULTS) {
    const line = src.split("\n").find((l) => l.startsWith(`    [${JSON.stringify(p.id)}, ${p.fPort}, `));
    assert.ok(line, p.id);
    assert.ok(line.includes(`, ${codec.payloadSize(p)}, [`), `${p.id} size`);
    for (const f of p.fields) assert.ok(src.includes(`[${JSON.stringify(f.name)}, ${JSON.stringify(f.type)}, `), `${p.id}.${f.name}`);
  }
  // scale and offset are reals (Berry: int / int truncates)
  const one = codec.buildTasmotaDecoder([{ id: "t", fPort: 9, fields: [{ name: "a", path: "x", type: "i32", scale: 10000000 }, { name: "b", path: "y", type: "u8", offset: -40 }] }]);
  assert.ok(one.includes('["a", "i32", 10000000.0, 0.0]'));
  assert.ok(one.includes('["b", "u8", 1.0, -40.0]'));
  // no JavaScript leftovers
  assert.doesNotMatch(src, /=>|\bfunction\b|;\s*$/m);
});

if (failures) {
  console.log(`\n${failures} failed`);
  process.exit(1);
}
console.log("\nall passed");
