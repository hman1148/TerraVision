#!/usr/bin/env python3
"""Mock Samsara + Motive APIs driving a mixed mountain fleet over the real route profiles.

    python3 tools/mock_telematics.py --scenario http://localhost:8090 --port 8095 [--speed 3]

Point the API at it (appsettings or environment):
    Terravision__Telematics__Samsara__ApiToken=demo
    Terravision__Telematics__Samsara__BaseUrl=http://localhost:8095
    Terravision__Telematics__Motive__ApiKey=demo
    Terravision__Telematics__Motive__BaseUrl=http://localhost:8095

Endpoints (same shapes the adapters parse from the real APIs):
    GET /fleet/vehicles/stats/feed?types=gps,ecuSpeedMph,engineStates&after=<cursor>   (Samsara)
    GET /safety-events/stream?startTime=...&after=<cursor>                              (Samsara)
    GET /v1/vehicle_locations?per_page=100&page_no=1                                    (Motive)
    GET /status                                                                         (this mock)

Trucks start a few miles before each route's critical grade so hazards show up within minutes. The
Samsara trucks emit GPS once a second (delivered in feed batches); Motive reports a last-known fix.
Standard library only.
"""
import argparse
import json
import math
import random
import threading
import time
import urllib.request
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

MPH = 0.44704

# vendor, vendor id, display name, route, start milepost, mph, behaviour notes
FLEET = [
    {"vendor": "samsara", "id": "281474977075301", "name": "Truck 301", "route": "i70-wb-eisenhower-vail", "mp": 216.4, "mph": 58,
     "note": "loaded dry van, approaching the tunnel; driver not using the engine brake"},
    {"vendor": "samsara", "id": "281474977075302", "name": "Truck 302", "route": "i70-wb-hazmat-loveland", "mp": 217.0, "mph": 45,
     "note": "hazmat tanker heading for Loveland Pass in snow"},
    {"vendor": "motive", "id": 9303, "name": "Truck 303", "route": "i5-nb-grapevine", "mp": 4.0, "mph": 60,
     "note": "loaded reefer, Grapevine Hill ahead"},
    {"vendor": "samsara", "id": "281474977075304", "name": "Truck 304", "route": "i80-wb-donner", "mp": 8.0, "mph": 48,
     "note": "empty trailer over Donner Summit in snow"},
    {"vendor": "motive", "id": 9305, "name": "Truck 305", "route": "i70-wb-eisenhower-vail", "mp": 204.0, "mph": 50,
     "note": "loaded flatbed, Vail Pass ahead, engine brake on"},
]


def get_json(url):
    with urllib.request.urlopen(url, timeout=20) as r:
        return json.loads(r.read())


class Truck:
    def __init__(self, spec, profile, segments, speed_factor):
        self.spec = spec
        self.profile = profile  # list of {stationM, lat, lon, mp, elevationFt, gradePct}
        self.segments = segments
        self.speed_factor = speed_factor
        self.station = self.station_at_mp(spec["mp"])
        self.mph = spec["mph"]
        self.history = []  # (time, lat, lon, heading, mph)
        self.lock = threading.Lock()
        self.events = []

    def station_at_mp(self, mp):
        best = min(self.profile, key=lambda p: abs(p["mp"] - mp))
        return best["stationM"]

    def point_at(self, s):
        prof = self.profile
        s = max(prof[0]["stationM"], min(prof[-1]["stationM"], s))
        for a, b in zip(prof, prof[1:]):
            if a["stationM"] <= s <= b["stationM"]:
                u = (s - a["stationM"]) / max(1, b["stationM"] - a["stationM"])
                lat = a["lat"] + u * (b["lat"] - a["lat"])
                lon = a["lon"] + u * (b["lon"] - a["lon"])
                hdg = math.degrees(math.atan2((b["lon"] - a["lon"]) * math.cos(math.radians(a["lat"])), b["lat"] - a["lat"])) % 360
                return lat, lon, hdg, a["gradePct"]
        p = prof[-1]
        return p["lat"], p["lon"], 0.0, 0.0

    def step(self, dt):
        with self.lock:
            lat, lon, hdg, grade = self.point_at(self.station)
            # Speed drifts a little; on long downgrades a driver without the engine brake creeps up.
            target = self.spec["mph"]
            if grade < -4 and "not using" in self.spec["note"]:
                target += 6
            self.mph += (target - self.mph) * 0.05 + random.uniform(-0.4, 0.4)
            self.station += self.mph * MPH * dt * self.speed_factor
            if self.station >= self.profile[-1]["stationM"] - 50:
                self.station = self.station_at_mp(self.spec["mp"])  # loop back to the start
            now = datetime.now(timezone.utc)
            self.history.append((now, lat, lon, hdg, self.mph))
            self.history = self.history[-600:]
            # Occasional harsh braking (a near miss) behind slower traffic on the climbs.
            if self.spec["vendor"] == "samsara" and random.random() < 0.004 * dt:
                self.events.append({"time": now, "label": "Braking", "lat": lat, "lon": lon, "g": round(random.uniform(0.38, 0.55), 2)})


class State:
    def __init__(self, trucks):
        self.trucks = trucks
        self.seq = 0  # feed position: index into a global log of GPS samples
        self.log = []  # (seq, truck, sample)
        self.event_log = []
        self.lock = threading.Lock()

    def tick(self, dt):
        with self.lock:
            for t in self.trucks:
                t.step(dt)
                if t.spec["vendor"] == "samsara":
                    self.seq += 1
                    self.log.append((self.seq, t, t.history[-1]))
                    while t.events:
                        self.event_log.append((len(self.event_log) + 1, t, t.events.pop(0)))
            self.log = self.log[-20000:]


