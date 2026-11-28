import { Injectable, signal } from '@angular/core';
import { HubConnection, HubConnectionBuilder, HubConnectionState, LogLevel } from '@microsoft/signalr';
import { Observable, Subject } from 'rxjs';

import { AlertRecord, DispatchNotification, FleetVehicleSummary, RoadAheadBrief, SafetyEvent, StoredFrame } from './models';

export type HubStatus = 'connecting' | 'live' | 'reconnecting' | 'offline';

/**
 * One SignalR connection to /hubs/fleet for the whole app. Stores subscribe to the typed streams
 * below; the connection reconnects automatically and `status` drives the "Live" indicator.
 */
@Injectable({ providedIn: 'root' })
export class FleetHubService {
  readonly status = signal<HubStatus>('connecting');

  private readonly assessments = new Subject<FleetVehicleSummary>();
  private readonly events = new Subject<SafetyEvent[]>();
  private readonly alertRaised = new Subject<AlertRecord>();
  private readonly alertUpdated = new Subject<AlertRecord>();
  private readonly frames = new Subject<StoredFrame>();
  private readonly reconnected = new Subject<void>();
  private readonly notifications = new Subject<DispatchNotification>();
  private readonly notificationsRead = new Subject<string[]>();
  private readonly roadAhead = new Subject<RoadAheadBrief>();
  private readonly caseUpdated = new Subject<{ caseId: string; vehicleId?: string }>();

  readonly assessmentUpdated$: Observable<FleetVehicleSummary> = this.assessments.asObservable();
  readonly eventsDetected$: Observable<SafetyEvent[]> = this.events.asObservable();
  readonly alertRaised$: Observable<AlertRecord> = this.alertRaised.asObservable();
  readonly alertUpdated$: Observable<AlertRecord> = this.alertUpdated.asObservable();
  readonly frameAnalyzed$: Observable<StoredFrame> = this.frames.asObservable();
  readonly notificationReceived$: Observable<DispatchNotification> = this.notifications.asObservable();
  /** Ids marked read elsewhere (another dispatcher); an empty array means "all". */
  readonly notificationsRead$: Observable<string[]> = this.notificationsRead.asObservable();
  /** Road-ahead summary for a truck on a mountain route, after each monitoring pass. */
  readonly roadAheadUpdated$: Observable<RoadAheadBrief> = this.roadAhead.asObservable();
  /** A case changed (new warning, acknowledgement, action, outcome). */
  readonly caseUpdated$: Observable<{ caseId: string; vehicleId?: string }> = this.caseUpdated.asObservable();
  /** Fires after a reconnect so stores can reload anything missed while offline. */
  readonly reconnected$: Observable<void> = this.reconnected.asObservable();

  private readonly connection: HubConnection;

  constructor() {
    this.connection = new HubConnectionBuilder()
      .withUrl('/hubs/fleet')
      .withAutomaticReconnect([0, 2000, 5000, 10000, 30000])
      .configureLogging(LogLevel.Warning)
      .build();

    this.connection.on('assessmentUpdated', (s: FleetVehicleSummary) => this.assessments.next(s));
    this.connection.on('eventsDetected', (e: SafetyEvent[]) => this.events.next(e));
    this.connection.on('alertRaised', (a: AlertRecord) => this.alertRaised.next(a));
    this.connection.on('alertUpdated', (a: AlertRecord) => this.alertUpdated.next(a));
    this.connection.on('frameAnalyzed', (f: StoredFrame) => this.frames.next(f));
    this.connection.on('notificationReceived', (n: DispatchNotification) => this.notifications.next(n));
    this.connection.on('notificationsRead', (ids: string[]) => this.notificationsRead.next(ids));
    this.connection.on('roadAheadUpdated', (b: RoadAheadBrief) => this.roadAhead.next(b));
    this.connection.on('caseUpdated', (c: { caseId: string; vehicleId?: string }) => this.caseUpdated.next(c));

    this.connection.onreconnecting(() => this.status.set('reconnecting'));
    this.connection.onreconnected(() => {
      this.status.set('live');
      this.reconnected.next();
    });
    this.connection.onclose(() => {
      this.status.set('offline');
      setTimeout(() => this.start(), 10000);
    });
    this.start();
  }

  private async start(): Promise<void> {
    if (this.connection.state !== HubConnectionState.Disconnected) return;
    this.status.set('connecting');
    try {
      await this.connection.start();
      this.status.set('live');
    } catch {
      this.status.set('offline');
      setTimeout(() => this.start(), 5000);
    }
  }
}
