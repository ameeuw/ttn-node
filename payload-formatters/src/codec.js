/*******************************************************************************
 *
 *  Payload codec for ttn-node uplinks.
 *
 *  A payload definition ("schema") lists fields that are packed back to back, little
 *  endian, without padding:
 *
 *    { id, name, fPort, enabled, source: {...}, fields: [{ name, path, type, scale, offset }] }
 *
 *  Integer types (u8 i8 u16 i16 u32 i32) carry round((value - offset) * scale); the
 *  type's largest value is reserved for "no value" and decodes to null. Float types
 *  (f32 f64) carry the value as is (scale/offset still apply), NaN = no value.
 *
 *  The firmware has the matching encoder (src/payloads.cpp). This file is used by the
 *  web UI (decode, preview, validation) and generates the TTN uplink formatter
 *  (buildFormatter). The decode functions are ES5 so that they run in TTN's JS engine.
 *
 ******************************************************************************/

var TYPES = {
  u8: { size: 1, signed: false, int: true },
  i8: { size: 1, signed: true, int: true },
  u16: { size: 2, signed: false, int: true },
  i16: { size: 2, signed: true, int: true },
  u32: { size: 4, signed: false, int: true },
  i32: { size: 4, signed: true, int: true },
  f32: { size: 4, int: false },
  f64: { size: 8, int: false },
};

// Limits shared with the firmware (include/payloads.h)
var LIMITS = {
  maxPayloads: 16,
  maxFields: 32,
  maxBytes: 222, // EU868 DR4-5 (DR3: 115, DR0-2: 51)
  sourceTypes: ["mqtt", "gps", "interval"],
};

// EU868 maximum application payload per data rate (no FOpts)
var DR_MAX_BYTES = [51, 51, 51, 115, 222, 222];

// The decoder is kept as source text: it is both evaluated here and copied verbatim into the
// TTN formatter (Function.toString() would return minified code in the web UI build).
// ES5 only, no backticks. Uses TYPES.
var DECODER_SOURCE = String.raw`
// Largest wire value of an integer type; reserved as "no value".
function intRange(t) {
  var bits = t.size * 8;
  if (t.signed) return { min: -Math.pow(2, bits - 1), max: Math.pow(2, bits - 1) - 1 };
  return { min: 0, max: Math.pow(2, bits) - 1 };
}

function readUInt(bytes, offset, size) {
  var v = 0;
  for (var i = size - 1; i >= 0; i--) v = v * 256 + (bytes[offset + i] & 0xff);
  return v;
}

function readFloat(bytes, offset, size) {
  var sign, exp, frac;
  if (size === 4) {
    var bits = readUInt(bytes, offset, 4);
    sign = bits >= 0x80000000 ? -1 : 1;
    exp = Math.floor(bits / 0x800000) & 0xff;
    frac = bits % 0x800000;
    if (exp === 0xff) return frac ? NaN : sign * Infinity;
    if (exp === 0) return sign * frac * Math.pow(2, -149);
    return sign * (1 + frac / 0x800000) * Math.pow(2, exp - 127);
  }
  var lo = readUInt(bytes, offset, 4);
  var hi = readUInt(bytes, offset + 4, 4);
  sign = hi >= 0x80000000 ? -1 : 1;
  exp = Math.floor(hi / 0x100000) & 0x7ff;
  frac = (hi % 0x100000) * 0x100000000 + lo;
  if (exp === 0x7ff) return frac ? NaN : sign * Infinity;
  if (exp === 0) return sign * frac * Math.pow(2, -1074);
  return sign * (1 + frac / Math.pow(2, 52)) * Math.pow(2, exp - 1023);
}

function payloadSize(payload) {
  var n = 0;
  for (var i = 0; i < payload.fields.length; i++) n += TYPES[payload.fields[i].type].size;
  return n;
}

// Decodes one payload: { data, errors }
function decodePayload(payload, bytes) {
  var data = {};
  var offset = 0;
  if (bytes.length < payloadSize(payload))
    return { data: data, errors: ["payload '" + payload.id + "' needs " + payloadSize(payload) + " bytes, got " + bytes.length] };
  for (var i = 0; i < payload.fields.length; i++) {
    var f = payload.fields[i];
    var t = TYPES[f.type];
    var scale = f.scale || 1;
    var off = f.offset || 0;
    var value;
    if (t.int) {
      var raw = readUInt(bytes, offset, t.size);
      var r = intRange(t);
      if (t.signed && raw > r.max) raw -= Math.pow(2, t.size * 8);
      value = raw === r.max ? null : raw / scale + off;
    } else {
      value = readFloat(bytes, offset, t.size);
      if (value !== value) value = null;
      else {
        if (t.size === 4) value = parseFloat(value.toPrecision(7)); // f32: no fake digits
        value = value / scale + off;
      }
    }
    if (value !== null && off) value = parseFloat(value.toPrecision(12));
    data[f.name] = value;
    offset += t.size;
  }
  return { data: data, errors: [] };
}

// TTN-style result for one uplink: { data, warnings, errors? }
function decode(payloads, fPort, bytes) {
  for (var i = 0; i < payloads.length; i++) {
    if (payloads[i].fPort === fPort) {
      var r = decodePayload(payloads[i], bytes);
      var result = { data: r.data, warnings: [] };
      if (r.errors.length) result.errors = r.errors;
      return result;
    }
  }
  return { data: {}, warnings: ["no payload definition for fPort " + fPort] };
}
`;

