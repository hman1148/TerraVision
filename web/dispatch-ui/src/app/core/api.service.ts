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

  renderStatus(key: string): Observable<RenderStatus> {
    return this.http.get<RenderStatus>(`${this.base}/scenarios/renders/${encodeURIComponent(key)}`);
  }

  acknowledge(alertId: string, user: string, note: string | null): Observable<AlertRecord> {
    return this.http.post<AlertRecord>(`${this.base}/alerts/${encodeURIComponent(alertId)}/acknowledge`, { user, note });
  }
}
