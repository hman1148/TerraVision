import { RiskBand, SafetyEventType } from './models';

type TagSeverity = 'success' | 'secondary' | 'info' | 'warn' | 'danger' | 'contrast';

export const BANDS: RiskBand[] = ['Critical', 'High', 'Moderate', 'Low'];

/** What each risk band asks the dispatcher to do, in everyday words. */
export const BAND_ACTION: Record<RiskBand, string> = {
  Critical: 'Act now',
  High: 'Check soon',
  Moderate: 'Keep an eye on',
  Low: 'OK',
};

export const BAND_HINT: Record<RiskBand, string> = {
  Critical: 'Very likely to have a crash or near miss. Call the driver now.',
  High: 'Driving is getting risky. Check in with the driver soon.',
  Moderate: 'Some risky driving. No action needed yet.',
  Low: 'Driving safely. Nothing to do.',
};

export function bandSeverity(band: RiskBand | null | undefined): TagSeverity {
  switch (band) {
    case 'Critical':
      return 'danger';
    case 'High':
      return 'warn';
    case 'Moderate':
      return 'info';
    default:
      return 'secondary'; // Low is deliberately quiet: nothing to do
  }
}

/**
 * Risk colours, shared by plates, map and chart. Red and reflective amber are reserved for risk;
 * Low is a muted grey so attention goes only to trucks that need action.
 */
export const BAND_COLOR: Record<RiskBand, string> = {
  Critical: '#e5484d',
  High: '#f2b705',
  Moderate: '#7a9cc6',
  Low: '#7c8794',
};

export interface EventMeta {
  label: string;
  icon: string;
  color: string;
  unit: string;
}

export const EVENT_META: Record<SafetyEventType, EventMeta> = {
  HarshBrake: { label: 'Harsh brake', icon: 'pi pi-stop-circle', color: '#e5484d', unit: 'm/s²' },
  HarshAcceleration: { label: 'Harsh acceleration', icon: 'pi pi-forward', color: '#f97316', unit: 'm/s²' },
  HarshCornering: { label: 'Harsh cornering', icon: 'pi pi-replay', color: '#d946ef', unit: 'm/s²' },
  Speeding: { label: 'Speeding', icon: 'pi pi-gauge', color: '#f5a524', unit: 'mph over' },
  Tailgating: { label: 'Tailgating', icon: 'pi pi-arrows-h', color: '#3b82f6', unit: 's headway' },
  ForwardCollisionRisk: { label: 'Near miss with vehicle ahead', icon: 'pi pi-exclamation-triangle', color: '#dc2626', unit: 's TTC' },
  VulnerableRoadUserInPath: { label: 'Pedestrian / cyclist in path', icon: 'pi pi-user', color: '#14b8a6', unit: 'mph' },
};

export const EVENT_TYPES = Object.keys(EVENT_META) as SafetyEventType[];

const MPS_TO_MPH = 2.23694;
export const mph = (mps: number | null | undefined): number | null => (mps == null ? null : mps * MPS_TO_MPH);

/** Human-readable magnitude, converting speeds to mph for US dispatchers. */
export function eventMagnitude(type: SafetyEventType, magnitude: number): string {
  switch (type) {
    case 'HarshBrake':
    case 'HarshAcceleration':
    case 'HarshCornering':
      return `${(Math.abs(magnitude) / 9.80665).toFixed(2)} g`;
    case 'Speeding':
      return `+${(magnitude * MPS_TO_MPH).toFixed(0)} mph`;
    case 'Tailgating':
      return `${magnitude.toFixed(1)} s behind the vehicle ahead`;
    case 'ForwardCollisionRisk':
      return `${magnitude.toFixed(1)} s from impact`;
    case 'VulnerableRoadUserInPath':
      return `at ${(magnitude * MPS_TO_MPH).toFixed(0)} mph`;
  }
}

interface FeatureMeta {
  label: string;
  format: (v: number) => string;
}

const pct = (v: number) => `${(v * 100).toFixed(0)}%`;

export const FEATURE_META: Record<string, FeatureMeta> = {
  harsh_brakes_per_100km: { label: 'Harsh braking', format: (v) => `${v.toFixed(1)} / 100 km` },
  harsh_accels_per_100km: { label: 'Harsh acceleration', format: (v) => `${v.toFixed(1)} / 100 km` },
  harsh_corners_per_100km: { label: 'Harsh cornering', format: (v) => `${v.toFixed(1)} / 100 km` },
  speeding_fraction: { label: 'Time speeding', format: pct },
  speed_stddev_mps: { label: 'Uneven speed', format: (v) => `±${(v * MPS_TO_MPH).toFixed(1)} mph` },
  tailgating_fraction: { label: 'Time tailgating', format: pct },
  forward_collision_risks_per_hour: { label: 'Near misses with vehicle ahead', format: (v) => `${v.toFixed(1)} per hour` },
  min_time_to_collision_s: { label: 'Closest call', format: (v) => `${v.toFixed(1)} s from impact` },
  vru_events_per_hour: { label: 'Pedestrians / cyclists in path', format: (v) => `${v.toFixed(1)} per hour` },
  continuous_driving_hours: { label: 'Driving without a break', format: (v) => `${v.toFixed(1)} h` },
  night_fraction: { label: 'Night driving', format: pct },
};

