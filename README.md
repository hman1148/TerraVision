# TerraVision — Truck Accident Risk Prediction

**What it is for:** road-ahead crash risk for dispatchers running heavy and hazmat loads over mountain
corridors. Incumbent telematics (Samsara, Motive, Lytx) score *drivers* for safety managers, after the
fact. TerraVision tells *dispatch*, before the truck gets there: "this truck, at this weight and speed,
reaches a 7% downgrade in 4 miles on a wet road, and brake fade is the likely failure", with what to tell
the driver, what it would cost, and a record of what dispatch did about it. It sits on top of the
telematics a fleet already has (Samsara, Motive, or any gateway pushing positions), and its likelihoods
are calibrated against the fleet's own outcomes on each corridor.

| Wedge | How it shows up in the product |
|---|---|
| Road ahead, not just the driver | `/routes/{id}/ahead`: every segment ahead scored with brake heat carried between segments; pre-trip plans and live monitoring |
| One hard vertical first | Mountain grades and hazmat/tanker: I-70 (Eisenhower Tunnel, Straight Creek, Vail Pass), the hazmat detour over Loveland Pass, I-5 Grapevine, I-80 Donner |
| On top of telematics | Samsara (stats feed + safety events stream) and Motive adapters, vehicle id mapping for mixed fleets, generic push endpoint |
| Dollars and evidence | Cost if it happens and expected exposure per hazard; a hash-chained evidence ledger of warning → acknowledgement → action → residual risk → outcome, exportable per case |
| Calibration as the moat | A pilot loop resolves every predicted segment against outcomes (crash events, near misses, runaway-ramp use, claims) and fits per-mechanism, per-corridor calibration |

Predicts which trucks are most likely to be involved in a collision, from **telematics** (speed,
acceleration, heading, posted limits) fused with **computer vision** on road-facing dashcam frames
(following distance, time-to-collision, pedestrians/cyclists in path).

| Component | Stack | Role |
|---|---|---|
| `vision-service/` | C++17, CUDA, TensorRT, OpenCV, gRPC | YOLO object detection, ego-lane logic, per-vehicle tracking, monocular distance + TTC |
| `backend/` | .NET 8, ASP.NET Core minimal APIs + MVC integration controllers | Telematics ingestion, weather fusion, safety-event detection, rolling features, explainable risk model, alerts, REST API |
| `web/dispatch-ui/` | Angular 22 (zoneless), NgRx SignalStore, PrimeNG 22, Leaflet, SignalR | Dispatcher UI: fleet board, truck detail, event map, dashcam viewer, alerts, notification inbox |
| `scenario-engine/` | C++17, Vulkan (headless), GLSL, cpp-httplib, GDAL | Predicts the most likely crash ahead and how it unfolds; road-ahead risk on mountain routes; costs it; renders it in 3D |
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

### Weather and telematics plugins

Weather enrichment is a module in the existing API, not a separate microservice: it uses the same
live vehicle state and identifier mapping. New integration endpoints use ASP.NET Core MVC
controllers with typed C# models. Existing endpoints remain unchanged.

Location-based weather is **opt-in**: set `Terravision__Weather__Enabled=true`, or run Compose with
`WEATHER_ENABLED=true`. This sends truck coordinates to Open-Meteo. The default public endpoint
is for development/non-commercial use; production commercial use needs an appropriate provider
subscription and adapter configuration. Weather is modeled atmospheric data, not a measurement
of pavement friction. Open-Meteo attribution must be retained when displaying its data.

- `GET /api/v1/vehicles/{vehicleId}/weather` resolves weather at the latest truck position and returns
  `conditions`, original `observations`, per-field `fieldSources`, and explicit `warnings`.
- `POST /api/v1/vehicles/{vehicleId}/weather/observations` accepts a normalized onboard/gateway
  observation for a known truck (first ingest its position through the existing telemetry pipeline):

  ```json
  {
    "source": "fleet-gateway",
    "observedAt": "2026-11-28T18:00:00Z",
    "latitude": 39.68,
    "longitude": -105.93,
    "surface": "Ice",
    "visibilityM": 500,
    "night": false,
    "temperatureC": -2,
    "precipitationMmPerHour": 1.2,
    "windMps": 8
  }
  ```

  Use the actual observation timestamp: the example must be updated when testing. Source, time,
  latitude, and longitude are required; measurements are optional but at least one is required.
  Surface values are Dry/Wet/Snow/Ice (case-insensitive). Invalid, stale, or future observations
  return 400; unknown trucks return 404. Older observations never overwrite newer observations
  from the same source. As with existing ingestion endpoints, deploy behind an authenticated
  gateway and restrict who can submit readings.

