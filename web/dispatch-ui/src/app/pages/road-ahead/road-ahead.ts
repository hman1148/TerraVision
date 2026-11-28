import { DecimalPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, effect, inject, signal, untracked } from '@angular/core';
import { rxResource, takeUntilDestroyed } from '@angular/core/rxjs-interop';
import { FormsModule } from '@angular/forms';
import { ActivatedRoute, Router, RouterLink } from '@angular/router';
import { MessageService } from 'primeng/api';
import { ButtonModule } from 'primeng/button';
import { InputNumberModule } from 'primeng/inputnumber';
import { MessageModule } from 'primeng/message';
import { SelectModule } from 'primeng/select';
import { SelectButtonModule } from 'primeng/selectbutton';
import { SkeletonModule } from 'primeng/skeleton';
import { TagModule } from 'primeng/tag';
import { of } from 'rxjs';

import { ApiService } from '../../core/api.service';
import { FleetHubService } from '../../core/fleet-hub.service';
import { CARGO_LABEL, MECHANISM_LABEL, SURFACES, likelihoodColor, mph, usd } from '../../core/format';
import { Hazard, RoadAheadBrief, RouteConditions } from '../../core/models';
import { HazardCard } from '../../shared/hazard-card';
import { ProfileMarker, RouteProfile } from '../../shared/route-profile';
import { ScenarioPanel } from '../../shared/scenario-panel';
import { ScenarioTarget } from '../../state/scenario.store';

/**
 * Road ahead on the mountain corridors: for every truck on a modeled route, the stretch it is about
 * to drive scored segment by segment, with what to tell the driver and what it would cost.
 */
