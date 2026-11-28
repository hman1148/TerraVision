# TerraVision — Truck Accident Risk Prediction

Predicts which trucks are most likely to be involved in a collision, from **telematics** (speed,
acceleration, heading, posted limits) fused with **computer vision** on road-facing dashcam frames
(following distance, time-to-collision, pedestrians/cyclists in path).

| Component | Stack | Role |
|---|---|---|
| `vision-service/` | C++17, CUDA, TensorRT, OpenCV, gRPC | YOLO object detection, ego-lane logic, per-vehicle tracking, monocular distance + TTC |
| `backend/` | .NET 8, ASP.NET Core minimal APIs | Telematics ingestion, safety-event detection, rolling features, explainable risk model, alerts, REST API |
| `web/dispatch-ui/` | Angular 22 (zoneless), NgRx SignalStore, PrimeNG 22, Leaflet, SignalR | Dispatcher UI: fleet board, truck detail, event map, dashcam viewer, alerts, notification inbox |
| `proto/` | Protocol Buffers | The single contract both sides are generated from |
| `schemas/` | JSON Schema | Kafka message contracts (`dispatch.notification` v1) |

```mermaid
flowchart LR
    T[Telematics gateway<br/>Samsara / Motive / Geotab] -->|POST /telemetry| API
    C[Road-facing dashcam] -->|POST /vehicles/id/frames| API
    subgraph API[.NET backend]
        D[SafetyEventDetector<br/>harsh brake / accel / corner, speeding]
        F[FeatureBuilder<br/>rolling 12 h window, exposure-normalised]
        M[IRiskModel<br/>logistic baseline, explainable]
        S[RiskService<br/>score, band, alert on escalation]
        D --> F --> M --> S
    end
    API -->|gRPC AnalyzeFrame| V
    subgraph V[C++/CUDA vision service]
        P[CUDA letterbox kernel] --> Y[YOLO on TensorRT] --> N[decode + NMS] --> L[ego lane + tracker<br/>distance, TTC, headway]
    end
    V -->|detections, lead vehicle, TTC| API
    S --> A[Alerts / dispatch]
    S --> R[GET /fleet/risk]
```

## How a prediction is made

1. **Events.** Each telematics sample runs through `SafetyEventDetector`, with thresholds set for
   Class 7–8 trucks (harsh brake ≤ −0.30 g, cornering ≥ 0.30 g, speeding > limit + 5 mph for 30 s).
   It uses accelerometer values when the gateway sends them. Otherwise it differentiates speed
   (longitudinal) and heading × speed (lateral) across short sample gaps.
2. **Vision.** For each frame the C++ service detects objects with YOLO and decides which are in
   the ego lane. It tracks them across frames per vehicle and estimates for the lead vehicle:
   - **distance**: an average of two monocular cues, class width prior and ground plane
   - **TTC**: a least-squares fit of 1/(apparent width) over time. This is exact for constant
     closing speed and needs no distance estimate.
   - **headway**: distance ÷ truck speed

   The backend turns sustained headway < 1 s into *tailgating*, TTC < 2.5 s into *forward
   collision risk*, and a pedestrian or cyclist in the lane into a *vulnerable road user* event.
3. **Features.** `FeatureBuilder` summarises a rolling 12 h window into exposure-normalised rates:
   harsh events per 100 km, fraction of time speeding, fraction of time tailgating, FCW events per
   hour, minimum TTC, continuous driving since the last 30-minute break, and night driving.
4. **Model.** `LogisticRiskModel` produces a probability, a 0–100 score, a band
   (Low/Moderate/High/Critical) and **ranked drivers**: the per-feature contributions, so every
   score can be explained to a safety manager. An escalation into High or Critical publishes a
   `RiskAlert`.