export function featureLabel(name: string): string {
  return FEATURE_META[name]?.label ?? name;
}

export function featureValue(name: string, value: number): string {
  return FEATURE_META[name]?.format(value) ?? value.toFixed(2);
}

/** "3 min ago" style label; falls back to a date for anything older than a day. */
export function ago(iso: string | null | undefined, now = Date.now()): string {
  if (!iso) return '—';
  const s = Math.max(0, Math.round((now - new Date(iso).getTime()) / 1000));
  if (s < 60) return `${s}s ago`;
  if (s < 3600) return `${Math.round(s / 60)} min ago`;
  if (s < 86400) return `${Math.round(s / 3600)} h ago`;
  return new Date(iso).toLocaleDateString();
}

export const INCIDENT_ICON: Record<string, string> = {
  none: 'pi pi-check-circle',
  rear_end: 'pi pi-arrow-right-arrow-left',
  rollover: 'pi pi-replay',
  run_off_road: 'pi pi-directions-alt',
  jackknife: 'pi pi-sitemap',
  runaway: 'pi pi-angle-double-down',
};

export const usd = (v: number | null | undefined): string =>
  v == null ? '—' : v >= 1e6 ? `$${(v / 1e6).toFixed(2)}M` : v >= 1e3 ? `$${Math.round(v / 1e3)}k` : `$${Math.round(v)}`;

export function eta(seconds: number): string {
  if (seconds < 90) return `${Math.round(seconds)} s`;
  if (seconds < 5400) return `${Math.round(seconds / 60)} min`;
  return `${(seconds / 3600).toFixed(1)} h`;
}

export const CARGO_LABEL: Record<string, string> = {
  dry_van: 'Dry van',
  reefer: 'Refrigerated',
  flatbed: 'Flatbed',
  tanker: 'Tanker',
  hazmat_tanker: 'Hazmat tanker',
  empty: 'Empty trailer',
};

// ---------------------------------------------------------------- road ahead

export const MECHANISM_LABEL: Record<string, string> = {
  runaway: 'Brake fade / runaway',
  rollover: 'Rollover',
  run_off_road: 'Run-off-road',
  jackknife: 'Jackknife',
  rear_end: 'Rear-end',
  none: 'None likely',
};

export const MECHANISM_ICON: Record<string, string> = {
  runaway: 'pi pi-angle-double-down',
  rollover: 'pi pi-replay',
  run_off_road: 'pi pi-directions',
  jackknife: 'pi pi-sitemap',
  rear_end: 'pi pi-car',
  none: 'pi pi-check-circle',
};

/** Risk colour for a likelihood: same scale as the risk bands (Critical >= 60%, High >= 30%, Moderate >= 15%). */
export function likelihoodColor(p: number | null | undefined): string {
  if (p == null) return '#7c8794';
  if (p >= 0.6) return '#e5484d';
  if (p >= 0.3) return '#f2b705';
  if (p >= 0.15) return '#7a9cc6';
  return '#7c8794';
}

export function likelihoodSeverity(p: number | null | undefined): 'danger' | 'warn' | 'info' | 'secondary' {
  if (p == null) return 'secondary';
  if (p >= 0.6) return 'danger';
  if (p >= 0.3) return 'warn';
  if (p >= 0.15) return 'info';
  return 'secondary';
}

export const CALIBRATION_LABEL: Record<string, string> = {
  uncalibrated: 'Physics score',
  provisional: 'Provisional calibration',
  calibrated: 'Calibrated',
  'n/a': '',
};

export const CALIBRATION_HINT: Record<string, string> = {
  uncalibrated: 'Not enough resolved outcomes yet: this is the physics score (demand vs capacity), not a fitted probability.',
  provisional: 'Fitted to the fleet’s resolved outcomes, but there are still few of them.',
  calibrated: 'Fitted to the fleet’s resolved outcomes: chance of a near miss or worse on this stretch.',
};

export const SURFACES = [
  { label: 'Dry', value: 'dry' },
  { label: 'Wet', value: 'wet' },
  { label: 'Snow', value: 'snow' },
  { label: 'Ice', value: 'ice' },
];

export const CASE_ACTION_LABEL: Record<string, string> = {
  slow_down: 'Slow down',
  engine_brake: 'Engine brake and low gear',
  hold: 'Hold the truck',
  reroute: 'Reroute',
  chain_up: 'Chain up',
  driver_briefed: 'Driver briefed',
  no_action: 'No action needed',
};
