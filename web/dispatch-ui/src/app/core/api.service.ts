import { HttpClient, HttpParams } from '@angular/common/http';
import { Injectable, inject } from '@angular/core';
import { Observable } from 'rxjs';

import {
  AlertRecord,
  CorridorSummary,
  RenderStatus,
  ScenarioOverrides,
  ScenarioResult,
  DispatchNotification,
  AlertStatus,
  FleetVehicleSummary,
  RiskAssessment,
  SafetyEvent,
  ScorePoint,
  StoredFrame,
  TrackPoint,
  RouteSummary,
  RouteDetail,
  RouteConditions,
  RoadAheadResult,
  RoadAheadBrief,
  PreTripRequest,
  PreTripResult,
  TripPlan,
  CaseSummary,
  CaseDetail,
  EvidenceRecord,
  VerifyResult,
  CaseActionRequest,
  OutcomeRequest,
  CalibrationReport,
  IntegrationsReport,
} from './models';

/** Thin typed client over /api/v1. Paths are relative; the dev server proxies them (proxy.conf.json). */
@Injectable({ providedIn: 'root' })
export class ApiService {
  private readonly http = inject(HttpClient);
  private readonly base = '/api/v1';

  fleetOverview(): Observable<FleetVehicleSummary[]> {
    return this.http.get<FleetVehicleSummary[]>(`${this.base}/fleet/overview`);
  }

  fleetEvents(since?: string, limit = 5000): Observable<SafetyEvent[]> {
    let params = new HttpParams().set('limit', limit);
    if (since) params = params.set('since', since);
    return this.http.get<SafetyEvent[]>(`${this.base}/events`, { params });
  }

  assessment(vehicleId: string): Observable<RiskAssessment> {
    return this.http.get<RiskAssessment>(`${this.base}/vehicles/${encodeURIComponent(vehicleId)}/risk`);
  }

  history(vehicleId: string, hours = 12, stepMinutes = 15): Observable<ScorePoint[]> {
    const params = new HttpParams().set('hours', hours).set('stepMinutes', stepMinutes);
    return this.http.get<ScorePoint[]>(`${this.base}/vehicles/${encodeURIComponent(vehicleId)}/history`, { params });
  }

  events(vehicleId: string): Observable<SafetyEvent[]> {
    return this.http.get<SafetyEvent[]>(`${this.base}/vehicles/${encodeURIComponent(vehicleId)}/events`);
  }

  track(vehicleId: string, stepSeconds = 30): Observable<TrackPoint[]> {
    const params = new HttpParams().set('stepSeconds', stepSeconds);
    return this.http.get<TrackPoint[]>(`${this.base}/vehicles/${encodeURIComponent(vehicleId)}/track`, { params });
  }

  frames(vehicleId: string): Observable<StoredFrame[]> {
    return this.http.get<StoredFrame[]>(`${this.base}/vehicles/${encodeURIComponent(vehicleId)}/frames`);
  }

  frame(frameId: string): Observable<StoredFrame> {
    return this.http.get<StoredFrame>(`${this.base}/frames/${encodeURIComponent(frameId)}`);
  }

  frameImageUrl(frameId: string): string {
    return `${this.base}/frames/${encodeURIComponent(frameId)}/image`;
  }

  alerts(status?: AlertStatus, vehicleId?: string): Observable<AlertRecord[]> {
    let params = new HttpParams().set('limit', 500);
    if (status) params = params.set('status', status);
    if (vehicleId) params = params.set('vehicleId', vehicleId);
    return this.http.get<AlertRecord[]>(`${this.base}/alerts`, { params });
  }

  notifications(limit = 200): Observable<{ unread: number; items: DispatchNotification[] }> {
    return this.http.get<{ unread: number; items: DispatchNotification[] }>(`${this.base}/notifications`, {
      params: new HttpParams().set('limit', limit),
    });
  }

  markNotificationRead(id: string): Observable<DispatchNotification> {
    return this.http.post<DispatchNotification>(`${this.base}/notifications/${encodeURIComponent(id)}/read`, {});
  }

  markAllNotificationsRead(): Observable<{ marked: number }> {
    return this.http.post<{ marked: number }>(`${this.base}/notifications/read-all`, {});
  }

  // ---------------------------------------------------------------- 3D scenarios

  vehicleScenario(vehicleId: string, overrides: ScenarioOverrides | null = null): Observable<ScenarioResult> {
    return this.http.post<ScenarioResult>(`${this.base}/vehicles/${encodeURIComponent(vehicleId)}/scenario`, overrides ?? {});
  }

  corridors(): Observable<CorridorSummary[]> {
    return this.http.get<CorridorSummary[]>(`${this.base}/scenarios/corridors`);
  }

  corridorScenario(corridorId: string, overrides: ScenarioOverrides | null = null): Observable<ScenarioResult> {
    return this.http.post<ScenarioResult>(`${this.base}/scenarios/predict`, { corridorId, ...(overrides ?? {}) });
  }