**Fusion and rendering.** Fresh, nearby onboard readings win field by field (newest source first);
the location weather provider fills missing fields. Dispatcher corridor conditions override
weather, and explicit scenario what-if overrides win last. Vehicle scenario responses include a
`weather` object for provenance; `sentRequest.conditions` shows the final values actually sent.
The C# `ScenarioWeatherConditions` contract maps directly to C++ `tv::scenario::Conditions`:
`surface` is serialized lowercase, `visibilityM` is meters, and `night` is boolean. The existing
C++ physics and renderer already use these for friction, snow/ice/wet appearance, fog, and lighting.
Temperature, precipitation rate, and wind are retained in observations but are **not new wind or
temperature physics models**. Weather codes infer a surface proxy; they do not prove ice is present.

`Terravision:Weather` controls the five-minute cache, maximum observation age (30 minutes),
maximum truck-position age (five minutes), and location match radius (5 km). Movement beyond the
radius invalidates cached weather. Stale truck positions never trigger a current-weather request.
Provider failures and missing fields are exposed as warnings and logged; missing fields retain
the existing scene defaults, not fabricated clear-weather observations. The integration currently
enriches **vehicle scenario predictions/renders**, not route-wide forecasts or the driver-risk
model. Manual corridor and road-ahead conditions continue to work as before.

**Adding plugins.** Implement `ITelematicsSource` and register each configured connection with
`AddTelematicsSource(...)` before the API is built. The shared poller discovers all DI registrations,
requires unique source names, and retains the existing vendor rate-limit/backoff handling. Return
normalized `TelematicsWeatherObservation` entries in `TelematicsBatch.Weather` using mapped
TerraVision vehicle IDs, SI units, and actual sensor timestamps. Invalid weather is logged and
rejected without dropping otherwise valid telemetry. Samsara/Motive adapters remain unchanged:
no unsupported vendor weather fields are assumed. The observation endpoint is the push alternative.
Implement `IWeatherProvider` and replace its DI registration to use another location-weather API.

Observation and cache storage are in-memory, like the existing live vehicle state. Extracting a
weather microservice later requires shared/persisted state or a typed request carrying vehicle
position and onboard observations; do not create a second independent vehicle-state pipeline.
The current geolocation/terrain implementation is intentionally untouched.

### Everything together

```bash
docker compose up --build                                            # GPU host, models/yolo.engine
python3 tools/simulate_fleet.py --api http://localhost:5080 --trucks 6 --minutes 90
```

The API runs as a non-root user with a writable `/app/data` directory. Compose stores its evidence
and calibration ledgers in the `api-data` volume so they survive container recreation.
If the UI reports `ECONNREFUSED` on port 5080, check `docker compose ps -a` and
`docker compose logs api` for a backend startup failure.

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

## Road ahead on mountain corridors

### Routes (`scenario-engine/src/route.cpp`)

| Route | What's modelled |
|---|---|
| `i70-wb-eisenhower-vail` | Georgetown Hill, Eisenhower Tunnel (1.64%, dry inside, hazmat prohibited), Straight Creek 7% for 5.5 mi with ramps at MP 212 and 209, Dillon, Ten Mile Canyon, Vail Pass (7% pitches, trucks over 15 t limited to 45 mph, ramps at MP 185.7 and 182.3) |
| `i70-wb-hazmat-loveland` | The mandated hazmat routing: US-6 over Loveland Pass (11,992 ft, hairpins, 6-7% both sides), back to I-70 at Silverthorne |
| `i5-nb-grapevine` | Tejon Summit, the brake-check area, Grapevine Hill 6% for 5 mi with escape ramps 3.3 and 3.6 mi from its top |
| `i80-wb-donner` | Truckee to Donner Summit (7,239 ft) and 3-6% for about 30 mi down the west slope through the chain areas |

