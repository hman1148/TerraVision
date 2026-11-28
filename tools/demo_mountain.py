#!/usr/bin/env python3
"""Mountain-corridor demo: pre-trip plans for a mixed Samsara/Motive fleet, then live road-ahead.

    # 1. engine, mock vendors, API (see README "Mountain demo")
    python3 tools/demo_mountain.py --api http://localhost:5080 [--pilot]

Sets road conditions (snow above the snow line on I-70 and Donner), load profiles and trip plans for
five trucks on I-70 (Eisenhower Tunnel / Straight Creek / Vail Pass), the hazmat detour over Loveland
Pass, I-5 Grapevine and I-80 Donner, and prints each pre-trip assessment. The trucks themselves are
driven by tools/mock_telematics.py and arrive through the Samsara and Motive adapters; as they near a
hazard, the road-ahead worker puts a notification with a case in the dispatcher inbox.

--pilot also loads simulated pilot outcomes (tools/simulate_pilot.py) so calibrated likelihoods differ
from the raw physics scores. They are labelled "simulated" everywhere.
Standard library only.
"""
import argparse
import json
import subprocess
import sys
import urllib.error
import urllib.request

CONDITIONS = {
    "i70-wb-eisenhower-vail": {"surface": "wet", "snowLineFt": 10500, "aboveSnowLine": "snow", "source": "demo road report"},
    "i70-wb-hazmat-loveland": {"surface": "wet", "snowLineFt": 10500, "aboveSnowLine": "snow", "source": "demo road report"},
    "i80-wb-donner": {"surface": "wet", "snowLineFt": 6500, "aboveSnowLine": "snow", "source": "demo road report"},
    "i5-nb-grapevine": {"surface": "dry", "source": "demo road report"},
}

TRIPS = [
    {"vehicleId": "truck-301", "routeId": "i70-wb-eisenhower-vail", "cargo": "dry_van", "loadFraction": 1.0, "cargoValueUsd": 140000,
     "truckValueUsd": 165000, "plannedSpeedMph": 58, "engineBrake": False, "driver": "R. Alvarez", "fromMilepost": 216.4},
    {"vehicleId": "truck-302", "routeId": "i70-wb-hazmat-loveland", "cargo": "hazmat_tanker", "loadFraction": 1.0, "cargoValueUsd": 60000,
     "truckValueUsd": 185000, "plannedSpeedMph": 45, "engineBrake": True, "driver": "K. Osei", "fromMilepost": 217.0},
    {"vehicleId": "truck-303", "routeId": "i5-nb-grapevine", "cargo": "reefer", "loadFraction": 1.0, "cargoValueUsd": 95000,
     "truckValueUsd": 170000, "plannedSpeedMph": 60, "engineBrake": False, "driver": "D. Nguyen", "fromMilepost": 4.0},
    {"vehicleId": "truck-304", "routeId": "i80-wb-donner", "cargo": "empty", "loadFraction": 0.0, "cargoValueUsd": 0,
     "truckValueUsd": 150000, "plannedSpeedMph": 48, "engineBrake": True, "driver": "S. Patel", "fromMilepost": 8.0},
    {"vehicleId": "truck-305", "routeId": "i70-wb-eisenhower-vail", "cargo": "flatbed", "loadFraction": 0.9, "cargoValueUsd": 80000,
     "truckValueUsd": 160000, "plannedSpeedMph": 50, "engineBrake": True, "driver": "J. Brooks", "fromMilepost": 204.0},
]


def call(api, method, path, body=None):
    req = urllib.request.Request(api + path, method=method, data=None if body is None else json.dumps(body).encode(),
                                 headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            return json.loads(r.read() or b"null")
    except urllib.error.HTTPError as e:
        print(f"  {method} {path} -> {e.code}: {e.read()[:300]!r}", file=sys.stderr)
        return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--api", default="http://localhost:5080")
    ap.add_argument("--pilot", action="store_true", help="load simulated pilot outcomes for calibration")
    args = ap.parse_args()
    v1 = "/api/v1"

    for route, c in CONDITIONS.items():
        call(args.api, "PUT", f"{v1}/routes/{route}/conditions", c)
    print("Road conditions set: wet below the snow line, snow above it on I-70 (10,500 ft) and Donner (6,500 ft); Grapevine dry.")

    if args.pilot:
        subprocess.run([sys.executable, __file__.replace("demo_mountain.py", "simulate_pilot.py"), "--api", args.api], check=False)

    for t in TRIPS:
        call(args.api, "PUT", f"{v1}/vehicles/{t['vehicleId']}/profile",
             {"cargo": t["cargo"], "loadFraction": t["loadFraction"], "cargoValueUsd": t["cargoValueUsd"], "truckValueUsd": t["truckValueUsd"]})
        res = call(args.api, "POST", f"{v1}/trips/assess", {**t, "user": "demo-dispatcher"})
        if not res:
            continue
        a = res["assessment"]
        print(f"\n{t['vehicleId']} on {a['routeName']} ({t['cargo']}, {t['plannedSpeedMph']} mph, engine brake {'on' if t['engineBrake'] else 'off'})")
        for c in a.get("compliance", []):
            print(f"  ! {c['message']}")
        for h in a.get("hazards", [])[:3]:
            cal = h.get("calibrated", {})
            print(f"  - {h['headline']}")
            print(f"    {cal.get('likelihood', h['likelihood']) * 100:.0f}% ({cal.get('status', 'uncalibrated')}); "
                  f"carrier cost if it happens ${h['cost']['carrierDirectTotal']:,.0f}; advice: {'; '.join(h['advice']['actions'][:2])}")
        if not a.get("hazards"):
            print("  no hazards above threshold")
        if res.get("alternative"):
            alt = res["alternative"]
            print(f"  hazmat detour {alt['routeName']}: {len(alt.get('hazards', []))} hazards, "
                  f"expected exposure ${alt.get('expectedCarrierExposureUsd', 0):,.0f}")
    print("\nTrips planned. Live positions come from the mock Samsara/Motive feeds; watch the inbox and the Road ahead page.")


if __name__ == "__main__":
    main()
