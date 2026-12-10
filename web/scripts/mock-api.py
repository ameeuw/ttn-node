# Mock of the device API for UI development without a board (e.g. GPS fix indoors).
#   npm run build && python3 scripts/mock-api.py build   -> http://127.0.0.1:8765/
import http.server, json, os, sys
BUILD = sys.argv[1]
now = 1796840000
gps = {"present": True, "fix": True, "position": {"lat": 52.52, "lng": 13.405, "altM": 34.0, "speedKmh": 0.4, "courseDeg": 12, "uptimeMs": 99000, "time": now}, "satellites": 9, "hdop": 1.1, "clockSynced": True, "nmea": {"chars": 123456, "sentencesWithFix": 900, "failedChecksums": 0}}
lora = {"running": True, "joined": True, "devAddr": "260B830E", "dataRate": 5, "fCnt": {"up": 3, "down": 1}, "joinAttempts": 1, "lastState": 0, "lastUplink": {"uptimeMs": 90000, "time": now - 10}, "lastDownlink": None, "linkCheck": {"every": 10, "failures": 0, "uplinksSinceCheck": 3, "last": {"margin": 12, "gateways": 2, "uptimeMs": 95000, "time": now - 5}}, "queue": {"uplink": 0, "downlink": 0}, "events": []}
power = {"source": "usb", "pmu": {"model": "AXP2101", "temperatureC": 31.5}, "usb": {"present": True, "voltageMv": 4894}, "systemVoltageMv": 4885, "battery": {"present": True, "voltageMv": 3948, "percent": 72, "charging": True, "discharging": False, "chargeState": "constant-current"}, "rails": [{"name": "DCDC1", "enabled": True, "voltageMv": 3300, "use": "ESP32, OLED"}, {"name": "DCDC2", "enabled": False, "voltageMv": 900, "use": None}, {"name": "ALDO2", "enabled": True, "voltageMv": 3300, "use": "LoRa"}, {"name": "ALDO3", "enabled": True, "voltageMv": 3000, "use": "GPS"}, {"name": "VBACKUP", "enabled": True, "voltageMv": 3300, "use": "GPS backup"}], "updatedMs": 99000}
API = {"/api/status/power": {"time": now, "uptimeMs": 100000, "power": power}, "/api/status/gps": {"time": now, "uptimeMs": 100000, "gps": gps}, "/api/status/lora": {"time": now, "uptimeMs": 100000, "lora": lora},
       "/api/config": {"wifi": {"apSsid": "LUDWIG", "apPasswordSet": False, "apChannel": 6, "staSsid": "", "staPasswordSet": False, "hostname": "mock"}, "lora": {"joinEui": "0"*16, "devEui": "0"*16, "appKeySet": True, "nwkKeySet": False, "version": "1.0.x", "uplinkInterval": 60, "adr": True, "linkCheckEvery": 10, "linkCheckMaxFailures": 3}, "mqtt": {"prefix": "ludwig", "statusInterval": 30}, "auth": {"enabled": False, "user": "admin"}},
       "/api/lora/uplinks": {"time": now, "uptimeMs": 100000, "items": []}, "/api/lora/downlinks": {"time": now, "uptimeMs": 100000, "items": []}}
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        p = self.path.split("?")[0]
        if p in API:
            b = json.dumps(API[p]).encode(); self.send_response(200); self.send_header("Content-Type", "application/json"); self.end_headers(); self.wfile.write(b); return
        f = os.path.join(BUILD, (p.lstrip("/") or "index.html") + ".gz")
        if os.path.exists(f):
            ct = {"html": "text/html", "js": "text/javascript", "css": "text/css", "ico": "image/x-icon"}[f.split(".")[-2]]
            self.send_response(200); self.send_header("Content-Type", ct); self.send_header("Content-Encoding", "gzip"); self.end_headers(); self.wfile.write(open(f, "rb").read()); return
        self.send_response(404); self.end_headers()
http.server.ThreadingHTTPServer(("127.0.0.1", 8765), H).serve_forever()