def iso(t):
    return t.strftime("%Y-%m-%dT%H:%M:%S.") + f"{t.microsecond // 1000:03d}Z"


def make_handler(state):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def send(self, obj, code=200):
            body = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def authed(self):
            return self.headers.get("Authorization", "").startswith("Bearer ") or self.headers.get("X-Api-Key")

        def do_GET(self):
            u = urlparse(self.path)
            q = parse_qs(u.query)
            if u.path == "/status":
                return self.send([{"name": t.spec["name"], "vendor": t.spec["vendor"], "route": t.spec["route"],
                                   "mph": round(t.mph, 1), "stationM": round(t.station), "note": t.spec["note"]} for t in state.trucks])
            if not self.authed():
                return self.send({"message": "missing token"}, 401)
            if u.path == "/fleet/vehicles/stats/feed":
                return self.stats_feed(q)
            if u.path == "/safety-events/stream":
                return self.safety_stream(q)
            if u.path == "/v1/vehicle_locations":
                return self.motive_locations()
            return self.send({"message": "not found"}, 404)

        def stats_feed(self, q):
            after = int(q.get("after", ["0"])[0] or 0)
            with state.lock:
                if after == 0:
                    # First call: most recent stats per vehicle (as Samsara does), cursor at the head.
                    latest = {}
                    for seq, t, s in state.log:
                        latest[t.spec["id"]] = (t, s)
                    items = list(latest.values())
                    cursor = state.seq
                    more = False
                else:
                    page = [(seq, t, s) for seq, t, s in state.log if seq > after][:512]
                    items = [(t, s) for _, t, s in page]
                    cursor = page[-1][0] if page else after
                    more = len(page) == 512
            by_vehicle = {}
            for t, (at, lat, lon, hdg, mph) in items:
                v = by_vehicle.setdefault(t.spec["id"], {"id": t.spec["id"], "name": t.spec["name"], "externalIds": {},
                                                          "gps": [], "ecuSpeedMph": [], "engineStates": []})
                v["gps"].append({"time": iso(at), "latitude": round(lat, 6), "longitude": round(lon, 6), "headingDegrees": round(hdg, 1),
                                 "speedMilesPerHour": round(mph + random.uniform(-0.8, 0.8), 1), "isEcuSpeed": False,
                                 "reverseGeo": {"formattedLocation": t.spec["route"]}})
                v["ecuSpeedMph"].append({"time": iso(at), "value": round(mph, 1)})
                if not v["engineStates"]:
                    v["engineStates"].append({"time": iso(at), "value": "On"})
            return self.send({"data": list(by_vehicle.values()), "pagination": {"endCursor": str(cursor), "hasNextPage": more}})

        def safety_stream(self, q):
            after = int(q.get("after", ["0"])[0] or 0)
            with state.lock:
                page = [(i, t, e) for i, t, e in state.event_log if i > after][:100]
            data = [{"id": f"mock-se-{i}", "asset": {"id": t.spec["id"], "name": t.spec["name"], "type": "vehicle"},
                     "location": {"latitude": e["lat"], "longitude": e["lon"]},
                     "behaviorLabels": [{"label": e["label"], "source": "automated"}],
                     "startMs": int(e["time"].timestamp() * 1000), "createdAtTime": iso(e["time"]), "updatedAtTime": iso(e["time"]),
                     "eventState": "needsReview", "maxAccelerationGForce": e["g"]} for i, t, e in page]
            cursor = page[-1][0] if page else after
            return self.send({"data": data, "pagination": {"endCursor": str(cursor), "hasNextPage": False}})

        def motive_locations(self):
            vehicles = []
            with state.lock:
                for t in state.trucks:
                    if t.spec["vendor"] != "motive" or not t.history:
                        continue
                    at, lat, lon, hdg, mph = t.history[-1]
                    vehicles.append({"vehicle": {"id": t.spec["id"], "number": t.spec["name"], "year": "2022", "make": "Freightliner",
                                                 "current_location": {"lat": round(lat, 6), "lon": round(lon, 6), "bearing": round(hdg, 1),
                                                                      "speed": round(mph, 1), "located_at": iso(at),
                                                                      "description": t.spec["route"]}}})
            return self.send({"vehicles": vehicles, "pagination": {"per_page": 100, "page_no": 1, "total": len(vehicles)}})

    return H


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--scenario", default="http://localhost:8090", help="tv-scenario-server (for route profiles)")
    ap.add_argument("--port", type=int, default=8095)
    ap.add_argument("--speed", type=float, default=1.0, help="time multiplier for truck movement")
    args = ap.parse_args()

    trucks = []
    for spec in FLEET:
        d = get_json(f"{args.scenario}/routes/{spec['route']}?step=100")
        trucks.append(Truck(spec, d["profile"], d["segmentList"], args.speed))
    state = State(trucks)
    for _ in range(30):  # a little history so the first feed call has something
        state.tick(1.0)

    def loop():
        last = time.time()
        while True:
            time.sleep(1.0)
            now = time.time()
            state.tick(now - last)
            last = now

    threading.Thread(target=loop, daemon=True).start()
    srv = ThreadingHTTPServer(("0.0.0.0", args.port), make_handler(state))
    print(f"mock Samsara + Motive on :{args.port} with {len(trucks)} trucks (speed x{args.speed})")
    for t in trucks:
        print(f"  {t.spec['vendor']:8s} {t.spec['name']}: {t.spec['route']} from {t.spec['mp']} at {t.spec['mph']} mph - {t.spec['note']}")
    srv.serve_forever()


if __name__ == "__main__":
    main()
