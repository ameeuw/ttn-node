# Mock of the device API for UI development without a board (e.g. GPS fix indoors).
#   npm run build && python3 scripts/mock-api.py build   -> http://127.0.0.1:8765/
import http.server, json, os, re, subprocess, sys
BUILD = sys.argv[1]
now = 1796840000
gps = {"present": True, "fix": True, "position": {"lat": 52.52, "lng": 13.405, "altM": 34.0, "speedKmh": 0.4, "courseDeg": 12, "uptimeMs": 99000, "time": now}, "satellites": 9, "hdop": 1.1, "lastSent": {"lat": 52.519, "lng": 13.401, "uptimeMs": 60000, "time": now - 40, "distanceM": 151}, "clockSynced": True, "nmea": {"chars": 123456, "sentencesWithFix": 900, "failedChecksums": 0}}
lora = {"running": True, "joined": True, "devAddr": "260B830E", "dataRate": 5, "fCnt": {"up": 3, "down": 1}, "joinAttempts": 1, "lastState": 0, "lastUplink": {"uptimeMs": 90000, "time": now - 10}, "lastDownlink": None, "linkCheck": {"every": 10, "failures": 0, "uplinksSinceCheck": 3, "last": {"margin": 12, "gateways": 2, "uptimeMs": 95000, "time": now - 5}}, "queue": {"uplink": 0, "downlink": 0}, "dutyCycle": {"msPerHour": 28125, "lastAirtimeMs": 62, "waitMs": 0}, "retry": {"maxRetries": 3, "maxAgeS": 900, "pending": 0, "queued": 1, "retried": 1, "succeeded": 1, "superseded": 0, "dropped": 0}, "events": []}
power = {"source": "usb", "pmu": {"model": "AXP2101", "temperatureC": 31.5}, "usb": {"present": True, "voltageMv": 4894}, "systemVoltageMv": 4885, "battery": {"present": True, "voltageMv": 3948, "percent": 72, "charging": True, "discharging": False, "chargeState": "constant-current"}, "rails": [{"name": "DCDC1", "enabled": True, "voltageMv": 3300, "use": "ESP32, OLED"}, {"name": "DCDC2", "enabled": False, "voltageMv": 900, "use": None}, {"name": "ALDO2", "enabled": True, "voltageMv": 3300, "use": "LoRa"}, {"name": "ALDO3", "enabled": True, "voltageMv": 3000, "use": "GPS"}, {"name": "VBACKUP", "enabled": True, "voltageMv": 3300, "use": "GPS backup"}], "updatedMs": 99000}
API = {"/api/status/power": {"time": now, "uptimeMs": 100000, "power": power}, "/api/status/gps": {"time": now, "uptimeMs": 100000, "gps": gps}, "/api/status/lora": {"time": now, "uptimeMs": 100000, "lora": lora},
       "/api/config": {"wifi": {"apSsid": "LUDWIG", "apPasswordSet": False, "apChannel": 6, "staSsid": "", "staPasswordSet": False, "hostname": "mock"}, "lora": {"joinEui": "0"*16, "devEui": "0"*16, "appKeySet": True, "nwkKeySet": False, "version": "1.0.x", "uplinkInterval": 60, "adr": True, "singleChannel": False, "linkCheckEvery": 10, "linkCheckMaxFailures": 3}, "mqtt": {"prefix": "ludwig", "statusInterval": 30, "auth": False}, "auth": {"enabled": False, "user": "admin"}, "gps": {"minDistance": 0, "maxSilence": 3600}},
       "/api/session": {"authEnabled": False, "authenticated": False, "access": True},
       "/api/status/system": {"time": now, "uptimeMs": 100000, "system": {"firmware": {"version": "mock", "env": "tbeam"}, "wifi": {"mac": "AA:BB:CC:00:00:01", "hostname": "mock"}}},
       "/api/lora/uplinks": {"time": now, "uptimeMs": 100000, "items": []}, "/api/lora/downlinks": {"time": now, "uptimeMs": 100000, "items": []}}
HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULTS = json.loads(re.search(r'R"json\(([\s\S]*?)\)json"', open(os.path.join(HERE, "../../include/default-payloads.h")).read()).group(1))
state = {"payloads": DEFAULTS, "defaults": True}
STATUS_DOC = {"gps": gps, "power": power, "system": {"memory": {"heap": {"free": 151234}}, "wifi": {"ap": {"clients": 1}}}, "lora": lora}
MQTT_SAMPLE = {"StatusSNS": {"Time": "2026-12-10T10:00:00", "TRACER": {"batteryTemperature": 18.5, "batterySoc": 87, "batteryVoltage": 13.21, "batteryCurrent": -1.25, "pvVoltage": 18.4, "pvCurrent": 2.1, "pvPower": 38.6, "loadVoltage": 13.2, "loadCurrent": 0.4, "loadPower": 5.3, "consumptionDay": 0.42, "consumptionSum": 123.45, "productionSum": 456.78, "batteryMaxVoltage": 14.4}}}
API["/api/payloads/suggestions"] = {"time": now, "uptimeMs": 100000, "timeoutS": 900, "overflow": False, "suggestions": [
    {"source": {"type": "mqtt", "topic": "tele/plug/SENSOR"}, "uptimeMs": 88000, "fields": [{"name": "energyTotal", "path": "ENERGY.Total", "type": "u32", "scale": 1000, "value": 1234.567, "kind": "energy"}, {"name": "power", "path": "ENERGY.Power", "type": "i32", "scale": 10, "value": 342, "kind": "power"}, {"name": "voltage", "path": "ENERGY.Voltage", "type": "u16", "scale": 100, "value": 231, "kind": "voltage"}]},
    {"source": {"type": "mqtt", "topic": "stat/COOLBOX/STATUS8", "root": "StatusSNS"}, "uptimeMs": 95000, "fields": [{"name": "dewPoint", "path": "AM2301.DewPoint", "type": "i16", "scale": 10, "value": 8.9, "kind": "temperature"}]}]}
def payload_status():
    return [{"id": p["id"], "fPort": p["fPort"], "enabled": p.get("enabled", True), "source": p["source"]["type"], "size": 0, "counter": 3, "pending": False,
             "lastInput": {"uptimeMs": 95000, "topic": "stat/TRACER/STATUS8"} if p["id"] == "tracer" else None,
             "lastUplink": {"uptimeMs": 90000, "time": now - 10} if p["id"] in ("gps", "tracer") else None, "nextInS": 0,
             "note": "waiting for a GPS fix" if p["id"] == "gps" else None} for p in state["payloads"]]
class H(http.server.BaseHTTPRequestHandler):
    def json(self, obj, code=200):
        b = json.dumps(obj).encode(); self.send_response(code); self.send_header("Content-Type", "application/json"); self.end_headers(); self.wfile.write(b)
    def do_POST(self):
        p = self.path.split("?")[0]
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)) or b"null")
        if p == "/api/payloads":
            state["payloads"] = body["payloads"]; state["defaults"] = False; return self.json({"ok": True})
        if p == "/api/payloads/defaults":
            state["payloads"] = DEFAULTS; state["defaults"] = True; return self.json({"ok": True})
        if p == "/api/payloads/test":
            d = body["payload"]; inp = body.get("input")
            if inp is None:
                if d["source"]["type"] == "mqtt":
                    if d["id"] != "tracer": return self.json({"ok": False, "error": "no message on %s received yet; enter a sample message" % d["source"]["topic"]}, 400)
                    inp = MQTT_SAMPLE
                else: inp = STATUS_DOC
            r = json.loads(subprocess.run(["node", os.path.join(HERE, "mock-encode.js")], input=json.dumps({"payload": d, "input": inp, "ctx": {"time": now, "counter": 3, "uptime": 100}}), capture_output=True, text=True).stdout)
            if "error" in r: return self.json({"ok": False, "error": r["error"]}, 400)
            return self.json({"ok": True, "input": inp, "values": r["values"], "bytes": r["bytes"], "size": len(r["bytes"]), "queued": bool(body.get("send"))})
        if p == "/api/config":  # no validation here: the device checks, the mock just stores
            for group, values in (body or {}).items():
                API[p].setdefault(group, {}).update(values)
        self.json({"ok": True})
    def log_message(self, *a): pass
    def do_GET(self):
        p = self.path.split("?")[0]
        if p == "/api/payloads":
            return self.json({"payloads": state["payloads"], "defaults": state["defaults"], "limits": {"maxPayloads": 16, "maxFields": 32, "maxBytes": 222, "maxStoredBytes": 6144, "maxMqttMessage": 2048, "singleChannel": False}, "sources": {"mqtt": True, "gps": True, "interval": True}})
        if p == "/api/status/payloads":
            return self.json({"time": now, "uptimeMs": 100000, "payloads": payload_status()})
        if p in API:
            b = json.dumps(API[p]).encode(); self.send_response(200); self.send_header("Content-Type", "application/json"); self.end_headers(); self.wfile.write(b); return
        f = os.path.join(BUILD, (p.lstrip("/") or "index.html") + ".gz")
        if os.path.exists(f):
            ct = {"html": "text/html", "js": "text/javascript", "css": "text/css", "ico": "image/x-icon"}[f.split(".")[-2]]
            self.send_response(200); self.send_header("Content-Type", ct); self.send_header("Content-Encoding", "gzip"); self.end_headers(); self.wfile.write(open(f, "rb").read()); return
        self.send_response(404); self.end_headers()
http.server.ThreadingHTTPServer(("127.0.0.1", 8765), H).serve_forever()
