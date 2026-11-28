// Mirrors the .NET API contracts (camelCase JSON, enums as strings).

export type RiskBand = 'Low' | 'Moderate' | 'High' | 'Critical';

export type SafetyEventType =
  | 'HarshBrake'
  | 'HarshAcceleration'
  | 'HarshCornering'
  | 'Speeding'
  | 'Tailgating'
  | 'ForwardCollisionRisk'
  | 'VulnerableRoadUserInPath';

export type EventSource = 'Telematics' | 'Vision';
export type AlertStatus = 'Open' | 'Acknowledged';

export interface RiskDriver {
  feature: string;
  value: number;
  contribution: number;
}

export interface RiskFeatures {
  vehicleId: string;
  asOf: string;
  windowHours: number;
  distanceKm: number;
  movingHours: number;
  harshBrakesPer100Km: number;
  harshAccelsPer100Km: number;
  harshCornersPer100Km: number;
  speedingFraction: number;
  speedStdDevMps: number;
  visionCoverageFraction: number;
  tailgatingFraction: number;
  forwardCollisionRisksPerHour: number;
  minTimeToCollisionS: number;
  vulnerableRoadUserEventsPerHour: number;
  continuousDrivingHours: number;
  nightFraction: number;
  insufficientExposure: boolean;
}

export interface RiskAssessment {
  vehicleId: string;
  asOf: string;
  probability: number;
  score: number;
  band: RiskBand;
  drivers: RiskDriver[];
  features: RiskFeatures;
  modelVersion: string;
  insufficientData: boolean;
}

export interface FleetVehicleSummary {
  vehicleId: string;
  score: number;
  band: RiskBand;
  probability: number;
  insufficientData: boolean;
  topDrivers: RiskDriver[];
  asOf: string;
  lastSeen: string | null;
  latitude: number | null;
  longitude: number | null;
  speedMps: number | null;
  openAlerts: number;
  eventsLastHour: number;
  modelVersion: string;
}

export interface SafetyEvent {
  vehicleId: string;
  type: SafetyEventType;
  source: EventSource;
  timestamp: string;
  severity: number;
  magnitude: number;
  latitude: number | null;
  longitude: number | null;
}

export interface ScorePoint {
  at: string;
  score: number;
  band: RiskBand;
  probability: number;
  insufficientData: boolean;
}

export interface TrackPoint {
  at: string;
  latitude: number;
  longitude: number;
  speedMps: number;
}

export interface RiskAlert {
  id: string;
  vehicleId: string;
  raisedAt: string;
  previousBand: RiskBand;
  band: RiskBand;
  score: number;
  topDrivers: RiskDriver[];
}

export interface AlertRecord {
  alert: RiskAlert;
  status: AlertStatus;
  acknowledgedBy: string | null;
  acknowledgedAt: string | null;
  note: string | null;
}

export interface VisionObservation {
  vehicleId: string;
  timestamp: string;
  vehicleSpeedMps: number;
  leadVehiclePresent: boolean;
  leadDistanceM: number | null;
  timeToCollisionS: number | null;
  headwayS: number | null;
  vulnerableRoadUserInPath: boolean;
  detectionCount: number;
  modelVersion: string;
}

export interface DetectedObject {
  class: string;
  confidence: number;
  x1: number;
  y1: number;
  x2: number;
  y2: number;
  trackId: number;
  inEgoLane: boolean;
}

export interface StoredFrame {
  id: string;
  vehicleId: string;
  capturedAt: string;
  contentType: string;
  observation: VisionObservation;
  detections: DetectedObject[];
  inferenceMs: number;
  events: SafetyEvent[];
}

export type NotificationSeverity = 'Info' | 'Warning' | 'Critical';

/** A dispatcher notification, delivered from Kafka (or REST) via SignalR. */
export interface DispatchNotification {
  id: string;
  title: string;
  body: string | null;
  severity: NotificationSeverity;
  category: string | null;
  vehicleId: string | null;
  latitude: number | null;
  longitude: number | null;
  link: string | null;
  producedAt: string;
  receivedAt: string;
  producer: string;
  read: boolean;
  /** Set when the notification opened an evidence case (road-ahead warnings). */
  caseId?: string | null;
}

// ------------------------------------------------------------------ 3D scenario engine

