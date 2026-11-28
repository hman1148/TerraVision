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
  status: 'queued' | 'rendering' | 'done' | 'failed';
  progress: number;
  clipUrl?: string;
  posterUrl?: string;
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
