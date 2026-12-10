// Helper for mock-api.py: encodes like the device. stdin {payload, input, ctx} -> {bytes, values}
const codec = require("../../payload-formatters/src/codec");
let s = "";
process.stdin.on("data", (d) => (s += d)).on("end", () => {
  const { payload, input, ctx } = JSON.parse(s);
  const err = codec.validatePayload(payload, "payload");
  if (err) return process.stdout.write(JSON.stringify({ error: err }));
  const p = payload.source.type === "mqtt" && payload.source.root && input && typeof input[payload.source.root] === "object" ? input[payload.source.root] : input;
  process.stdout.write(JSON.stringify(codec.encode(payload, p, ctx)));
});