Grades, lengths, mileposts and ramp locations come from published sources (CDOT, Caltrans, CHP, the Colorado
Sun, crashforensics.com; listed per route in the API and UI). They are approximate profiles, not surveyed
alignments; the elevation checks in the tests hold them to the published summit and valley elevations.

### Scoring the road ahead

Each segment in the window is run through the same demand-vs-capacity physics as the 3D corridors, in order,
**carrying brake temperature and speed from one segment to the next**: a long climb lets the brakes cool, a
long descent heats them for the curve at the bottom, and a live truck starts with brakes warmed by the
5 miles behind it. Conditions can differ by elevation (wet below a snow line, snow above it; tunnels are dry).
Posted truck limits are followed as closely as the driver follows curve advisories.

For each hazard the engine returns a dispatcher sentence, the mechanism, where it peaks, brake temperature,
cost if it happens, and **advice that is re-scored to confirm it works**: the least intrusive fix first
(engine brake at the current speed), then lower speeds, then smooth braking before curves, chains or holding
the load when no speed is safe. Compliance checks flag hazmat-tunnel rules, likely chain law and truck limits.
Each hazard carries a ready-made `/predict` request for a 3D scene of that stretch.

```bash
tv-scenario routes
echo '{"fromMilepost":216,"truck":{"cargo":"dry_van"},"driver":{"speedMps":26.8,"usesEngineBrake":false},
       "conditions":{"surface":"wet","snowLineFt":10500,"aboveSnowLine":"snow"}}' > req.json
tv-scenario ahead i70-wb-eisenhower-vail req.json
# "This truck (80,000 lb dry van, 60 mph) reaches a 7% downgrade in 2.3 mi (Straight Creek descent, MP 212.7)
#  on a wet road. Brake fade and a runaway is the likely failure: brakes reach about 662°C by MP 208.2."
```

### In the backend and UI

- **Pre-trip** (`POST /api/v1/trips/assess`, UI *Trips*): the whole route for this load, speed and weather. A
  hazmat load on a route with a tunnel ban is also assessed on the mandated detour, side by side.
- **Live** (`RoadAheadWorker`, UI *Road ahead* and the truck page): trucks with fresh positions are map-matched
  to a route (direction-aware; hazmat loads match the hazmat routing on shared stretches) and the next 30 miles
  are scored every 15 s. A hazard that is likely enough (calibrated ≥ 30%) and close enough (≤ 25 min) puts one
  notification in the inbox, opens a **case**, and queues the 3D clip.
- **Cases** (UI *Cases*): acknowledgement, the instruction given (slow down to N mph, engine brake, hold,
  reroute, chain up), the **re-scored risk after the instruction**, and the outcome. Every entry goes into a
  hash-chained, file-backed ledger (`data/evidence.jsonl`); `GET /api/v1/evidence/verify` checks the chain and
  `GET /api/v1/cases/{id}/packet` exports a self-contained, verifiable record for claims review or counsel.

## Telematics adapters

| Source | How | Notes |
|---|---|---|
| Samsara | `GET /fleet/vehicles/stats/feed?types=gps,ecuSpeedMph,engineStates` every 5 s, following `endCursor`; `GET /safety-events/stream` every 30 s | ECU speed preferred over GPS speed; camera events map to harsh brake, cornering, speeding, following distance, forward-collision warning; crashes become pilot outcomes; HTTP 429 backs off; a token without the safety scope still streams positions |
| Motive | `GET /v1/vehicle_locations` (paged) | Last-known fixes; only newer fixes are used. Speed unit is configurable (assumed mph; confirm on a live account) |
| Anything else | `POST /api/v1/telemetry` | Vendor-neutral `TelemetryPoint` batches |

Trucks are matched across vendors by normalised name ("Truck 201" → `truck-201`) or an explicit
`Terravision:Telematics:VehicleMap` entry. *Telematics sources* in the UI shows lag, volume and errors per source.
Configure with `Terravision:Telematics:Samsara:ApiToken` / `BaseUrl` and `Terravision:Telematics:Motive:ApiKey`.
Field names follow the vendors' API references; the adapters are tested against recorded-shape responses and a
mock server, not against live accounts.