  /** Prediction from a ready-made request (a road-ahead hazard's predictRequest), merged with what-if overrides. */
  scenarioFromRequest(request: Record<string, unknown>, overrides: ScenarioOverrides | null = null): Observable<ScenarioResult> {
    return this.http.post<ScenarioResult>(`${this.base}/scenarios/predict`, deepMerge(request, (overrides ?? {}) as Record<string, unknown>));
  }

  renderStatus(key: string): Observable<RenderStatus> {
    return this.http.get<RenderStatus>(`${this.base}/scenarios/renders/${encodeURIComponent(key)}`);
  }

  acknowledge(alertId: string, user: string, note: string | null): Observable<AlertRecord> {
    return this.http.post<AlertRecord>(`${this.base}/alerts/${encodeURIComponent(alertId)}/acknowledge`, { user, note });
  }

  // ---------------------------------------------------------------- road ahead

  routes(): Observable<RouteSummary[]> {
    return this.http.get<RouteSummary[]>(`${this.base}/routes`);
  }

  route(id: string, step = 200): Observable<RouteDetail> {
    return this.http.get<RouteDetail>(`${this.base}/routes/${encodeURIComponent(id)}`, { params: new HttpParams().set('step', step) });
  }

  routeConditions(): Observable<Record<string, RouteConditions>> {
    return this.http.get<Record<string, RouteConditions>>(`${this.base}/routes/conditions`);
  }

  setRouteConditions(id: string, c: RouteConditions): Observable<RouteConditions> {
    return this.http.put<RouteConditions>(`${this.base}/routes/${encodeURIComponent(id)}/conditions`, c);
  }

  fleetRoadAhead(): Observable<RoadAheadBrief[]> {
    return this.http.get<RoadAheadBrief[]>(`${this.base}/fleet/road-ahead`);
  }

  roadAhead(vehicleId: string, fresh = false): Observable<RoadAheadResult> {
    return this.http.get<RoadAheadResult>(`${this.base}/vehicles/${encodeURIComponent(vehicleId)}/road-ahead`, {
      params: new HttpParams().set('fresh', fresh),
    });
  }

  roadAheadWhatIf(vehicleId: string, overrides: Record<string, unknown>): Observable<RoadAheadResult> {
    return this.http.post<RoadAheadResult>(`${this.base}/vehicles/${encodeURIComponent(vehicleId)}/road-ahead`, overrides);
  }

  assessTrip(req: PreTripRequest): Observable<PreTripResult> {
    return this.http.post<PreTripResult>(`${this.base}/trips/assess`, req);
  }

  trips(): Observable<TripPlan[]> {
    return this.http.get<TripPlan[]>(`${this.base}/trips`);
  }

  // ---------------------------------------------------------------- cases & evidence

  cases(vehicleId?: string): Observable<CaseSummary[]> {
    let params = new HttpParams().set('limit', 500);
    if (vehicleId) params = params.set('vehicleId', vehicleId);
    return this.http.get<CaseSummary[]>(`${this.base}/cases`, { params });
  }

  caseDetail(caseId: string): Observable<CaseDetail> {
    return this.http.get<CaseDetail>(`${this.base}/cases/${encodeURIComponent(caseId)}`);
  }

  acknowledgeCase(caseId: string, user: string, note: string | null): Observable<EvidenceRecord> {
    return this.http.post<EvidenceRecord>(`${this.base}/cases/${encodeURIComponent(caseId)}/acknowledge`, { user, note });
  }

  caseAction(caseId: string, req: CaseActionRequest): Observable<{ action: EvidenceRecord; residual?: EvidenceRecord; assessment?: RoadAheadResult }> {
    return this.http.post<{ action: EvidenceRecord; residual?: EvidenceRecord; assessment?: RoadAheadResult }>(
      `${this.base}/cases/${encodeURIComponent(caseId)}/actions`,
      req,
    );
  }

  casePacketUrl(caseId: string): string {
    return `${this.base}/cases/${encodeURIComponent(caseId)}/packet`;
  }

  recordOutcome(req: OutcomeRequest): Observable<{ matchedPredictions: number; caseId: string | null }> {
    return this.http.post<{ matchedPredictions: number; caseId: string | null }>(`${this.base}/outcomes`, req);
  }

  verifyEvidence(): Observable<VerifyResult> {
    return this.http.get<VerifyResult>(`${this.base}/evidence/verify`);
  }

  calibration(): Observable<CalibrationReport> {
    return this.http.get<CalibrationReport>(`${this.base}/calibration`);
  }

  integrations(): Observable<IntegrationsReport> {
    return this.http.get<IntegrationsReport>(`${this.base}/integrations`);
  }
}

/** Objects merge recursively; anything else in `b` replaces `a`. */
export function deepMerge(a: Record<string, unknown>, b: Record<string, unknown>): Record<string, unknown> {
  const out: Record<string, unknown> = { ...a };
  for (const [k, v] of Object.entries(b)) {
    const cur = out[k];
    out[k] =
      v && typeof v === 'object' && !Array.isArray(v) && cur && typeof cur === 'object' && !Array.isArray(cur)
        ? deepMerge(cur as Record<string, unknown>, v as Record<string, unknown>)
        : v;
  }
  return out;
}
