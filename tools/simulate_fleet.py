#!/usr/bin/env python3
"""Synthetic fleet for exercising the Terravision API end to end (standard library only).

Drives N trucks along I-80-ish coordinates at 1 Hz, posting telematics in batches. A
configurable share of drivers are "risky": they speed, brake harshly and tailgate (sent as
vision observations, as if the dashcam pipeline had produced them). At the end it prints the
fleet risk ranking from /api/v1/fleet/risk.

    python3 tools/simulate_fleet.py --api http://localhost:5080 --trucks 6 --minutes 90
"""
import argparse
import json
import random
import urllib.request
from datetime import datetime, timedelta, timezone

LIMIT = 29.06  # 65 mph in m/s


def post(api, path, body):
    req = urllib.request.Request(api + path, data=json.dumps(body).encode(), method="POST",
                                 headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.loads(r.read())


def get(api, path):
    with urllib.request.urlopen(api + path, timeout=30) as r:
        return json.loads(r.read())


def simulate(api, trucks, minutes, risky_share, seed):
    rng = random.Random(seed)
    start = datetime.now(timezone.utc) - timedelta(minutes=minutes)
    fleet = []
    for i in range(trucks):
        fleet.append({"id": f"truck-{101 + i}", "risky": i < max(1, round(trucks * risky_share)),
                      "lat": 41.2 + rng.uniform(-0.2, 0.2), "lon": -111.9 - rng.uniform(0, 3), "speed": 26.0})

    for t in fleet:
        points, vision = [], []
        for s in range(minutes * 60):
            ts = start + timedelta(seconds=s)
            target = LIMIT + (4.0 if t["risky"] else -1.5)
            t["speed"] += 0.2 * (target - t["speed"]) + rng.gauss(0, 0.15)
            if t["risky"] and rng.random() < 1 / 240:           # harsh brake about every 4 min
                t["speed"] = max(5.0, t["speed"] - 5.5)
            t["lon"] += t["speed"] * 1e-5
            points.append({"vehicleId": t["id"], "timestamp": ts.isoformat(), "latitude": t["lat"],
                           "longitude": t["lon"], "speedMps": round(t["speed"], 3), "headingDeg": 90.0,
                           "postedSpeedLimitMps": LIMIT})
            if s % 2 == 0:                                      # dashcam analysed at 0.5 Hz
                tail = t["risky"] and (s // 120) % 3 == 0       # tailgates a third of the time
                headway = rng.uniform(0.5, 0.9) if tail else rng.uniform(2.0, 4.0)
                ttc = rng.uniform(1.0, 2.2) if tail and rng.random() < 0.02 else None
                vision.append({"vehicleId": t["id"], "timestamp": ts.isoformat(), "vehicleSpeedMps": t["speed"],
                               "leadVehiclePresent": True, "leadDistanceM": headway * t["speed"],
                               "timeToCollisionS": ttc, "headwayS": headway, "vulnerableRoadUserInPath": False,
                               "detectionCount": 3, "modelVersion": "simulated"})
        for i in range(0, len(points), 2000):
            r = post(api, "/api/v1/telemetry", {"points": points[i:i + 2000]})
            if r["rejected"]:
                print(f"  {t['id']}: {r['rejected']} points rejected")
        for v in vision:
            post(api, "/api/v1/vision-observations", v)
        print(f"{t['id']}: {'risky' if t['risky'] else 'normal'} driver, {len(points)} points, {len(vision)} frames")

    print("\nFleet risk ranking:")
    for a in get(api, f"/api/v1/fleet/risk?top={trucks}"):
        top = ", ".join(f"{d['feature']}" for d in a["drivers"][:3]) or "-"
        print(f"  {a['vehicleId']:10} score {a['score']:3}  {a['band']:9} p={a['probability']:.3f}  drivers: {top}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--api", default="http://localhost:5080")
    ap.add_argument("--trucks", type=int, default=6)
    ap.add_argument("--minutes", type=int, default=90)
    ap.add_argument("--risky-share", type=float, default=0.34)
    ap.add_argument("--seed", type=int, default=7)
    a = ap.parse_args()
    simulate(a.api, a.trucks, a.minutes, a.risky_share, a.seed)