var decoder = new Function(
  "TYPES",
  DECODER_SOURCE + "\nreturn { intRange: intRange, readUInt: readUInt, readFloat: readFloat, payloadSize: payloadSize, decodePayload: decodePayload, decode: decode };"
)(TYPES);
var intRange = decoder.intRange;
var payloadSize = decoder.payloadSize;
var decodePayload = decoder.decodePayload;
var decode = decoder.decode;

// ---------------------------------------------------------------------------
// Encoding (web UI preview and tests; the firmware encodes on the device)
// ---------------------------------------------------------------------------

// Value at a dotted path ("TRACER.batteryVoltage", "rails.0.voltageMv"), or undefined.
// Pseudo paths ($time, $counter, $uptime) come from `context`.
function resolvePath(input, path, context) {
  if (path.charAt(0) === "$") return context ? context[path.slice(1)] : undefined;
  var parts = path.split(".");
  var v = input;
  for (var i = 0; i < parts.length; i++) {
    if (v === null || typeof v !== "object") return undefined;
    v = v[parts[i]];
  }
  return v;
}

// Like round() in the firmware: halves away from zero (Math.round(-2.5) is -2). First to 12
// significant digits, so that -1.255 * 100 gives -126 on both sides even when the JSON parsers
// differ in the last bit (-125.49999999999999 here, -125.50000000000001 with ArduinoJson).
function roundHalfAway(x) {
  x = Number(x.toPrecision(12));
  return x < 0 ? -Math.round(-x) : Math.round(x);
}

function toNumber(v) {
  if (typeof v === "number") return v;
  if (typeof v === "boolean") return v ? 1 : 0;
  if (typeof v === "string" && v.trim() !== "" && !isNaN(Number(v))) return Number(v);
  return NaN;
}

// Returns { bytes, values } where values are the inputs as read (null = missing).
function encode(payload, input, context) {
  var bytes = new Uint8Array(payloadSize(payload));
  var view = new DataView(bytes.buffer);
  var offset = 0;
  var values = {};
  payload.fields.forEach(function (f) {
    var t = TYPES[f.type];
    var v = toNumber(resolvePath(input, f.path, context));
    values[f.name] = isNaN(v) ? null : v;
    var scale = f.scale || 1;
    var off = f.offset || 0;
    if (t.int) {
      var r = intRange(t);
      var w;
      if (isNaN(v)) w = r.max;
      else w = Math.min(r.max - 1, Math.max(r.min, roundHalfAway((v - off) * scale)));
      var u = w < 0 ? w + Math.pow(2, t.size * 8) : w;
      for (var i = 0; i < t.size; i++) {
        bytes[offset + i] = u % 256;
        u = Math.floor(u / 256);
      }
    } else {
      var x = isNaN(v) ? NaN : (v - off) * scale;
      if (t.size === 4) view.setFloat32(offset, x, true);
      else view.setFloat64(offset, x, true);
    }
    offset += t.size;
  });
  return { bytes: Array.from(bytes), values: values };
}

// ---------------------------------------------------------------------------
// Validation (same rules as the firmware; returns an error string or null)
// ---------------------------------------------------------------------------
var ID_RE = /^[a-z0-9_-]{1,16}$/;
var NAME_RE = /^[A-Za-z_][A-Za-z0-9_]{0,23}$/;