> **The default model weights are hand-set priors, not fitted.** They encode the direction and
> rough relative importance of each behaviour, so the ranking is meaningful but the probability is
> not calibrated. The next step is fitting the same features against the fleet's labelled history
> (claims, DOT-reportable crashes, coached near-misses). Keep the model behind `IRiskModel`
> (logistic or gradient-boosted via ONNX Runtime).

## Running it

### Vision service (C++/CUDA)

```bash
# deps (Ubuntu 24.04): cmake g++ libopencv-dev libgrpc++-dev protobuf-compiler-grpc libgtest-dev
# + CUDA toolkit for the kernels, + TensorRT for the production backend
cmake -S vision-service -B vision-service/build -DTV_WITH_CUDA=ON -DTV_WITH_TENSORRT=ON
cmake --build vision-service/build -j
./vision-service/build/tv_vision_tests
./vision-service/build/terravision-vision --model models/yolo.engine --listen 0.0.0.0:50051 --pool 2
```

Backends: `tensorrt` (`.engine`/`.plan`, CUDA preprocessing straight into the input binding) or
`opencv` (`.onnx`, CPU, for development). The OpenCV DNN backend needs **OpenCV ≥ 4.8** to run
YOLOv8/YOLO11. Ubuntu's packaged 4.6 can't, so `Dockerfile.cpu` builds 4.10. The server runs a
warm-up inference at startup and exits with a clear message if the backend can't run the model.
`--pool N` keeps N engines (each with its own CUDA stream) so N frames are in flight per GPU. See
`models/README.md` for exporting YOLO and building engines.

### Backend (.NET 8)

```bash
cd backend
dotnet test
dotnet run --project src/Terravision.Api          # http://localhost:5000 by default
# Telematics-only build with no NuGet packages and no vision:
dotnet run --project src/Terravision.Api -p:EnableVisionGrpc=false
```

Configuration lives under `Terravision:*` in `appsettings.json` (env vars: `Terravision__Vision__Endpoint`, …).
If no vision endpoint is set, scoring still works from telematics and the frames endpoint returns 503.

### Everything together

```bash
docker compose up --build                                            # GPU host, models/yolo.engine
python3 tools/simulate_fleet.py --api http://localhost:5080 --trucks 6 --minutes 90
```

For a CPU-only host, set `VISION_DOCKERFILE=Dockerfile.cpu MODEL_FILE=yolo.onnx` and remove the
`deploy:` GPU reservation from `docker-compose.yml`.

## Dispatcher UI (`web/dispatch-ui`)

```bash
cd web/dispatch-ui
npm ci
npm start                     # http://localhost:4200, proxies /api and /hubs to the API on :5080
npx ng build --define "PRIMEUI_LICENSE='your-key'"   # production build
```

| Screen | What it answers |
|---|---|
| **Fleet** (`/fleet`) | Which trucks need attention now? Trucks ranked by score, with a road-sign score plate, the top reasons, events in the last hour, open alerts. Low-risk rows are deliberately muted. |
| **Truck** (`/vehicles/:id`) | Why is this truck risky? Ranked drivers, a 12 h score trend, route and events on a map, an event timeline, recent dashcam frames. |
| **Map** (`/map`) | Where is it happening? Trucks coloured by band, events by type, filters by type and time window. |
| **Dashcam frame** (dialog, or `/frames/:id`) | What did the camera see? YOLO boxes over the frame (lead vehicle amber, pedestrian/cyclist in lane red), with TTC, following distance, gap and speed beside it. |
| **Alerts** (`/alerts`) | Escalations into High/Critical, acknowledged with a name and a note. |
| **Notifications** (inbox in the top bar) | Messages published to Kafka by other services (weather, HOS, road closures). Critical ones also toast. |

State lives in NgRx SignalStores: `FleetStore`, `AlertsStore`, `EventsStore` and `NotificationsStore` are app-wide and
patched live from SignalR (`/hubs/fleet`). `VehicleDetailStore` is scoped to the truck page and refreshes (debounced)
when that truck changes. After a reconnect, every store reloads anything missed.