export type IncidentType = 'none' | 'rear_end' | 'rollover' | 'run_off_road' | 'jackknife' | 'runaway';
export type SurfaceKind = 'dry' | 'wet' | 'snow' | 'ice';
export type CargoKind = 'dry_van' | 'reefer' | 'flatbed' | 'tanker' | 'hazmat_tanker' | 'empty';

export interface LatLon {
  lat: number;
  lon: number;
}

export interface Mechanism {
  type: IncidentType;
  label: string;
  likelihood: number;
  stationM: number;
  demandRatio: number;
  speedMps: number;
  reason: string;
  location: LatLon;
}

export interface CostLine {
  key: string;
  label: string;
  low: number;
  expected: number;
  high: number;
  basis: string;
  source: string;
}

export interface RenderStatus {
  key: string;
  status: 'queued' | 'rendering_preview' | 'preview_ready' | 'rendering' | 'done' | 'failed';
  progress: number;
  clipUrl?: string;
  posterUrl?: string;
  /** Quick low-resolution clip, available seconds after queuing while the full clip renders. */
  previewUrl?: string;
  previewPosterUrl?: string;
  previewRenderSeconds?: number;
  renderSeconds?: number;
  error?: string;
}

export interface ScenarioInputEcho {
  startStationM: number;
  conditions: { surface: SurfaceKind; visibilityM: number; night: boolean; friction: number };
  truck: { cargo: CargoKind; loadFraction: number; cargoValueUsd: number; truckValueUsd: number; grossMassKg: number; rolloverThresholdG: number };
  driver: { speedMps: number; headwayS: number; usesEngineBrake: boolean; fatigued: boolean; distracted: boolean; curveSpeedCompliance: number; brakesInCurves: boolean };
}

export interface CorridorSummary {
  id: string;
  name: string;
  description: string;
  terrainSource: string;
  roadName: string;
  lengthM: number;
  speedLimitMps: number;
  start: LatLon;
  end: LatLon;
  defaults: ScenarioInputEcho;
}

export interface ScenarioResult {
  corridor: CorridorSummary;
  input: ScenarioInputEcho;
  mostLikely: { type: IncidentType; label: string; likelihood: number; stationM: number; reason: string; location: LatLon };
  mechanisms: Mechanism[];
  crashLikelihood: number;
  timeToEventS: number;
  distanceToEventM: number;
  impactSpeedMps: number;
  severity: { pFatal: number; pInjury: number; pPropertyOnly: number };
  cost: {
    carrierDirect: CostLine[];
    carrierDirectTotal: number;
    societal: CostLine | null;
    expectedCarrierExposure: number;
    expectedSocietalExposure: number;
    notes: string[];
  };
  path: { t: number; lat: number; lon: number; speedMps: number }[];
  notes: string[];
  render?: RenderStatus;
  vehicleId?: string;
  match?: { corridorId: string; corridorName: string; stationM: number; distanceFromCentrelineM: number };
}

/** What-if overrides sent with a prediction (merged over live state and corridor defaults). */
export interface ScenarioOverrides {
  driver?: { speedMps?: number; headwayS?: number; usesEngineBrake?: boolean };
  conditions?: { surface?: SurfaceKind; visibilityM?: number; night?: boolean };
  truck?: { cargo?: CargoKind; cargoValueUsd?: number; loadFraction?: number };
}


// ---------------------------------------------------------------- road ahead (mountain routes)

export type Surface = 'dry' | 'wet' | 'snow' | 'ice';
export type MechanismKind = 'runaway' | 'rollover' | 'run_off_road' | 'jackknife' | 'rear_end' | 'none';

export interface RouteSummary {
  id: string;
  name: string;
  region: string;
  highway: string;
  direction: string;
  vertical: string;
  milepostLabel: string;
  milepostSuffix: string;
  summary: string;
  lengthMi: number;
  segments: number;
  hazmatAlternativeId: string | null;
  sources: string[];
  start: { lat: number; lon: number };
  end: { lat: number; lon: number };
}

export interface RouteSegmentDef {
  index: number;
  name: string;
  highway: string;
  mpStart: number;
  mpEnd: number;
  startStationM: number;
  lengthM: number;
  gradePct: number;
  maxGradePct: number;
  curveRadiusM: number | null;
  tunnel: boolean;
  hazmatProhibited: boolean;
  chainStation: boolean;
  brakeCheckArea: boolean;
  escapeRampsMp: number[];
  truckSpeedLimitMph: number | null;
  notes: string;
}