@Component({
  selector: 'tv-road-ahead',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [
    DecimalPipe,
    FormsModule,
    RouterLink,
    ButtonModule,
    InputNumberModule,
    MessageModule,
    SelectModule,
    SelectButtonModule,
    SkeletonModule,
    TagModule,
    HazardCard,
    RouteProfile,
    ScenarioPanel,
  ],
  template: `
    <section class="page">
      <header class="head">
        <div>
          <h1>Road ahead</h1>
          <p class="muted">
            Grades, curves and weather on the mountain corridors, scored for each truck before it gets there.
            Brake heat carries from one segment to the next, so a long descent counts against the curve at the bottom.
          </p>
        </div>
        <a class="link-btn" routerLink="/trips" [queryParams]="{ route: routeId() }"><i class="pi pi-map-marker" aria-hidden="true"></i> Plan a trip</a>
      </header>

      @if (routes.error()) {
        <p-message severity="warn">The scenario engine isn't reachable, so routes can't be loaded. Start tv-scenario-server and set Terravision:Scenario:Endpoint.</p-message>
      } @else if (!routes.value()) {
        <p-skeleton height="24rem" />
      } @else {
        <p-selectbutton
          [options]="routeOptions()"
          optionLabel="label"
          optionValue="value"
          [ngModel]="routeId()"
          (ngModelChange)="selectRoute($event)"
          [allowEmpty]="false"
          ariaLabelledBy="routes"
          styleClass="routes"
        />

        @if (route.value(); as r) {
          <div class="grid">
            <aside class="panel trucks" aria-label="Trucks on this route">
              <h2>On this route</h2>
              @for (b of trucksHere(); track b.vehicleId) {
                <button type="button" class="truck" [class.active]="b.vehicleId === vehicleId()" (click)="selectTruck(b.vehicleId)"
                        [attr.aria-current]="b.vehicleId === vehicleId() ? 'true' : null">
                  <span class="dot" [style.background]="color(b.top?.likelihood)" aria-hidden="true"></span>
                  <span class="id">{{ b.vehicleId }}</span>
                  <span class="muted num pos">{{ b.fromPosition }} &middot; {{ speed(b.speedMps) }} mph &middot; {{ cargo[b.cargo] ?? b.cargo }}</span>
                  @if (b.top; as t) {
                    <span class="risk num" [style.color]="color(t.likelihood)">{{ t.likelihood * 100 | number: '1.0-0' }}% {{ mech[t.mechanism] }}</span>
                    <span class="muted small">{{ t.segment }}, in {{ t.distanceAheadMi | number: '1.1-1' }} mi</span>
                  } @else {
                    <span class="muted small">Nothing above threshold in the next 30 mi</span>
                  }
                </button>
              } @empty {
                <p class="muted empty">No tracked trucks on this route right now. Plan a trip to see the road ahead before departure.</p>
              }
            </aside>

            <div class="main">
              <section class="panel profile">
                <div class="profile-head">
                  <div>
                    <h2>{{ r.name }}</h2>
                    <p class="muted">{{ r.summary }}</p>
                  </div>
                  @if (live.value(); as l) {
                    <dl class="kpis num">
                      <div><dt>Near miss or worse, next {{ windowMi() | number: '1.0-0' }} mi</dt><dd [style.color]="color(l.crashLikelihood)">{{ l.crashLikelihood * 100 | number: '1.0-0' }}%</dd></div>
                      @if (l.brakeTempNowC != null) {
                        <div><dt>Brakes now (est.)</dt><dd [style.color]="l.brakeTempNowC >= 300 ? 'var(--tv-critical)' : null">{{ l.brakeTempNowC | number: '1.0-0' }}&deg;C</dd></div>
                      }
                      <div><dt>Expected exposure</dt><dd>{{ money(l.expectedCarrierExposureUsd) }}</dd></div>
                    </dl>
                  }
                </div>
                <tv-route-profile [route]="r" [segments]="live.value()?.segments ?? []" [markers]="markers()" [snowLineFt]="conditions().snowLineFt" />
              </section>

              <form class="panel conditions" (ngSubmit)="saveConditions()" aria-label="Road conditions on this route">
                <h2>Conditions</h2>
                <div class="field">
                  <label for="surf">Surface</label>
                  <p-select inputId="surf" [options]="surfaces" optionLabel="label" optionValue="value" name="surface"
                            [ngModel]="conditions().surface" (ngModelChange)="patchConditions({ surface: $event })" appendTo="body" />
                </div>
                <div class="field">
                  <label for="snowline">Snow line</label>
                  <p-inputnumber inputId="snowline" name="snowline" suffix=" ft" [min]="0" [max]="15000" [step]="250" [showButtons]="true"
                                 [ngModel]="conditions().snowLineFt" (ngModelChange)="patchConditions({ snowLineFt: $event })" placeholder="None" />
                </div>
                <div class="field">
                  <label for="above">Above it</label>
                  <p-select inputId="above" [options]="surfaces" optionLabel="label" optionValue="value" name="above"
                            [ngModel]="conditions().aboveSnowLine" (ngModelChange)="patchConditions({ aboveSnowLine: $event })" appendTo="body" />
                </div>
                <p-button type="submit" label="Update conditions" icon="pi pi-check" [loading]="saving()" />
                @if (savedConditions()?.updatedAt; as at) {
                  <p class="muted small">Last set by {{ savedConditions()?.source }} at {{ time(at) }}</p>
                }
              </form>

              @if (vehicleId()) {
                @if (live.error()) {
                  <p-message severity="warn">{{ vehicleId() }} isn't on a modeled route right now.</p-message>
                } @else if (live.value(); as l) {
                  @for (c of l.compliance; track $index) {
                    <p-message [severity]="c.code === 'hazmat_tunnel' ? 'error' : 'warn'" styleClass="compliance">{{ c.message }}</p-message>
                  }
                  <div class="hazards">
                    @for (h of l.hazards; track h.segment.index) {
                      <tv-hazard-card [hazard]="h" (view3d)="show3d(h)" />
                    } @empty {
                      <div class="panel calm">
                        <i class="pi pi-check-circle" aria-hidden="true"></i>
                        <p>No segment in the next {{ windowMi() | number: '1.0-0' }} miles comes close to a physical limit at {{ speed(l.input.driver.speedMps) }} mph.</p>
                      </div>
                    }
                  </div>
                  @if (scene(); as s) {
                    <section class="panel scene" aria-label="3D view of the hazard">
                      <header class="scene-head">
                        <h2>{{ s.title }}</h2>
                        <p-button icon="pi pi-times" [text]="true" [rounded]="true" severity="secondary" ariaLabel="Close 3D view" (onClick)="scene.set(null)" />
                      </header>
                      <tv-scenario-panel [target]="s.target" />
                    </section>
                  }
                  <p class="muted notes">{{ l.notes.join(' ') }}</p>
                } @else {
                  <p-skeleton height="12rem" />
                }
              }

              <details class="sources muted">
                <summary>Where the route profile comes from</summary>
                <ul>
                  @for (s of r.sources; track $index) {
                    <li>{{ s }}</li>
                  }
                </ul>
              </details>
            </div>
          </div>
        } @else {
          <p-skeleton height="24rem" />
        }
      }
    </section>
  `,
  styles: `
    .head {
      display: flex;
      justify-content: space-between;
      gap: 1rem;
      align-items: flex-start;
      margin-bottom: 1rem;
    }
    h1 {
      font-size: var(--tv-step-3);
    }
    .head p {
      margin: 0.5rem 0 0;
      max-width: 72ch;
    }
    :host ::ng-deep .routes {
      margin-bottom: 1rem;
      flex-wrap: wrap;
    }
    .grid {
      display: grid;
      grid-template-columns: 18rem minmax(0, 1fr);
      gap: 1rem;
      align-items: start;
    }
    h2 {
      font-size: var(--tv-step-1);
    }
    .trucks {
      padding: 0.9rem;
      display: grid;
      gap: 0.5rem;
    }
    .truck {
      all: unset;
      box-sizing: border-box;
      display: grid;
      grid-template-columns: auto 1fr;
      column-gap: 0.5rem;
      row-gap: 0.1rem;
      padding: 0.65rem 0.75rem;
      border-radius: 6px;
      border: 1px solid var(--tv-line);
      cursor: pointer;
    }
    .truck:hover {
      border-color: var(--p-primary-300);
    }
    .truck.active {
      border-color: var(--p-primary-color);
      box-shadow: inset 3px 0 0 var(--p-primary-color);
    }
    .truck:focus-visible {
      outline: 2px solid var(--p-primary-color);
    }
    .truck .dot {
      width: 10px;
      height: 10px;
      border-radius: 50%;
      margin-top: 0.35rem;
      grid-row: span 4;
    }
    .id {
      font-weight: 700;
    }
    .pos,
    .small {
      font-size: var(--tv-step--1);
    }
    .risk {
      font-weight: 700;
    }
    .empty {
      margin: 0;
    }
    .main {
      display: grid;
      gap: 1rem;
      min-width: 0;
    }
    .profile {
      padding: 1rem 1.1rem 0.8rem;
    }
    .profile-head {
      display: flex;
      justify-content: space-between;
      gap: 1rem;
      margin-bottom: 0.5rem;
    }
    .profile-head p {
      margin: 0.25rem 0 0;
      max-width: 70ch;
    }
    .kpis {
      display: flex;
      gap: 1.5rem;
      margin: 0;
      text-align: right;
    }
    .kpis dt {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
    }
    .kpis dd {
      margin: 0;
      font-size: var(--tv-step-2);
      font-weight: 700;
    }
    .conditions {
      padding: 0.8rem 1rem;
      display: flex;
      flex-wrap: wrap;
      gap: 0.75rem 1rem;
      align-items: flex-end;
    }
    .conditions h2 {
      width: 100%;
    }
    .field {
      display: grid;
      gap: 0.25rem;
    }
    .field label {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
    }
    .conditions .small {
      margin: 0;
      width: 100%;
    }
    .hazards {
      display: grid;
      gap: 0.75rem;
    }
    .calm {
      padding: 1rem;
      display: flex;
      gap: 0.75rem;
      align-items: center;
    }
    .calm i {
      color: #2f9e6e;
      font-size: 1.3rem;
    }
    .calm p {
      margin: 0;
    }
    .scene {
      padding: 1rem;
    }
    .scene-head {
      display: flex;
      justify-content: space-between;
      align-items: center;
      margin-bottom: 0.5rem;
    }
    .notes {
      font-size: var(--tv-step--1);
      margin: 0;
    }
    .sources summary {
      cursor: pointer;
    }
    .sources ul {
      font-size: var(--tv-step--1);
    }
    :host ::ng-deep .compliance {
      margin: 0;
    }
    @media (max-width: 900px) {
      .grid {
        grid-template-columns: 1fr;
      }
      .head,
      .profile-head {
        flex-direction: column;
      }
      .kpis {
        text-align: left;
      }
    }
  `,
})
export class RoadAhead {
  private readonly api = inject(ApiService);
  private readonly hub = inject(FleetHubService);
  private readonly toast = inject(MessageService);
  private readonly router = inject(Router);
  private readonly activated = inject(ActivatedRoute);

