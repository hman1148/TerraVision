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