## Calibration

Every segment a tracked truck is about to drive becomes an open prediction per mechanism (the score just before
it enters). Outcomes mark it as happened: a vendor crash event (incident), hard braking or a forward-collision
warning (rear-end near miss), a reported runaway-ramp use or a claim (`POST /api/v1/outcomes`, or the case page).
When the truck clears the segment, or the window expires, the rest resolve as "didn't happen". Near misses count
on purpose: crashes are rare, near misses outnumber them and show risk earlier, so the calibrated number is the
chance of a near miss or worse on that stretch.

The fit (`Calibrator`) is a beta calibration per mechanism (handles physics scores that saturate near 1) with a
prior centred on "no change", then observed rates per score band shrunk toward that curve and made monotone,
plus a per-corridor offset shrunk toward zero. Below 50 resolved predictions (or 5 positives) scores pass
through unchanged and are labelled *physics score*; 300 and 30 for *calibrated*. Historical outcomes can be
imported with `POST /api/v1/calibration/observations`. The UI *Calibration* page shows reliability diagrams,
Brier scores before and after, and which corridors run riskier than the fleet curve.

`tools/simulate_pilot.py` loads invented pilot outcomes so the demo shows calibration at work; they are labelled
`simulated` everywhere and removable with `--clear`.

## Mountain demo

```bash
# 1. scenario engine
scenario-engine/build/tv-scenario-server --listen 127.0.0.1:8090 --renders ./renders
# 2. mock Samsara + Motive driving five trucks over the routes (3x speed)
python3 tools/mock_telematics.py --scenario http://localhost:8090 --port 8095 --speed 3
# 3. API polling the mock vendors
Terravision__Telematics__Samsara__ApiToken=demo Terravision__Telematics__Samsara__BaseUrl=http://localhost:8095 \
Terravision__Telematics__Motive__ApiKey=demo Terravision__Telematics__Motive__BaseUrl=http://localhost:8095 \
dotnet run --project backend/src/Terravision.Api -p:EnableKafka=false -p:EnableVisionGrpc=false
# 4. UI: cd web/dispatch-ui && npm start
# 5. conditions, load profiles, pre-trip plans (and simulated pilot outcomes)
python3 tools/demo_mountain.py --api http://localhost:5080 --pilot
```

Truck 301 (loaded van, engine brake off) heads into Straight Creek and Vail Pass; 302 is a hazmat tanker on the
Loveland detour in snow; 303 (Motive) runs the Grapevine; 304 is an empty trailer over Donner in snow; 305
(Motive) is a flatbed on Vail Pass with the engine brake on. Warnings arrive in the inbox with a case; record
an action on the case and the residual risk is computed and logged.

## Rendering speed

| Change | Effect (960×540, 2× supersampled, Mesa lavapipe, 2 cores) |
|---|---|
| Static meshes split into tiles, frustum-culled per pass (camera and sun shadow box) with draw distances for small detail | ~870k → ~80k triangles per frame |
| Static shadow casters rendered once per clip into a cached depth map; only vehicles re-rendered each frame | shadow pass ~60k → ~2k triangles per frame |
| Frames streamed raw into ffmpeg from a writer thread (box-filter downsample off the render thread) instead of a PNG per frame | ~95 ms per frame of PNG compression removed from the critical path |
| Preview pass (640×360, no supersampling, 15 fps) queued ahead of the full clip | first moving picture in ~9 s |