export interface RouteProfilePoint {
  stationM: number;
  lat: number;
  lon: number;
  mp: number;
  elevationFt: number;
  gradePct: number;
}

export interface RouteDetail extends RouteSummary {
  segmentList: RouteSegmentDef[];
  profile: RouteProfilePoint[];
}

export interface RouteConditions {
  surface: Surface;
  snowLineFt: number | null;
  aboveSnowLine: Surface;
  visibilityM?: number | null;
  night: boolean;
  source?: string;
  updatedAt?: string | null;
}

export interface MechanismScoreJson {
  type: MechanismKind;
  likelihood: number;
  stationM: number;
  demandRatio: number;
  speedMps: number;
  reason: string;
  calibrated?: number;
}

export interface SegmentRisk {
  index: number;
  name: string;
  highway: string;
  startStationM: number;
  endStationM: number;
  mpStart: number;
  mpEnd: number;
  gradePct: number;
  maxGradePct: number;
  minRadiusM: number | null;
  elevationStartFt: number;
  elevationEndFt: number;
  surface: Surface;
  brakeTempInC: number;
  brakeTempPeakC: number;
  plannedSpeedMph: number;
  top: MechanismScoreJson;
  mechanisms: MechanismScoreJson[];
  crashLikelihood: number;
  tunnel: boolean;
  escapeRampsMp: number[];
  chainStation: boolean;
  truckSpeedLimitMph: number | null;
  notes: string;
}

export interface CostLineJson {
  key: string;
  label: string;
  low: number;
  expected: number;
  high: number;
  basis: string;
  source: string;
}

export interface Hazard {
  segment: SegmentRisk;
  mechanism: MechanismKind;
  likelihood: number;
  calibrated?: { likelihood: number; status: CalibrationStatus };
  endMilepost: number;
  distanceAheadM: number;
  distanceAheadMi: number;
  etaS: number;
  peakMilepost: number;
  position: { lat: number; lon: number };
  headline: string;
  advice: { maxSpeedMph: number | null; engineBrake: boolean; likelihoodAfter: number; actions: string[] };
  smoothBraking: boolean;
  severity: { pFatal: number; pInjury: number; pPropertyOnly: number };
  cost: {
    carrierDirect: CostLineJson[];
    carrierDirectTotal: number;
    societal: { label: string; expected: number; source: string };
    expectedCarrierExposure: number;
    expectedSocietalExposure: number;
  };
  expectedCarrierExposureUsd?: number;
  scene: { sceneId: string; startStationM: number; initialBrakeTempC: number; surface: Surface };
  predictRequest: Record<string, unknown>;
  render?: RenderStatus;
}

export interface Compliance {
  code: 'hazmat_tunnel' | 'chain_law' | 'truck_speed' | string;
  message: string;
  milepost: number;
}

export type CalibrationStatus = 'uncalibrated' | 'provisional' | 'calibrated';

export interface RoadAheadResult {
  routeId: string;
  routeName: string;
  milepostLabel: string;
  milepostSuffix: string;
  fromPosition: string;
  fromStationM: number;
  fromMilepost: number;
  toStationM: number;
  toMilepost: number;
  position: { lat: number; lon: number };
  input: ScenarioInputEcho;
  conditions: RouteConditions;
  segments: SegmentRisk[];
  hazards: Hazard[];
  compliance: Compliance[];
  crashLikelihood: number;
  crashLikelihoodRaw?: number;
  brakeTempNowC?: number;
  expectedCarrierExposureUsd: number;
  calibration?: { status: CalibrationStatus | 'n/a'; observations: number; note: string };
  notes: string[];
  vehicleId?: string;
  match?: { routeId: string; routeName: string; stationM: number; milepost: number; offsetM: number };
  trip?: TripPlan | null;
  notifiedCaseId?: string;
}

export interface RoadAheadBrief {
  vehicleId: string;
  routeId: string;
  routeName: string;
  fromPosition: string;
  stationM: number;
  milepost: number;
  speedMps: number;
  cargo: CargoKind;
  hazardCount: number;
  top: { mechanism: MechanismKind; likelihood: number; segment: string; distanceAheadMi: number; etaS: number; headline: string } | null;
  expectedCarrierExposureUsd: number;
  calibration: string | null;
}

