#!/usr/bin/env python3
"""Live TerraVision demo: a small fleet driving the scenario corridors in real time.

    python3 tools/demo_live.py --api http://localhost:5080            # real time
    python3 tools/demo_live.py --api http://localhost:5080 --speed 4  # 4x faster
    python3 tools/demo_live.py --api http://localhost:5080 --kafka    # notifications via Kafka (docker compose)

What happens (open the dispatcher UI alongside):
  * Seven trucks are placed on the seven modeled corridors, each with its own load, driving style and
    road conditions. Every truck follows its corridor's real road geometry, so the backend map-matches it.
  * 30 minutes of history are backfilled so risk scores mean something from the first second, then
    telematics stream live at 1 Hz and dashcam observations every 2 s.
  * Risky trucks escalate to High/Critical: an alert fires, the backend asks the scenario engine what is
    most likely to happen next, and a "predicted incident" notification lands in the inbox with a link to
    the truck, where the 3D scenario plays.
  * Scripted notifications (black ice, hours-of-service, wind) arrive like a weather or HOS service would
    publish them to Kafka.
Standard library only.
"""
import argparse
import json
import math
import random
import subprocess
import sys
import time
import urllib.error
import urllib.request
import uuid
from datetime import datetime, timedelta, timezone

MPH = 0.44704

# Truck -> corridor, load and behaviour. "risky" drivers produce speeding, harsh events and tailgating.
FLEET = [
    {"id": "truck-201", "corridor": "tanker-ramp-rollover", "mph": 40, "risky": True, "headway": 2.2,
     "profile": {"cargo": "hazmat_tanker", "loadFraction": 1.0, "cargoValueUsd": 45000, "truckValueUsd": 180000}},
    {"id": "truck-202", "corridor": "icy-bridge-curve", "mph": 55, "risky": True, "headway": 1.4,
     "profile": {"cargo": "dry_van", "loadFraction": 0.9, "cargoValueUsd": 90000, "truckValueUsd": 150000}},
    {"id": "truck-203", "corridor": "downtown-signal-queue", "mph": 40, "risky": True, "headway": 0.9,
     "profile": {"cargo": "reefer", "loadFraction": 0.8, "cargoValueUsd": 60000, "truckValueUsd": 170000}},
    {"id": "truck-204", "corridor": "mountain-downgrade", "mph": 60, "risky": True, "headway": 2.5,
     "profile": {"cargo": "dry_van", "loadFraction": 1.0, "cargoValueUsd": 120000, "truckValueUsd": 165000}},
    {"id": "truck-205", "corridor": "work-zone-tailgating", "mph": 66, "risky": True, "headway": 0.9,
     "profile": {"cargo": "dry_van", "loadFraction": 0.9, "cargoValueUsd": 110000, "truckValueUsd": 160000}},
    {"id": "truck-206", "corridor": "fog-hill-crest", "mph": 45, "risky": False, "headway": 3.5,
     "profile": {"cargo": "flatbed", "loadFraction": 1.0, "cargoValueUsd": 70000, "truckValueUsd": 150000}},
    {"id": "truck-207", "corridor": "snow-downhill-jackknife", "mph": 38, "risky": False, "headway": 4.0,
     "profile": {"cargo": "empty", "loadFraction": 0.0, "cargoValueUsd": 0, "truckValueUsd": 150000}},
]

SCRIPT = [  # (seconds after going live, notification)
    (15, {"title": "Black ice reported on the I-80 bridge curve", "severity": "critical", "category": "weather",
          "body": "Road sensors read -4 °C deck temperature with freezing drizzle. Two vehicles spun out in the last hour.",
          "vehicle_id": "truck-202", "producer": "weather-agent"}),
    (45, {"title": "truck-204 brake temperature trend rising on the pass", "severity": "warning", "category": "telematics",
          "body": "Repeated service-brake applications on a 6% grade with the engine brake off.",
          "vehicle_id": "truck-204", "producer": "telemetry-agent"}),
    (75, {"title": "Wind advisory lifted for the Wyoming I-80 corridor", "severity": "info", "category": "weather",
          "producer": "weather-agent"}),
    (110, {"title": "truck-205 is 40 minutes from its 11-hour driving limit", "severity": "warning", "category": "hos",
           "vehicle_id": "truck-205", "producer": "hos-agent"}),
]