function validatePayload(p, where) {
  if (!ID_RE.test(p.id || "")) return where + ".id: 1-16 characters a-z 0-9 _ -";
  where = "payload '" + p.id + "'";
  if (p.name !== undefined && (typeof p.name !== "string" || p.name.length > 32)) return where + ": name max 32 characters";
  if (!Number.isInteger(p.fPort) || p.fPort < 1 || p.fPort > 223) return where + ": fPort 1-223";
  var s = p.source || {};
  if (LIMITS.sourceTypes.indexOf(s.type) < 0) return where + ": source.type one of " + LIMITS.sourceTypes.join(", ");
  if (s.type === "mqtt") {
    if (typeof s.topic !== "string" || !s.topic.length || s.topic.length > 64) return where + ": source.topic 1-64 characters";
    if (s.root !== undefined && (typeof s.root !== "string" || s.root.length > 32)) return where + ": source.root max 32 characters";
    if (s.minInterval !== undefined && (!Number.isInteger(s.minInterval) || s.minInterval < 0 || s.minInterval > 86400))
      return where + ": source.minInterval 0-86400 s";
  } else if (!Number.isInteger(s.interval) || s.interval < 30 || s.interval > 86400) {
    return where + ": source.interval 30-86400 s";
  }
  if (!Array.isArray(p.fields) || p.fields.length < 1 || p.fields.length > LIMITS.maxFields)
    return where + ": 1-" + LIMITS.maxFields + " fields";
  var names = {};
  for (var i = 0; i < p.fields.length; i++) {
    var f = p.fields[i];
    var fw = where + " field " + (i + 1);
    if (!NAME_RE.test(f.name || "")) return fw + ": name 1-24 characters, letters/digits/_ (not starting with a digit)";
    if (names[f.name]) return fw + ": duplicate name '" + f.name + "'";
    names[f.name] = true;
    if (typeof f.path !== "string" || !f.path.length || f.path.length > 64) return fw + " (" + f.name + "): path 1-64 characters";
    if (f.path.charAt(0) === "$" && ["$time", "$counter", "$uptime"].indexOf(f.path) < 0)
      return fw + " (" + f.name + "): unknown path " + f.path + " ($time, $counter, $uptime)";
    if (!TYPES[f.type]) return fw + " (" + f.name + "): type one of " + Object.keys(TYPES).join(" ");
    if (f.scale !== undefined && (typeof f.scale !== "number" || !isFinite(f.scale) || f.scale === 0))
      return fw + " (" + f.name + "): scale must be a non-zero number";
    if (f.offset !== undefined && (typeof f.offset !== "number" || !isFinite(f.offset)))
      return fw + " (" + f.name + "): offset must be a number";
  }
  if (payloadSize(p) > LIMITS.maxBytes) return where + ": " + payloadSize(p) + " bytes, max " + LIMITS.maxBytes;
  return null;
}

function validate(payloads) {
  if (!Array.isArray(payloads)) return "payloads must be an array";
  if (payloads.length > LIMITS.maxPayloads) return "max " + LIMITS.maxPayloads + " payloads";
  var ids = {};
  var ports = {};
  for (var i = 0; i < payloads.length; i++) {
    var err = validatePayload(payloads[i], "payload " + (i + 1));
    if (err) return err;
    if (ids[payloads[i].id]) return "duplicate id '" + payloads[i].id + "'";
    if (ports[payloads[i].fPort]) return "fPort " + payloads[i].fPort + " used by '" + ports[payloads[i].fPort] + "' and '" + payloads[i].id + "'";
    ids[payloads[i].id] = true;
    ports[payloads[i].fPort] = payloads[i].id;
  }
  return null;
}

// Data rates (EU868) a payload of `size` bytes fits, e.g. [0,1,2,3,4,5]
function fittingDataRates(size) {
  var out = [];
  for (var dr = 0; dr < DR_MAX_BYTES.length; dr++) if (size <= DR_MAX_BYTES[dr]) out.push(dr);
  return out;
}

// ---------------------------------------------------------------------------
// TTN uplink formatter: self-contained decodeUplink() with the definitions embedded
// ---------------------------------------------------------------------------
function buildFormatter(payloads) {
  var slim = payloads.map(function (p) {
    return {
      id: p.id,
      fPort: p.fPort,
      fields: p.fields.map(function (f) {
        var o = { name: f.name, type: f.type };
        if (f.scale !== undefined && f.scale !== 1) o.scale = f.scale;
        if (f.offset) o.offset = f.offset;
        return o;
      }),
    };
  });
  return [
    "// ttn-node uplink formatter, generated " + new Date().toISOString().slice(0, 10) + ".",
    "// Regenerate (web UI > Payloads > TTN formatter) after changing payload definitions.",
    "var PAYLOADS = " + JSON.stringify(slim) + ";",
    "var TYPES = " + JSON.stringify(TYPES) + ";",
    DECODER_SOURCE.trim(),
    "function decodeUplink(input) {\n  return decode(PAYLOADS, input.fPort, input.bytes);\n}",
    "",
  ].join("\n");
}

module.exports = {
  TYPES,
  LIMITS,
  DR_MAX_BYTES,
  payloadSize,
  decodePayload,
  decode,
  resolvePath,
  encode,
  validate,
  validatePayload,
  fittingDataRates,
  buildFormatter,
};