> **PrimeNG 22 needs a PrimeUI license key.** It's free under the Community license for organizations under $1M
> revenue with fewer than 5 developers (see https://primeui.dev/licenses), otherwise a paid per-developer license.
> Without a key the app shows an "Invalid PrimeUI License" notice. Pass the key at build time
> (`--define "PRIMEUI_LICENSE='…'"`, or `--build-arg PRIMEUI_LICENSE=…` for the API image). Don't commit it.

Map tiles come from openstreetmap.org, which is fine for development. For production use, pick a tile provider
whose terms cover your traffic.

## Dispatcher notifications over Kafka

Any service can notify dispatchers by publishing to **`terravision.notifications`**. The message uses the same envelope
as the rest of the platform (schema: `schemas/dispatch.notification.v1.schema.json`):

```json
{
  "event_id": "7f3c…",
  "event_type": "dispatch.notification",
  "schema_version": 1,
  "produced_at": "2026-11-27T19:30:00Z",
  "producer": "weather-agent",
  "payload": {
    "title": "Black ice reported on I-80 near Evanston",
    "body": "Two fleet trucks braked hard within 4 minutes at mile 6, westbound.",
    "severity": "critical",
    "category": "weather",
    "vehicle_id": "truck-101",
    "link": "/vehicles/truck-101"
  }
}
```

The API consumes the topic (Confluent.Kafka; `Terravision:Kafka:BootstrapServers`) and validates each message. It
dedupes on `event_id` (at-least-once delivery, idempotent handling), stores the message in the inbox and pushes it to
every open UI over SignalR. Invalid messages go to `terravision.notifications.dlq` with the reason in a `tv-error` header.
Offsets are committed only after handling. By default each API instance uses its own consumer group, so every instance's
dispatchers see every message; with a SignalR backplane, set one shared `GroupId`. `POST /api/v1/notifications` accepts
the same envelope for producers without Kafka access.

```bash
docker compose up -d kafka kafka-init api
python3 tools/send_notification.py --title "Ice on I-80 near Evanston" --severity critical --vehicle truck-101 \
  | docker compose exec -T kafka /opt/kafka/bin/kafka-console-producer.sh --bootstrap-server kafka:9092 --topic terravision.notifications
```

## API

| Method | Path | Body / query |
|---|---|---|
| POST | `/api/v1/telemetry` | `{ "points": [TelemetryPoint…] }`, ≤ 10 000; late/duplicate/implausible points are rejected and counted |
| POST | `/api/v1/vehicles/{id}/frames` | multipart: `image`, `capturedAt`, `speedMps`, optional `sequence`, `focalLengthPx`, `mountHeightM` |
| POST | `/api/v1/vision-observations` | `VisionObservation` produced elsewhere (e.g. batch video reprocessing) |
| GET | `/api/v1/vehicles/{id}/risk` | current `RiskAssessment` with drivers and features |
| GET | `/api/v1/vehicles/{id}/events?since=` | safety events, newest first |
| GET | `/api/v1/fleet/risk?top=25` | fleet ranked by score |
| POST | `/api/v1/vehicles/{id}/frames/analyzed` | multipart: `image` + `analysis` JSON, for frames already analysed on an in-cab GPU |
| GET | `/api/v1/fleet/overview` | one summary row per truck (score, position, open alerts, events in the last hour) |
| GET | `/api/v1/vehicles/{id}/history?hours=12&stepMinutes=15` | score timeline, recomputed from stored data |
| GET | `/api/v1/vehicles/{id}/track?stepSeconds=30` | downsampled route |
| GET | `/api/v1/events?since=&limit=` | fleet-wide events for the map |
| GET | `/api/v1/vehicles/{id}/frames`, `/api/v1/frames/{id}`, `/api/v1/frames/{id}/image` | analysed dashcam frames (latest 25 per truck) |
| GET / POST | `/api/v1/alerts`, `/api/v1/alerts/{id}/acknowledge` | alert list; acknowledge with `{ user, note }` |
| GET / POST | `/api/v1/notifications`, `/{id}/read`, `/read-all` | dispatcher inbox; POST the Kafka envelope to send |
| WS | `/hubs/fleet` | SignalR: `assessmentUpdated`, `eventsDetected`, `alertRaised`, `alertUpdated`, `frameAnalyzed`, `notificationReceived`, `notificationsRead` |
| GET | `/health` | liveness + whether vision is configured |

## Design notes

- **One contract.** C++ server stubs and the C# client are both generated from
  `proto/terravision/vision/v1/vision.proto`. Per-frame failures come back in-band
  (`FrameAnalysis.error`) so one corrupt JPEG doesn't kill a stream.
- **Sticky routing for vision.** TTC needs consecutive frames from the same truck, and the
  tracker state lives in the vision process. With several replicas, route by `vehicle_id`
  (consistent hashing) or hold one `AnalyzeStream` per vehicle.
- **Per-vehicle state in the backend.** Hot state is in memory, keyed by vehicle, with
  retention measured from each vehicle's newest data (so historical replays and backfills work).
  To scale out, partition vehicles across instances (e.g. Kafka keyed by vehicle id) and persist
  events and assessments to PostGIS, matching the TerraVision platform design.
- **Wide-angle caveat.** Monocular distance on fisheye-ish fleet cameras is approximate. Pass a
  calibrated `focalLengthPx` per camera model. TTC (scale-rate based) is far less sensitive to this.

## Verification status

| Check | Status |
|---|---|
| C++ build incl. CUDA kernel (nvcc 12.0, sm_75) | ✅ |
| C++ unit tests: letterbox, decode/NMS, class map, ego lane, distance, TTC, registry | ✅ 13 pass; GPU-vs-CPU kernel parity test skipped (no GPU on build host) |
| C++ preprocessing + decode vs Ultralytics on real YOLO11n / YOLOv8n output (`bus.jpg`) | ✅ YOLO11n identical boxes; YOLOv8n within a few px on one box |
| gRPC server: health, in-band error on bad image, fail-fast warm-up | ✅ |
| TensorRT backend | ⚠️ written against the TensorRT 10 API, **not compiled**: TensorRT unavailable on the build host |
| .NET Domain/Application/Api build (warnings as errors) | ✅ |
| API end to end over HTTP with `tools/simulate_fleet.py` | ✅ risky trucks → Critical with alerts, normal → Low |
| `Terravision.Infrastructure.Vision` (gRPC client), `Terravision.Infrastructure.Kafka` (consumer) + real xUnit runner | ⚠️ **not compiled**: need NuGet packages |
| .NET tests incl. history, track, alert book, notification validation/dedupe/expiry/inbox | ✅ 31 pass (xUnit stand-in) |
| Angular production build | ✅ no errors or warnings |
| UI against the live API in headless Chrome: all screens, frame overlay with real YOLO11n detections, acknowledge flow, notification inbox, day/night | ✅ no console errors |
| Notifications via REST: accept, duplicate ignored, unsafe link rejected, SignalR push | ✅ |
| Kafka consumer against a real broker | ⚠️ not run: no Kafka broker or NuGet here; it shares its handler with the tested REST path |
| Docker images | ⚠️ not built |

## Next steps

1. Build the TensorRT backend on a GPU box and run the kernel parity test (`ctest`).
2. Add a Samsara adapter (webhooks + stats feed → `TelemetryPoint`, safety-event media → frames).
3. Persist events and assessments to PostGIS, and generate training sets from history with `FeatureBuilder`.
4. Fit the model on labelled incidents, then calibrate (reliability curve) before showing probabilities.
5. Fine-tune YOLO on fleet dashcam data (debris, work zones, night/rain), and replace the fixed ego-lane trapezoid with a lane-segmentation head.