A 10-second showcase clip went from about 3 minutes to **53 s**; the preview is ready in **~9 s**. A test renders
the same frames with and without the shadow cache and checks they match. On a GPU both should be seconds.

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
| GET | `/api/v1/routes`, `/api/v1/routes/{id}?step=` | mountain routes; segments and elevation profile |
| GET / PUT | `/api/v1/routes/{id}/conditions` | `{ surface, snowLineFt, aboveSnowLine, visibilityM, night }` |
| POST | `/api/v1/trips/assess` | pre-trip plan (truck, route, load, speed, engine brake, weather); opens a case |
| GET / POST | `/api/v1/vehicles/{id}/road-ahead` | live road ahead (`?fresh=true` to recompute); POST what-if overrides, `render: true` for the 3D clip |
| GET | `/api/v1/fleet/road-ahead` | one road-ahead summary per tracked truck |
| GET | `/api/v1/cases`, `/api/v1/cases/{id}`, `/api/v1/cases/{id}/packet` | cases, timeline, verifiable export |
| POST | `/api/v1/cases/{id}/acknowledge`, `/api/v1/cases/{id}/actions` | `{ user, note }`; `{ user, action, speedMph?, engineBrake?, routeId?, note }` → residual risk |
| GET | `/api/v1/evidence`, `/api/v1/evidence/verify` | ledger entries; chain verification |
| POST | `/api/v1/outcomes` | `{ vehicleId, kind: incident\|near_miss\|none, mechanism?, caseId?, source, note }` |
| GET / POST / DELETE | `/api/v1/calibration`, `/api/v1/calibration/observations` | fits and reliability; bulk import; clear (`?source=simulated`) |
| GET | `/api/v1/integrations` | telematics source health and vehicle id map |
| WS | `/hubs/fleet` | SignalR: `assessmentUpdated`, `eventsDetected`, `alertRaised`, `alertUpdated`, `frameAnalyzed`, `notificationReceived`, `notificationsRead`, `roadAheadUpdated`, `caseUpdated` |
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
| .NET tests incl. history, track, alert book, notification validation/dedupe/expiry/inbox; Samsara/Motive mapping, cursors, 429 and missing scopes; evidence chain and tamper detection; calibration fit, saturation, corridor offsets, pilot-loop resolution; road-ahead matching, notify-once, residual risk, hazmat detour | ✅ 51 pass (xUnit stand-in) |
| Mountain demo end to end: mock Samsara + Motive → adapters → road-ahead worker → inbox + cases → actions with residual risk; UI pages in headless Chrome | ✅ no app console errors (map tiles can't load offline) |
| Samsara / Motive against live accounts | ⚠️ not run: no credentials here; field names from the vendors' API references |
| Angular production build | ✅ no errors or warnings |
| UI against the live API in headless Chrome: all screens, frame overlay with real YOLO11n detections, acknowledge flow, notification inbox, day/night | ✅ no console errors |
| Notifications via REST: accept, duplicate ignored, unsafe link rejected, SignalR push | ✅ |
| Kafka consumer against a real broker | ⚠️ not run: no Kafka broker or NuGet here; it shares its handler with the tested REST path |
| Scenario engine tests: physics vs published braking/rollover figures, each corridor's predicted incident, trajectories (rollover ends on its side, rear-end shoves the car, no pass-through), costs, dataset; route profiles vs published elevations, Straight Creek runaway and advice that fixes it, brake heat carried between segments and warmed for live trucks, hazmat/chain compliance, renderable route scenes, JSON | ✅ 26 pass |
| Renderer tests: cached static shadows match a full shadow pass; tiles behind the camera are culled | ✅ 2 pass (lavapipe) |
| Render timing, 10 s clip at 960×540 ×2 SS on lavapipe | ✅ ~3 min → 53 s; preview ~9 s |
| Vulkan renderer on Mesa lavapipe: all 7 corridors to MP4, shadows and procedural materials | ✅ (no GPU here: GPU path not exercised) |
| Scenario server, API proxy, map matching, auto-prediction notifications, UI panel and library against the live demo | ✅ no console errors |
| Model training on 20k synthetic rows | ✅ accuracy 0.755 vs 0.470 baseline |
| ONNX export of the trained classifier | ⚠️ skl2onnx could not convert this model type here |
| Docker images | ⚠️ not built |

## Next steps

1. Build the TensorRT backend on a GPU box and run the kernel parity test (`ctest`).
2. Run the Samsara and Motive adapters against a pilot fleet's accounts; pull safety-event video into the frame pipeline.
3. Persist events and assessments to PostGIS, and generate training sets from history with `FeatureBuilder`.
4. Start a pilot on one corridor (I-70 or the Grapevine): replace the simulated outcomes with real ones, and add live weather (NWS) and DOT chain-law feeds to set route conditions automatically.
5. Fine-tune YOLO on fleet dashcam data (debris, work zones, night/rain), and replace the fixed ego-lane trapezoid with a lane-segmentation head.