def call(api, method, path, body=None):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(api + path, data=data, method=method, headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            raw = r.read()
            return json.loads(raw) if raw else None
    except urllib.error.HTTPError as e:
        print(f"  {method} {path} -> {e.code} {e.read()[:200]!r}", file=sys.stderr)
        return None


class Route:
    """Corridor centreline as (station, lat, lon, heading) with interpolation."""

    def __init__(self, summary, geometry):
        self.id = summary["id"]
        self.name = summary["name"]
        self.limit = summary["speedLimitMps"]
        self.pts = geometry["points"]
        self.length = self.pts[-1]["s"]

    def at(self, s):
        s = max(0.0, min(s, self.length))
        lo, hi = 0, len(self.pts) - 1
        while hi - lo > 1:
            mid = (lo + hi) // 2
            if self.pts[mid]["s"] <= s:
                lo = mid
            else:
                hi = mid
        a, b = self.pts[lo], self.pts[hi]
        f = 0 if b["s"] == a["s"] else (s - a["s"]) / (b["s"] - a["s"])
        return (a["lat"] + (b["lat"] - a["lat"]) * f, a["lon"] + (b["lon"] - a["lon"]) * f, a["headingDeg"], a["curvature"])


class Truck:
    def __init__(self, spec, route, rng):
        self.spec, self.route, self.rng = spec, route, rng
        self.s = route.length * 0.1
        self.v = spec["mph"] * MPH
        self.prev_heading = None
        self.brake_timer = 0
        self.parked = 0  # seconds left in a short stop after looping back to the corridor start

    def step(self, dt):
        """Advance dt seconds; returns telemetry fields, or None while parked after a loop.

        Looping back to the start of the corridor is a jump in position and heading. A short stop
        (no samples for > 5 s) keeps the event detector from differentiating across it.
        """
        if self.parked > 0:
            self.parked -= dt
            return None
        target = self.spec["mph"] * MPH
        if not self.spec["risky"]:
            target = min(target, self.route.limit)  # careful drivers keep to the limit
        self.v += 0.25 * (target - self.v) + self.rng.gauss(0, 0.2)
        accel = None
        if self.spec["risky"] and self.rng.random() < dt / 150:  # harsh brake every ~2.5 min
            accel = -self.rng.uniform(3.2, 5.0)
            self.v = max(4.0, self.v + accel * 1.0)
        self.s += self.v * dt
        if self.s >= self.route.length - 50:  # loop the corridor
            self.s = self.route.length * 0.05
            self.prev_heading = None
            self.parked = 8
            return None
        lat, lon, heading, curv = self.route.at(self.s)
        return {"vehicleId": self.spec["id"], "latitude": lat, "longitude": lon, "speedMps": round(max(self.v, 0), 3),
                "headingDeg": heading, "postedSpeedLimitMps": self.route.limit,
                **({"accelLongitudinalMps2": accel} if accel is not None else {})}

    def vision(self):
        hw = max(0.4, self.spec["headway"] + self.rng.gauss(0, 0.25))
        ttc = None
        if self.spec["risky"] and hw < 1.2 and self.rng.random() < 0.05:
            ttc = round(self.rng.uniform(1.2, 2.3), 2)
        return {"vehicleSpeedMps": self.v, "leadVehiclePresent": True, "leadDistanceM": hw * self.v,
                "timeToCollisionS": ttc, "headwayS": round(hw, 2), "vulnerableRoadUserInPath": False,
                "detectionCount": self.rng.randint(2, 7), "modelVersion": "yolo11s-coco (demo)"}


def notify(api, n, kafka):
    payload = {k: v for k, v in n.items() if k != "producer"}
    if "vehicle_id" in payload:
        payload.setdefault("link", f"/vehicles/{payload['vehicle_id']}")
    env = {"event_id": str(uuid.uuid4()), "event_type": "dispatch.notification", "schema_version": 1,
           "produced_at": datetime.now(timezone.utc).isoformat(), "producer": n.get("producer", "demo"), "payload": payload}
    if kafka:
        cmd = ["docker", "compose", "exec", "-T", "kafka", "/opt/kafka/bin/kafka-console-producer.sh",
               "--bootstrap-server", "kafka:9092", "--topic", "terravision.notifications"]
        subprocess.run(cmd, input=(json.dumps(env) + "\n").encode(), check=False)
    else:
        call(api, "POST", "/api/v1/notifications", env)
    print(f"  notification: {n['title']}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--api", default="http://localhost:5080")
    ap.add_argument("--speed", type=float, default=1.0, help="simulation speed-up")
    ap.add_argument("--minutes", type=float, default=30, help="how long to run live")
    ap.add_argument("--backfill-minutes", type=float, default=30)
    ap.add_argument("--kafka", action="store_true", help="publish notifications with the Kafka console producer")
    ap.add_argument("--seed", type=int, default=11)
    a = ap.parse_args()
    rng = random.Random(a.seed)

    summaries = call(a.api, "GET", "/api/v1/scenarios/corridors")
    if not summaries:
        sys.exit("The API has no scenario corridors. Is tv-scenario-server running and Terravision:Scenario:Endpoint set?")
    routes = {}
    for c in summaries:
        routes[c["id"]] = Route(c, call(a.api, "GET", f"/api/v1/scenarios/corridors/{c['id']}/geometry?step=10"))

    trucks = []
    for spec in FLEET:
        if spec["corridor"] not in routes:
            continue
        call(a.api, "PUT", f"/api/v1/vehicles/{spec['id']}/profile", spec["profile"])
        trucks.append(Truck(spec, routes[spec["corridor"]], rng))
    print(f"{len(trucks)} trucks on {len(routes)} corridors")

    # Backfill history so risk scores are meaningful immediately.
    now = datetime.now(timezone.utc)
    start = now - timedelta(minutes=a.backfill_minutes)
    for t in trucks:
        pts, vis = [], []
        steps = int(a.backfill_minutes * 60)
        for i in range(steps):
            ts = start + timedelta(seconds=i)
            p = t.step(1.0)
            if p is None:
                continue
            p["timestamp"] = ts.isoformat()
            pts.append(p)
            if i % 2 == 0:
                v = t.vision()
                v.update({"vehicleId": t.spec["id"], "timestamp": ts.isoformat()})
                vis.append(v)
        for i in range(0, len(pts), 2000):
            call(a.api, "POST", "/api/v1/telemetry", {"points": pts[i:i + 2000]})
        for v in vis:
            call(a.api, "POST", "/api/v1/vision-observations", v)
        print(f"  {t.spec['id']}: backfilled {len(pts)} points on {t.route.name}")

    print("Live. Open the dispatcher UI; Ctrl+C to stop.")
    script = list(SCRIPT)
    sim_t, tick = 0.0, 0
    wall0 = time.time()
    try:
        while sim_t < a.minutes * 60:
            ts = datetime.now(timezone.utc)
            batch = []
            for t in trucks:
                p = t.step(1.0)
                if p is not None:
                    p["timestamp"] = ts.isoformat()
                    batch.append(p)
            if batch:
                call(a.api, "POST", "/api/v1/telemetry", {"points": batch})
            if tick % 2 == 0:
                for t in trucks:
                    v = t.vision()
                    v.update({"vehicleId": t.spec["id"], "timestamp": ts.isoformat()})
                    call(a.api, "POST", "/api/v1/vision-observations", v)
            while script and script[0][0] <= sim_t:
                notify(a.api, script.pop(0)[1], a.kafka)
            if tick % 30 == 0:
                fleet = call(a.api, "GET", "/api/v1/fleet/risk?top=10") or []
                print("  " + "  ".join(f"{r['vehicleId']}:{r['score']}" for r in fleet))
            tick += 1
            sim_t += 1.0
            # 1 simulated second per tick; --speed shortens the wall-clock wait (timestamps stay real time).
            time.sleep(max(0.0, wall0 + tick / a.speed - time.time()))
    except KeyboardInterrupt:
        pass
    print("Demo stopped.")


if __name__ == "__main__":
    main()
