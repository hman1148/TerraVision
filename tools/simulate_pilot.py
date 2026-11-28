#!/usr/bin/env python3
"""Simulated pilot outcomes for the calibration demo (clearly labelled source="simulated").

    python3 tools/simulate_pilot.py --api http://localhost:5080 [--n 6000] [--clear]

A real pilot resolves each live prediction against what happened on that pass (vendor crash events,
hard-braking near misses, reported runaway-ramp use, claims). Until a fleet has that history, this
script generates plausible resolved predictions so the calibration page and calibrated likelihoods can
be demonstrated. The assumed "truth" below is invented for the demo: the physics overstates runaways on
the Grapevine (good escape ramps, brake-check discipline) and understates jackknifes on Donner (shade
ice). Remove with --clear or DELETE /api/v1/calibration/observations?source=simulated.
Standard library only.
"""
import argparse
import json
import random
import urllib.request
from datetime import datetime, timedelta, timezone

# mechanism -> route -> function(raw score) -> chance of a near miss or worse on that pass (invented)
TRUTH = {
    "runaway": {"i70-wb-eisenhower-vail": lambda p: 0.55 * p, "i70-wb-hazmat-loveland": lambda p: 0.6 * p,
                "i5-nb-grapevine": lambda p: 0.3 * p, "i80-wb-donner": lambda p: 0.45 * p},
    "jackknife": {"i70-wb-eisenhower-vail": lambda p: min(1, 0.8 * p + 0.01), "i70-wb-hazmat-loveland": lambda p: min(1, 0.8 * p + 0.01),
                  "i5-nb-grapevine": lambda p: 0.5 * p, "i80-wb-donner": lambda p: min(1, 1.15 * p + 0.03)},
    "rollover": {r: (lambda p: 0.5 * p) for r in ["i70-wb-eisenhower-vail", "i70-wb-hazmat-loveland", "i5-nb-grapevine", "i80-wb-donner"]},
    "run_off_road": {r: (lambda p: 0.45 * p) for r in ["i70-wb-eisenhower-vail", "i70-wb-hazmat-loveland", "i5-nb-grapevine", "i80-wb-donner"]},
    "rear_end": {r: (lambda p: min(1, 1.4 * p + 0.02)) for r in ["i70-wb-eisenhower-vail", "i70-wb-hazmat-loveland", "i5-nb-grapevine", "i80-wb-donner"]},
}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--api", default="http://localhost:5080")
    ap.add_argument("--n", type=int, default=6000, help="resolved predictions per mechanism")
    ap.add_argument("--seed", type=int, default=11)
    ap.add_argument("--clear", action="store_true", help="only remove simulated observations")
    args = ap.parse_args()
    url = args.api + "/api/v1/calibration/observations"
    urllib.request.urlopen(urllib.request.Request(url + "?source=simulated", method="DELETE"), timeout=30).read()
    if args.clear:
        print("removed simulated observations")
        return
    rng = random.Random(args.seed)
    now = datetime.now(timezone.utc)
    obs = []
    for mech, routes in TRUTH.items():
        for i in range(args.n):
            route = rng.choice(list(routes))
            raw = rng.random() ** 2.2  # most passes are low-risk
            happened = rng.random() < routes[route](raw)
            obs.append({"mechanism": mech, "routeId": route, "segmentIndex": rng.randint(0, 10), "predicted": round(raw, 4),
                        "occurred": happened, "at": (now - timedelta(days=rng.uniform(0, 120))).isoformat(), "source": "simulated",
                        "outcomeKind": ("near_miss" if rng.random() < 0.88 else "incident") if happened else "none"})
    req = urllib.request.Request(url, method="POST", data=json.dumps(obs).encode(), headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as r:
        print("calibration:", json.loads(r.read()))


if __name__ == "__main__":
    main()
