import { DatePipe, DecimalPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, inject, input, signal } from '@angular/core';
import { rxResource, takeUntilDestroyed } from '@angular/core/rxjs-interop';
import { catchError, filter, of } from 'rxjs';
import { RouterLink } from '@angular/router';
import { ButtonModule } from 'primeng/button';
import { ChartModule } from 'primeng/chart';
import { DialogModule } from 'primeng/dialog';
import { MessageModule } from 'primeng/message';
import { SkeletonModule } from 'primeng/skeleton';
import { TagModule } from 'primeng/tag';
import { TimelineModule } from 'primeng/timeline';

import { ApiService } from '../../core/api.service';
import { BAND_COLOR, EVENT_META, EventMeta, eventMagnitude, featureValue, mph } from '../../core/format';
import { Hazard, ScenarioResult, StoredFrame } from '../../core/models';
import { FleetHubService } from '../../core/fleet-hub.service';
import { HazardCard } from '../../shared/hazard-card';
import { ScenarioTarget } from '../../state/scenario.store';
import { DriversList } from '../../shared/drivers-list';
import { FleetMap } from '../../shared/fleet-map';
import { FrameViewer } from '../../shared/frame-viewer';
import { ScenarioPanel } from '../../shared/scenario-panel';
import { ScorePlate } from '../../shared/score-plate';
import { AlertsStore } from '../../state/alerts.store';
import { VehicleDetailStore } from '../../state/vehicle-detail.store';

@Component({
  selector: 'tv-vehicle-detail',
  changeDetection: ChangeDetectionStrategy.OnPush,
  providers: [VehicleDetailStore],
  imports: [
    DatePipe,
    DecimalPipe,
    RouterLink,
    ButtonModule,
    ChartModule,
    DialogModule,
    MessageModule,
    SkeletonModule,
    TagModule,
    TimelineModule,
    DriversList,
    FleetMap,
    FrameViewer,
    ScenarioPanel,
    ScorePlate,
    HazardCard,
  ],
  templateUrl: './vehicle-detail.html',
  styleUrl: './vehicle-detail.scss',
})
export class VehicleDetail {
  /** Bound from the :vehicleId route parameter. */
  readonly vehicleId = input.required<string>();

  protected readonly store = inject(VehicleDetailStore);
  protected readonly alerts = inject(AlertsStore);
  protected readonly api = inject(ApiService);

  /** Indexed from untyped timeline template variables, hence the string key. */
  protected readonly meta: Record<string, EventMeta> = EVENT_META;
  protected readonly magnitude = eventMagnitude;
  protected readonly mph = mph;
  protected readonly selectedFrame = signal<StoredFrame | null>(null);
  protected readonly scenarioTarget = computed(() => ({ vehicleId: this.vehicleId() }));
  /** ?case=... from a road-ahead notification. */
  readonly case = input<string | undefined>(undefined);

  private readonly hub = inject(FleetHubService);
  private readonly roadTick = signal(0);
  /** Road ahead when the truck is on a modeled mountain route (null otherwise). */
  protected readonly roadAhead = rxResource({
    params: () => ({ v: this.vehicleId(), t: this.roadTick() }),
    stream: ({ params }) => this.api.roadAhead(params.v).pipe(catchError(() => of(null))),
  });
  protected readonly roadScene = signal<{ title: string; target: ScenarioTarget } | null>(null);
  protected readonly cases = rxResource({
    params: () => ({ v: this.vehicleId(), t: this.roadTick() }),
    stream: ({ params }) => this.api.cases(params.v).pipe(catchError(() => of([]))),
  });
  protected readonly activeCase = computed(() => this.case() ?? this.cases.value()?.find((c) => c.status !== 'closed')?.caseId ?? null);

  private subscribeRoadAhead(): void {
    this.hub.roadAheadUpdated$
      .pipe(filter((b) => b.vehicleId === this.vehicleId()), takeUntilDestroyed())
      .subscribe(() => this.roadTick.update((t) => t + 1));
    this.hub.caseUpdated$
      .pipe(filter((c) => !c.vehicleId || c.vehicleId === this.vehicleId()), takeUntilDestroyed())
      .subscribe(() => this.roadTick.update((t) => t + 1));
  }

  protected showRoad3d(h: Hazard): void {
    this.roadScene.set({ title: `${h.segment.name}`, target: { corridorId: h.scene.sceneId, baseRequest: h.predictRequest } });
  }
  protected readonly prediction = signal<{ lat: number; lon: number; label: string; path: { lat: number; lon: number }[] } | null>(null);

  protected onPredicted(r: ScenarioResult): void {
    this.prediction.set(
      r.mostLikely.type === 'none' || r.mostLikely.likelihood < 0.02
        ? null
        : { lat: r.mostLikely.location.lat, lon: r.mostLikely.location.lon, label: r.mostLikely.label, path: r.path },
    );
  }

  protected readonly openAlerts = computed(() =>
    this.alerts.entities().filter((a) => a.status === 'Open' && a.alert.vehicleId === this.vehicleId()),
  );

  protected readonly facts = computed(() => {
    const f = this.store.assessment()?.features;
    if (!f) return [];
    return [
      { label: 'Distance driven', value: `${(f.distanceKm * 0.621371).toFixed(0)} mi` },
      { label: 'Time moving', value: `${f.movingHours.toFixed(1)} h` },
      { label: 'Driving without a break', value: featureValue('continuous_driving_hours', f.continuousDrivingHours) },
      { label: 'Dashcam coverage', value: `${(f.visionCoverageFraction * 100).toFixed(0)}%` },
    ];
  });

  protected readonly chartData = computed(() => {
    const h = this.store.history();
    const style = getComputedStyle(document.documentElement);
    const text = style.getPropertyValue('--tv-text').trim() || '#1b2026';
    return {
      labels: h.map((p) => new Date(p.at).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })),
      datasets: [
        {
          label: 'Risk score',
          data: h.map((p) => (p.insufficientData ? null : p.score)),
          borderColor: text,
          borderWidth: 2,
          pointRadius: 3,
          pointBackgroundColor: h.map((p) => BAND_COLOR[p.band]),
          pointBorderColor: h.map((p) => BAND_COLOR[p.band]),
          tension: 0.25,
          spanGaps: true,
        },
      ],
    };
  });

  protected readonly chartOptions = computed(() => {
    const style = getComputedStyle(document.documentElement);
    const muted = style.getPropertyValue('--tv-muted').trim() || '#7c8794';
    const line = style.getPropertyValue('--tv-line').trim() || '#cdd3da';
    return {
      maintainAspectRatio: false,
      animation: false as const,
      plugins: { legend: { display: false } },
      scales: {
        y: {
          min: 0,
          max: 100,
          ticks: { stepSize: 25, color: muted },
          grid: { color: line },
          title: { display: true, text: 'Score', color: muted },
        },
        x: { ticks: { color: muted, maxTicksLimit: 8 }, grid: { display: false } },
      },
    };
  });

  constructor() {
    // rxMethod accepts a signal: reloads whenever the route's vehicleId changes.
    this.store.load(this.vehicleId);
    this.subscribeRoadAhead();
  }

  protected openFrame(f: StoredFrame): void {
    this.selectedFrame.set(f);
  }
}
