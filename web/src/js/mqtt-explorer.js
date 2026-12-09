// MQTT explorer tab: connects to the device's broker over WebSocket (port 8080) and shows
// every topic as a tree, the latest value and a short history per topic, and can publish.
// The workflow follows MQTT-Explorer (https://github.com/thomasnordquist/MQTT-Explorer);
// the code is our own (MQTT-Explorer is CC BY-ND).
//
// mqtt.js (~100 KB gzipped) is only downloaded when this tab connects.

const HISTORY = 20; // messages kept per topic
const MAX_PAYLOAD = 8192; // bytes kept per message (longer payloads are truncated)

function newNode(name, path) {
  return { name, path, children: new Map(), count: 0, last: null, history: [] };
}

function decodePayload(bytes) {
  const truncated = bytes.length > MAX_PAYLOAD;
  const slice = truncated ? bytes.subarray(0, MAX_PAYLOAD) : bytes;
  let text = null;
  try {
    text = new TextDecoder("utf-8", { fatal: true }).decode(slice);
  } catch (e) {
    text = null; // binary
  }
  let json;
  if (text !== null && !truncated) {
    try {
      json = JSON.parse(text);
    } catch (e) {
      json = undefined;
    }
  }
  const hex = text === null ? Array.from(slice, (b) => b.toString(16).padStart(2, "0")).join(" ") : null;
  return { text, json, hex, size: bytes.length, truncated };
}

export function mqttExplorer() {
  // The topic tree lives outside Alpine's reactivity (it can get large and changes often);
  // `tick` is bumped to re-render.
  let root = newNode("", "");
  let client = null;

  return {
    tick: 0,
    state: "disconnected", // disconnected | connecting | connected | error
    error: "",
    url: `ws://${location.hostname || "192.168.4.1"}:8080`,
    user: "",
    password: "",
    subscription: "#",
    filter: "",
    expanded: { "": true },
    selected: "",
    totalMessages: 0,
    topicCount: 0,
    pub: { topic: "", payload: "", qos: 0, retain: false },

    initExplorer() {
      try {
        const saved = JSON.parse(sessionStorage.getItem("mqttExplorer") || "{}");
        if (saved.url) this.url = saved.url;
        if (saved.user) this.user = saved.user;
        if (saved.password) this.password = saved.password; // session only, gone when the tab closes
      } catch (e) {}
      if (!this.user && this.config?.auth?.enabled) this.user = this.config.auth.user;
    },

    async connect() {
      this.disconnect();
      this.state = "connecting";
      this.error = "";
      try {
        sessionStorage.setItem("mqttExplorer", JSON.stringify({ url: this.url, user: this.user, password: this.password }));
      } catch (e) {}
      const { default: mqtt } = await import(/* webpackChunkName: "mqtt" */ "mqtt");
      client = mqtt.connect(this.url, {
        username: this.user || undefined,
        password: this.password || undefined,
        clientId: `ttn-node-ui-${Math.random().toString(16).slice(2, 8)}`,
        reconnectPeriod: 3000,
        connectTimeout: 8000,
        protocolVersion: 4, // PicoMQTT speaks MQTT 3.1.1
      });
      client.on("connect", () => {
        this.state = "connected";
        this.error = "";
        client.subscribe(this.subscription || "#");
      });
      client.on("reconnect", () => (this.state = "connecting"));
      client.on("close", () => {
        if (this.state !== "error") this.state = client ? "connecting" : "disconnected";
      });
      client.on("error", (e) => {
        this.state = "error";
        // CONNACK 4/5: "Connection refused: Bad username or password" / "Not authorized"
        const rejected = /bad user ?name or password|not authori[sz]ed/i.test(e.message);
        this.error = rejected ? "Rejected by the broker: wrong user or password" : e.message;
        if (rejected && client) client.end(true); // don't retry with the same credentials
      });
      client.on("message", (topic, payload, packet) => this.onMessage(topic, payload, packet));
    },

    disconnect() {
      if (client) {
        const c = client;
        client = null;
        c.end(true);
      }
      this.state = "disconnected";
    },

    clear() {
      root = newNode("", "");
      this.totalMessages = 0;
      this.topicCount = 0;
      this.selected = "";
      this.tick++;
    },

    onMessage(topic, payload, packet) {
      const parts = topic.split("/");
      let node = root;
      root.count++;
      let path = "";
      for (const part of parts) {
        path = path ? `${path}/${part}` : part;
        if (!node.children.has(part)) {
          node.children.set(part, newNode(part, path));
        }
        node = node.children.get(part);
        node.count++;
      }
      if (!node.last) this.topicCount++;
      const msg = { ...decodePayload(payload), retain: packet.retain, qos: packet.qos, at: Date.now() };
      node.last = msg;
      node.history.unshift(msg);
      if (node.history.length > HISTORY) node.history.pop();
      this.totalMessages++;
      this.tick++;
    },

    // ---- tree view ----
    toggle(path) {
      this.expanded[path] = !this.expanded[path];
    },
    // Visible rows of the tree (depth-first). With a filter, matching topics and their
    // ancestors are shown expanded.
    rows() {
      void this.tick;
      const out = [];
      const f = this.filter.trim().toLowerCase();
      const matches = (n) => !f || n.path.toLowerCase().includes(f) || [...n.children.values()].some(matches);
      const walk = (node, depth) => {
        const children = [...node.children.values()].sort((a, b) => a.name.localeCompare(b.name));
        for (const c of children) {
          if (!matches(c)) continue;
          const hasChildren = c.children.size > 0;
          const open = f ? true : !!this.expanded[c.path];
          out.push({ path: c.path, name: c.name || "(empty)", depth, count: c.count, hasChildren, open, preview: c.last ? this.preview(c.last) : "" });
          if (hasChildren && open) walk(c, depth + 1);
        }
      };
      walk(root, 0);
      return out;
    },
    preview(m) {
      const s = m.text !== null ? m.text : `<${m.size} bytes binary>`;
      return s.length > 80 ? s.slice(0, 80) + "…" : s;
    },

    // ---- selection ----
    select(path) {
      this.selected = path;
      this.pub.topic = path;
    },
    node() {
      void this.tick;
      if (!this.selected) return null;
      let n = root;
      for (const part of this.selected.split("/")) {
        n = n.children.get(part);
        if (!n) return null;
      }
      return n;
    },
    pretty(m) {
      if (!m) return "";
      if (m.json !== undefined) return JSON.stringify(m.json, null, 2);
      if (m.text !== null) return m.text + (m.truncated ? "\n… (truncated)" : "");
      return m.hex + (m.truncated ? " …" : "");
    },
    clock: (t) => new Date(t).toLocaleTimeString(),

    // ---- publish ----
    formatPayload() {
      try {
        this.pub.payload = JSON.stringify(JSON.parse(this.pub.payload), null, 2);
      } catch (e) {
        this.notify("Payload is not valid JSON", true);
      }
    },
    publish() {
      if (!client || this.state !== "connected") return this.notify("Not connected", true);
      if (!this.pub.topic || /[#+]/.test(this.pub.topic)) return this.notify("Enter a topic without wildcards", true);
      client.publish(this.pub.topic, this.pub.payload, { qos: Number(this.pub.qos), retain: this.pub.retain }, (err) =>
        err ? this.notify(`Publish failed: ${err.message}`, true) : this.notify(`Published to ${this.pub.topic}`)
      );
    },
  };
}
