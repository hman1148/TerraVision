#!/usr/bin/env python3
"""Build a dispatch.notification envelope and send it (standard library only).

Print one JSON line, for piping into a Kafka producer:
    python3 tools/send_notification.py --title "Ice on I-80 near Evanston" --severity critical \
        --vehicle truck-101 | docker compose exec -T kafka /opt/kafka/bin/kafka-console-producer.sh \
        --bootstrap-server kafka:9092 --topic terravision.notifications

Or POST it straight to the API (same validation and dedupe as the Kafka path):
    python3 tools/send_notification.py --title "Ice on I-80" --rest http://localhost:5080
"""
import argparse
import json
import sys
import urllib.request
import uuid
from datetime import datetime, timezone


def envelope(a):
    payload = {"title": a.title, "severity": a.severity}
    for key, value in (("body", a.body), ("category", a.category), ("vehicle_id", a.vehicle),
                       ("latitude", a.lat), ("longitude", a.lon), ("link", a.link)):
        if value is not None:
            payload[key] = value
    if a.vehicle and not a.link:
        payload["link"] = f"/vehicles/{a.vehicle}"
    return {
        "event_id": a.id or str(uuid.uuid4()),
        "event_type": "dispatch.notification",
        "schema_version": 1,
        "produced_at": datetime.now(timezone.utc).isoformat(),
        "producer": a.producer,
        "payload": payload,
    }


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--title", required=True)
    ap.add_argument("--body")
    ap.add_argument("--severity", choices=["info", "warning", "critical"], default="warning")
    ap.add_argument("--category")
    ap.add_argument("--vehicle")
    ap.add_argument("--lat", type=float)
    ap.add_argument("--lon", type=float)
    ap.add_argument("--link")
    ap.add_argument("--producer", default="cli")
    ap.add_argument("--id", help="fixed event_id (re-sending it shows the dedupe)")
    ap.add_argument("--rest", help="API base URL; POST instead of printing")
    a = ap.parse_args()

    msg = json.dumps(envelope(a), separators=(",", ":"))
    if not a.rest:
        print(msg)
        sys.exit(0)
    req = urllib.request.Request(a.rest.rstrip("/") + "/api/v1/notifications", data=msg.encode(),
                                 method="POST", headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=10) as r:
            print(r.status, r.read().decode())
    except urllib.error.HTTPError as e:
        print(e.code, e.read().decode(), file=sys.stderr)
        sys.exit(1)
