# TerraVision — Truck Accident Risk Prediction

Predicts which trucks are most likely to be involved in a collision, from **telematics** (speed,
acceleration, heading, posted limits) fused with **computer vision** on road-facing dashcam frames
(following distance, time-to-collision, pedestrians/cyclists in path).

| Component | Stack | Role |
|---|---|---|
| `vision-service/` | C++17, CUDA, TensorRT, OpenCV, gRPC | YOLO object detection, ego-lane logic, per-vehicle tracking, monocular distance + TTC |
| `backend/` | .NET 8, ASP.NET Core minimal APIs | Telematics ingestion, safety-event detection, rolling features, explainable risk model, alerts, REST API |
| `web/dispatch-ui/` | Angular 22 (zoneless), NgRx SignalStore, PrimeNG 22, Leaflet, SignalR | Dispatcher UI: fleet board, truck detail, event map, dashcam viewer, alerts, notification inbox |
| `scenario-engine/` | C++17, Vulkan (headless), GLSL, cpp-httplib, GDAL | Predicts the most likely crash ahead and how it unfolds; costs it; renders it in 3D |
| `training/` | Python, scikit-learn | Synthetic labelled scenarios and a training/evaluation script |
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

## 3D crash scenarios (`scenario-engine`)

For a truck on a modeled road stretch ("corridor"), the scenario engine answers four questions:
- **Where** is a crash most likely?
- **How** would it unfold?
- **How likely** is it?
- **What would it cost?**

The Vulkan renderer turns the answer into a short 3D clip for the dispatcher.

**Physics.** Five mechanisms are evaluated along the road ahead, each as demand against capacity:

| Mechanism | Demand | Capacity |
|---|---|---|
| Rollover | lateral acceleration in a curve (with trailer amplification) | static rollover threshold (≈0.35 g loaded van, 0.33 g tanker, 0.55 g empty) |
| Run-off-road | lateral acceleration | tyre-road friction (dry 0.75, wet 0.5, snow 0.25, ice 0.10) |
| Jackknife | braking while cornering on low friction | friction, worse with a light trailer |
| Runaway | brake temperature on long downgrades (heat in vs convective cooling) | fade from ~300 °C |
| Rear-end | stopping distance (reaction + air-brake lag + braking on the grade) | distance at which a queue or braking vehicle becomes visible (sight, fog, night) |

The ratio maps to a 0–1 likelihood. The most likely mechanism is simulated frame by frame: the
truck's path, roll and trailer articulation, plus any struck vehicles. **These likelihoods are
physics-based scores, not probabilities fitted to crash history**, and every screen says so.
Braking is calibrated to published stopping distances, and rollover thresholds to UMTRI-type
figures. Tests in `tests/test_physics.cpp` pin both.

**Cost** (`cost.cpp`):
- **Carrier direct costs if the crash happens:** truck damage, cargo loss (reefer spoilage), fuel or hazmat cleanup, recovery and downtime. Every line carries its basis and source; fleet-specific shares are marked as configurable assumptions.
- **Severity-weighted societal cost** from FMCSA's 2023-dollar figures: $49,398 non-injury, $326,810 injury, $15,230,414 fatal. These are comprehensive societal costs, not out-of-pocket.
- **Risk-weighted exposure:** likelihood × carrier total.

**Rendering** (`src/render`). Headless Vulkan: no window, so it runs on servers and in CI.
- **Device:** uses the GPU when present, otherwise falls back to Mesa lavapipe on the CPU.
- **Lighting:** a 2048² sun shadow map with PCF, filmic tone mapping, sky with sun and clouds, sun-tinted aerial haze, fog, wet and night looks.
- **Procedural materials:** asphalt grain and wheel-path polish, puddles, terrain variation with rock strata, building windows with sky reflections, water.
- **Geometry and output:** detailed tractor-trailers (van, reefer, flatbed, tanker, hazmat), guardrails, bridges, cities and trees. Output is 2× supersampled, three camera shots per clip with line-of-sight solving, H.264 via ffmpeg.
- **Speed:** a 10 s 960×540 clip takes about 3 minutes on lavapipe and seconds on a GPU.

**Terrain.** The seven showcase corridors use generated terrain shaped around exact road alignments.
The UI labels it "generated for the demo, not surveyed". `loadGeoTiffTerrain` (USGS 3DEP GeoTIFF via
GDAL) and `loadOsmBuildings` (OpenStreetMap GeoJSON) load real data for real corridors. Photoreal
imagery, such as Google Photorealistic 3D Tiles, would need a Maps Platform key and its terms.