export interface TripPlan {
  tripId: string;
  vehicleId: string;
  routeId: string;
  cargo: CargoKind;
  loadFraction: number;
  cargoValueUsd: number | null;
  truckValueUsd: number | null;
  plannedSpeedMph: number;
  engineBrake: boolean;
  driver: string | null;
  departAt: string | null;
  createdBy: string;
  createdAt: string;
  caseId: string;
  fromMilepost: number | null;
}

export interface PreTripRequest {
  vehicleId: string;
  routeId: string;
  cargo: CargoKind;
  loadFraction: number;
  cargoValueUsd: number | null;
  truckValueUsd: number | null;
  plannedSpeedMph: number;
  engineBrake: boolean;
  driver: string | null;
  departAt: string | null;
  fromMilepost: number | null;
  conditions: RouteConditions | null;
  user: string;
}

export interface PreTripResult {
  trip: TripPlan;
  assessment: RoadAheadResult;
  alternative: RoadAheadResult | null;
}

// ---------------------------------------------------------------- cases & evidence

export type EvidenceKind =
  | 'pre_trip_assessment'
  | 'prediction_issued'
  | 'notification_delivered'
  | 'dispatcher_acknowledged'
  | 'dispatcher_action'
  | 'residual_risk_assessed'
  | 'outcome_recorded';

export interface EvidenceRecord {
  seq: number;
  id: string;
  at: string;
  kind: EvidenceKind;
  caseId: string | null;
  vehicleId: string | null;
  actor: string;
  summary: string;
  data: Record<string, any>;
  prevHash: string;
  hash: string;
}

export interface CaseSummary {
  caseId: string;
  vehicleId: string | null;
  openedAt: string;
  lastAt: string;
  title: string;
  mechanism: MechanismKind | null;
  likelihood: number | null;
  expectedCostUsd: number | null;
  status: 'open' | 'acknowledged' | 'actioned' | 'closed';
  lastAction: string | null;
  outcome: string | null;
  entries: number;
}

export interface CaseDetail {
  caseId: string;
  summary: CaseSummary | null;
  entries: EvidenceRecord[];
}

export interface VerifyResult {
  ok: boolean;
  count: number;
  brokenAtSeq: number | null;
  reason: string | null;
  headHash: string;
}

export type CaseAction = 'slow_down' | 'engine_brake' | 'hold' | 'reroute' | 'chain_up' | 'driver_briefed' | 'no_action';

export interface CaseActionRequest {
  user: string;
  action: CaseAction;
  note: string | null;
  speedMph: number | null;
  engineBrake: boolean | null;
  routeId: string | null;
}

export interface OutcomeRequest {
  vehicleId: string;
  kind: 'incident' | 'near_miss' | 'none';
  mechanism: MechanismKind | null;
  caseId: string | null;
  source: string;
  note: string | null;
}

// ---------------------------------------------------------------- calibration

export interface ReliabilityBin {
  from: number;
  to: number;
  count: number;
  meanPredicted: number;
  meanCalibrated: number;
  observedRate: number;
}

export interface MechanismCalibration {
  mechanism: MechanismKind;
  status: CalibrationStatus;
  observations: number;
  positives: number;
  a: number;
  b: number;
  c: number;
  brierRaw: number;
  brierCalibrated: number;
  logLossRaw: number;
  logLossCalibrated: number;
  bins: ReliabilityBin[];
  routeOffsets: Record<string, number>;
  nodes: { raw: number; calibrated: number; count: number }[];
}

export interface CalibrationReport {
  observations: number;
  openPredictions: number;
  thresholds: { provisional: { observations: number; positives: number }; calibrated: { observations: number; positives: number } };
  bySource: Record<string, number>;
  mechanisms: MechanismCalibration[];
}

// ---------------------------------------------------------------- integrations

export interface SourceStatus {
  name: string;
  vendor: string;
  enabled: boolean;
  lastPollAt: string | null;
  lastSuccessAt: string | null;
  lastError: string | null;
  pointsIngested: number;
  safetyEventsIngested: number;
  vehiclesSeen: number;
  newestDataAt: string | null;
  dataLagSeconds: number | null;
  consecutiveFailures: number;
}

export interface IntegrationsReport {
  sources: SourceStatus[];
  vehicleMap: Record<string, string>;
  generic: { endpoint: string; note: string };
}