  readonly cargo = CARGO_LABEL;
  readonly mech = MECHANISM_LABEL;
  readonly surfaces = SURFACES;
  readonly money = usd;
  readonly color = likelihoodColor;
  readonly speed = (mps: number | null | undefined) => Math.round(mph(mps) ?? 0);
  readonly time = (iso: string) => new Date(iso).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });

  readonly routeId = signal<string | null>(this.activated.snapshot.queryParamMap.get('route'));
  readonly vehicleId = signal<string | null>(this.activated.snapshot.queryParamMap.get('vehicle'));
  readonly briefs = signal<Record<string, RoadAheadBrief>>({});
  readonly scene = signal<{ title: string; target: ScenarioTarget } | null>(null);
  readonly saving = signal(false);
  readonly draft = signal<Partial<RouteConditions>>({});
  readonly windowMi = signal(30);

  readonly routes = rxResource({ stream: () => this.api.routes() });
  readonly routeOptions = computed(() => (this.routes.value() ?? []).map((r) => ({ label: `${r.highway} ${r.direction}: ${shortName(r.name)}`, value: r.id })));
  readonly route = rxResource({
    params: () => this.routeId(),
    stream: ({ params }) => (params ? this.api.route(params, 200) : of(null)),
  });
  readonly allConditions = rxResource({ stream: () => this.api.routeConditions() });
  readonly savedConditions = computed(() => (this.routeId() ? this.allConditions.value()?.[this.routeId()!] : undefined) ?? null);
  readonly conditions = computed<RouteConditions>(() => ({
    surface: 'dry',
    snowLineFt: null,
    aboveSnowLine: 'snow',
    night: false,
    ...(this.savedConditions() ?? {}),
    ...this.draft(),
  }));
  readonly live = rxResource({
    params: () => ({ v: this.vehicleId(), tick: this.vehicleId() ? this.briefs()[this.vehicleId()!]?.fromPosition : null }),
    stream: ({ params }) => (params.v ? this.api.roadAhead(params.v) : of(null)),
  });

  readonly trucksHere = computed(() =>
    Object.values(this.briefs())
      .filter((b) => b.routeId === this.routeId())
      .sort((a, b) => (b.top?.likelihood ?? 0) - (a.top?.likelihood ?? 0)),
  );
  readonly markers = computed<ProfileMarker[]>(() => [
    ...this.trucksHere().map((b) => ({ stationM: b.stationM, label: b.vehicleId, tone: 'truck' as const })),
    ...(this.live.value()?.hazards ?? []).map((h) => ({ stationM: h.segment.top.stationM, label: this.mech[h.mechanism], tone: 'hazard' as const })),
  ]);

  constructor() {
    this.api.fleetRoadAhead().subscribe((list) => this.briefs.set(Object.fromEntries(list.map((b) => [b.vehicleId, b]))));
    this.hub.roadAheadUpdated$.pipe(takeUntilDestroyed()).subscribe((b) => this.briefs.update((m) => ({ ...m, [b.vehicleId]: b })));

    // Default route: the one with the riskiest truck, else the first.
    effect(() => {
      const routes = this.routes.value();
      if (!routes?.length || untracked(this.routeId)) return;
      const riskiest = Object.values(this.briefs()).sort((a, b) => (b.top?.likelihood ?? 0) - (a.top?.likelihood ?? 0))[0];
      untracked(() => this.selectRoute(riskiest?.routeId ?? routes[0].id));
    });
    // Default truck: the riskiest on the selected route.
    effect(() => {
      const here = this.trucksHere();
      const v = untracked(this.vehicleId);
      if (here.length && (!v || !here.some((b) => b.vehicleId === v))) untracked(() => this.selectTruck(here[0].vehicleId));
    });
  }

  selectRoute(id: string) {
    this.routeId.set(id);
    this.draft.set({});
    this.scene.set(null);
    this.syncUrl();
  }

  selectTruck(id: string) {
    this.vehicleId.set(id);
    this.scene.set(null);
    this.syncUrl();
  }

  patchConditions(p: Partial<RouteConditions>) {
    this.draft.update((d) => ({ ...d, ...p }));
  }

  saveConditions() {
    const id = this.routeId();
    if (!id) return;
    this.saving.set(true);
    this.api.setRouteConditions(id, { ...this.conditions(), source: 'dispatcher' }).subscribe({
      next: () => {
        this.saving.set(false);
        this.draft.set({});
        this.allConditions.reload();
        this.toast.add({ severity: 'success', summary: 'Conditions updated', detail: 'The next monitoring pass uses them.', life: 3000 });
        if (this.vehicleId()) this.api.roadAhead(this.vehicleId()!, true).subscribe(() => this.live.reload());
      },
      error: () => {
        this.saving.set(false);
        this.toast.add({ severity: 'error', summary: 'Conditions not saved', detail: 'The API rejected the update.', life: 4000 });
      },
    });
  }

  show3d(h: Hazard) {
    this.scene.set({ title: `${this.mech[h.mechanism]}: ${h.segment.name}`, target: { corridorId: h.scene.sceneId, baseRequest: h.predictRequest } });
  }

  private syncUrl() {
    this.router.navigate([], { queryParams: { route: this.routeId(), vehicle: this.vehicleId() }, replaceUrl: true });
  }
}

function shortName(n: string): string {
  const i = n.indexOf(':');
  return i >= 0 ? n.slice(i + 1).trim() : n;
}