```bash
cmake -S scenario-engine -B scenario-engine/build && cmake --build scenario-engine/build -j
./scenario-engine/build/tv_scenario_tests
./scenario-engine/build/tv-scenario predict all                       # JSON predictions
./scenario-engine/build/tv-scenario showcase --out renders            # 3D clips for every corridor
./scenario-engine/build/tv-scenario-server --listen 0.0.0.0:8090 --renders renders --prerender
```

| Showcase corridor | Predicted | Why |
|---|---|---|
| Mountain pass downgrade | Runaway at the bottom curve | 7 km at 6% without engine brake: brakes ≈550 °C. With the engine brake: 3% |
| Icy bridge curve (night) | Run-off-road | 380 m curve at 52 mph needs 0.13 g; ice gives 0.08 g |
| Interchange ramp, hazmat tanker | Rollover | 60 m loop at 37 mph needs 0.49 g; tanker tips at 0.33 g. At 25 mph: 5% |
| Downtown signal queue in rain | Rear-end into stopped cars | queue visible 75 m ahead; distracted stop needs 114 m |
| Two-lane hill crest in fog | Rear-end | stopped equipment visible at 70 m; needs 129 m |
| Interstate work zone in rain | Rear-end | 1.0 s gap at 65 mph; the car ahead stops 144 m shorter |
| Snowy downhill curve, empty trailer | Jackknife | braking in a 260 m curve on snow with a light trailer |

### Training examples (`training/`)

```bash
./scenario-engine/build/tv-scenario dataset --n 20000 --seed 7 --out training/scenarios_20k.csv
python training/train_scenario_model.py training/scenarios_20k.csv --out training/out
```

**Dataset.** Each row is a random road stretch, weather, truck, load and driver. Labels come from a
*perturbed* world, so they're noisy by design: friction, reaction time, speed and sight distance are
randomized, and traffic events are drawn. The data is risk-enriched (about half the trips end in an
incident) so every class has examples.

**Results on 20,000 rows** (held-out 20%):
- **Incident type:** accuracy 0.755 against a 0.470 majority baseline; macro-F1 0.64 against 0.11.
- **Weak class:** runaways are rare and weakly learned.
- **Most informative features:** friction, planned lateral g, hard-braking hazards, braking in curves, queues ahead, engine-brake use.

The full report is in `training/out/REPORT.md`. Retrain on real labelled incidents before using any rates.

### Live demo

```bash
# terminals: tv-scenario-server, the API (Terravision__Scenario__Endpoint=http://localhost:8090), npm start
python3 tools/demo_live.py --api http://localhost:5080 --speed 4
```

**Setup.** Seven trucks drive the seven corridors on their real road geometry, so the API
map-matches them. Each has its own load profile and driving style, with 30 minutes of history
backfilled.

**What happens:**
- **Escalation:** risky trucks escalate to Critical.
- **Prediction:** the backend asks the scenario engine about the road ahead, using the truck's live speed, dashcam following distance, hours driving, load and road conditions.
- **Notification:** a "predicted incident" notification lands in the inbox, with a link to the truck.
- **On the truck page:** the 3D clip, the cost breakdown and what-if controls (speed, following distance, surface, load, engine brake), with the saving shown against the current plan.
- **Scripted messages:** black ice, brake temperature and hours-of-service notifications arrive like Kafka messages. Pass `--kafka` to send them through the broker.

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
| **Predicted incident** (truck page) | What is most likely to happen next and what it would cost: 3D clip, ranked mechanisms, cost lines with sources, what-ifs. |
| **Scenarios** (`/scenarios`) | The showcase corridors with their predicted crashes in 3D, for demos, training and what-ifs. |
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
| Scenario engine tests: physics vs published braking/rollover figures, each corridor's predicted incident, trajectories (rollover ends on its side, rear-end shoves the car, no pass-through), costs, dataset | ✅ 17 pass |
| Vulkan renderer on Mesa lavapipe: all 7 corridors to MP4, shadows and procedural materials | ✅ (no GPU here: GPU path not exercised) |
| Scenario server, API proxy, map matching, auto-prediction notifications, UI panel and library against the live demo | ✅ no console errors |
| Model training on 20k synthetic rows | ✅ accuracy 0.755 vs 0.470 baseline |
| ONNX export of the trained classifier | ⚠️ skl2onnx could not convert this model type here |
| Docker images | ⚠️ not built |

## Next steps

1. Build the TensorRT backend on a GPU box and run the kernel parity test (`ctest`).
2. Add a Samsara adapter (webhooks + stats feed → `TelemetryPoint`, safety-event media → frames).
3. Persist events and assessments to PostGIS, and generate training sets from history with `FeatureBuilder`.
4. Fit the model on labelled incidents, then calibrate (reliability curve) before showing probabilities.
5. Fine-tune YOLO on fleet dashcam data (debris, work zones, night/rain), and replace the fixed ego-lane trapezoid with a lane-segmentation head.
