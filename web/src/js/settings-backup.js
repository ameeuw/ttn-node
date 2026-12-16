// Settings > Export and import: saves the settings as a file and reads such a file back.
// The file is put together and taken apart here in the browser (settings-file.js); the device
// is asked and told through the endpoints the Settings and Payloads tabs use, one request per
// section, so it checks every value as before and a refused section keeps its old settings.
// Nested Alpine component inside app(): uses the parent's run(), notify(), busy, loadConfig(),
// loadRebootPlan(), reboot(), rebootRequired, checkSession().
import * as sf from "./settings-file";
import { api, post } from "./api";

export function settingsBackup() {
  return {
    text: "", // the file as text: for windows that can neither download nor pick a file
    textOpen: false,
    imp: null, // {name, error} | {name, file, before, plan, notes[], checked{}, results, reenter[], reboot}

    // What the file is made of and compared with
    async device() {
      const [config, payloads, system, gps] = await Promise.all([api("/api/config"), api("/api/payloads"), api("/api/status/system"), api("/api/status/gps")]);
      return { config, payloads, system: system.system, hasGps: !!gps.gps };
    },

    // ---- export ----
    async buildFile() {
      return sf.buildExport(await this.device());
    },
    async exportSettings() {
      const file = await this.run(() => this.buildFile());
      if (!file) return;
      this.text = sf.serialize(file);
      const a = document.createElement("a");
      a.href = URL.createObjectURL(new Blob([this.text], { type: "application/json" }));
      a.download = sf.fileName(file);
      a.click();
      URL.revokeObjectURL(a.href);
      this.notify(`Settings exported: ${a.download}`);
    },
    async showText() {
      this.textOpen = !this.textOpen;
      if (!this.textOpen || this.text) return;
      const file = await this.run(() => this.buildFile());
      if (file) this.text = sf.serialize(file);
    },

    // ---- import: read and preview ----
    async readFile(ev) {
      const f = ev.target.files?.[0];
      ev.target.value = ""; // the same file can be chosen again
      if (!f) return;
      if (f.size > sf.MAX_FILE_BYTES) return (this.imp = { name: f.name, error: `The file is too large for a settings file (${f.size} bytes, at most ${sf.MAX_FILE_BYTES}).` });
      let text;
      try {
        text = await f.text();
      } catch (e) {
        return (this.imp = { name: f.name, error: `The file could not be read: ${e.message}` });
      }
      await this.preview(text, f.name);
    },
    async preview(text, name) {
      const parsed = sf.parseFile(text);
      if (!parsed.ok) return (this.imp = { name, error: parsed.error });
      const before = await this.run(() => this.device());
      if (!before) return;
      const plan = sf.planImport(parsed.file, before);
      this.imp = {
        name,
        file: parsed.file,
        before,
        plan,
        notes: [...parsed.notes, ...plan.notes, ...plan.sections.filter((s) => s.ignored.length).map((s) => `Ignored (unknown or not importable): ${s.ignored.join(", ")}`)],
        checked: Object.fromEntries(plan.sections.map((s) => [s.id, s.checked])),
        results: null,
        reenter: [],
        reboot: false,
      };
    },
    sourceText() {
      const s = this.imp?.plan?.source || {};
      const from = [s.env, s.hostname ? `'${s.hostname}'` : "", s.firmware ? `firmware ${s.firmware}` : ""].filter(Boolean).join(", ");
      const at = this.imp?.plan?.exportedAt;
      return `${from || "origin unknown"}${at ? `, exported ${at.replace("T", " ").replace("Z", " UTC")}` : ""}`;
    },
    selectable(s) {
      return s.present && s.changes.length > 0;
    },
    anySelected() {
      return !!this.imp?.plan?.sections.some((s) => this.selectable(s) && this.imp.checked[s.id]);
    },
    show(v) {
      return v === null || v === undefined ? "–" : v === "" ? "(empty)" : String(v);
    },

    // ---- import: apply ----
    // One request per section, in the order of settings-file.js. A section the device refuses
    // keeps its previous settings (the endpoints check everything before they store anything);
    // the others are still applied.
    async apply() {
      const imp = this.imp;
      if (!imp?.plan || imp.results) return;
      const results = {};
      let reboot = false;
      this.busy = true;
      try {
        for (const s of imp.plan.sections) {
          if (!s.present) continue;
          if (!this.selectable(s)) continue; // "no change" stands there already
          if (!imp.checked[s.id]) results[s.id] = { state: "skipped", text: "skipped (not selected)" };
          else
            try {
              const res = s.payloads ? await post("/api/payloads", { payloads: s.payloads }) : await post("/api/config", s.body);
              reboot = reboot || !!res.rebootRequired;
              results[s.id] = { state: "applied", text: res.rebootRequired ? "applied (takes effect after a reboot)" : "applied" };
            } catch (e) {
              // A request body over the web server's limit is refused before the handler sees it
              const why = /^413\b/.test(e.message) ? "too large for the board" : e.message;
              results[s.id] = { state: "failed", text: `failed, the board keeps its previous settings: ${why}` };
            }
        }
        imp.results = results;
        await this.checkSession(); // a changed user name logs this browser out
        await this.loadConfig();
        const after = await api("/api/config").catch(() => null);
        imp.reenter = after ? sf.reenterList(imp.file, imp.before.config, after) : [];
        if (results.payloads?.state === "applied") window.dispatchEvent(new CustomEvent("payloads-changed"));
        if (reboot) {
          this.rebootRequired = true;
          imp.reboot = true;
          await this.loadRebootPlan();
        }
      } finally {
        this.busy = false;
      }
      const failed = Object.values(results).filter((r) => r.state === "failed").length;
      const applied = Object.values(results).filter((r) => r.state === "applied").length;
      this.notify(failed ? `Import: ${applied} applied, ${failed} failed` : applied ? "Import applied" : "Nothing to import", failed > 0);
    },
  };
}
