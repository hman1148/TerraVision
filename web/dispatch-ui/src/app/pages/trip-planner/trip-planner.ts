import { DecimalPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, inject, signal } from '@angular/core';
import { rxResource } from '@angular/core/rxjs-interop';
import { FormsModule } from '@angular/forms';
import { ActivatedRoute, RouterLink } from '@angular/router';
import { ButtonModule } from 'primeng/button';
import { InputNumberModule } from 'primeng/inputnumber';
import { InputTextModule } from 'primeng/inputtext';
import { MessageModule } from 'primeng/message';
import { SelectModule } from 'primeng/select';
import { SliderModule } from 'primeng/slider';
import { TagModule } from 'primeng/tag';
import { ToggleSwitchModule } from 'primeng/toggleswitch';
import { of } from 'rxjs';

import { ApiService } from '../../core/api.service';
import { CALIBRATION_LABEL, CARGO_LABEL, MECHANISM_LABEL, SURFACES, likelihoodColor, usd } from '../../core/format';
import { CargoKind, Hazard, PreTripRequest, PreTripResult, RoadAheadResult, Surface } from '../../core/models';
import { HazardCard } from '../../shared/hazard-card';
import { RouteProfile } from '../../shared/route-profile';
import { ScenarioPanel } from '../../shared/scenario-panel';
import { ScenarioTarget } from '../../state/scenario.store';

/**
 * Pre-trip: before the truck leaves, score the whole route for this load, speed and weather. The
 * assessment opens an evidence case, so the plan and any change to it are on record.
 */
@Component({
  selector: 'tv-trip-planner',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [
    DecimalPipe,
    FormsModule,
    RouterLink,
    ButtonModule,
    InputNumberModule,
    InputTextModule,
    MessageModule,
    SelectModule,
    SliderModule,
    TagModule,
    ToggleSwitchModule,
    HazardCard,
    RouteProfile,
    ScenarioPanel,
  ],
  template: `
    <section class="page">
      <header class="head">
        <h1>Plan a trip</h1>
        <p class="muted">
          Score the whole route before departure. Hazmat loads are checked against tunnel rules and the mandated
          detour is assessed alongside, so you can compare them.
        </p>
      </header>

      <div class="layout">
        <form class="panel form" (ngSubmit)="assess()" aria-label="Trip">
          <div class="field">
            <label for="veh">Truck</label>
            <input pInputText id="veh" name="veh" [(ngModel)]="vehicleId" required autocomplete="off" />
          </div>
          <div class="field">
            <label for="route">Route</label>
            <p-select inputId="route" name="route" [options]="routeOptions()" optionLabel="label" optionValue="value" [(ngModel)]="routeId" appendTo="body" />
          </div>
          <div class="row">
            <div class="field">
              <label for="cargo">Load</label>
              <p-select inputId="cargo" name="cargo" [options]="cargos" optionLabel="label" optionValue="value" [(ngModel)]="cargo" appendTo="body" />
            </div>
            <div class="field">
              <label for="value">Cargo value</label>
              <p-inputnumber inputId="value" name="value" [(ngModel)]="cargoValue" mode="currency" currency="USD" [maxFractionDigits]="0" [min]="0" [disabled]="cargo === 'empty'" />
            </div>
          </div>
          <div class="field">
            <label for="load">Loaded to <strong class="num">{{ loadPct }}%</strong> of legal gross</label>
            <p-slider inputId="load" name="load" [(ngModel)]="loadPct" [min]="0" [max]="100" [step]="5" [disabled]="cargo === 'empty'" />
          </div>
          <div class="row">
            <div class="field">
              <label for="speed">Planned speed</label>
              <p-inputnumber inputId="speed" name="speed" [(ngModel)]="speedMph" suffix=" mph" [min]="20" [max]="75" [showButtons]="true" />
            </div>
            <div class="field">
              <label for="frommp">Start at milepost</label>
              <p-inputnumber inputId="frommp" name="frommp" [(ngModel)]="fromMilepost" [minFractionDigits]="0" [maxFractionDigits]="1" placeholder="Route start" />
            </div>
          </div>
          <label class="toggle">
            <p-toggleswitch name="eb" [(ngModel)]="engineBrake" />
            <span>Driver uses the engine brake on descents</span>
          </label>
          <div class="row">
            <div class="field">
              <label for="driver">Driver</label>
              <input pInputText id="driver" name="driver" [(ngModel)]="driver" autocomplete="off" />
            </div>
            <div class="field">
              <label for="depart">Departs</label>
              <input pInputText id="depart" name="depart" type="datetime-local" [(ngModel)]="departAt" />
            </div>
          </div>
          <fieldset>
            <legend>Weather on the route</legend>
            <div class="row three">
              <div class="field">
                <label for="surf">Surface</label>
                <p-select inputId="surf" name="surf" [options]="surfaces" optionLabel="label" optionValue="value" [(ngModel)]="surface" appendTo="body" />
              </div>
              <div class="field">
                <label for="sl">Snow line</label>
                <p-inputnumber inputId="sl" name="sl" [(ngModel)]="snowLineFt" suffix=" ft" [min]="0" [max]="15000" [step]="250" placeholder="None" />
              </div>
              <div class="field">
                <label for="above">Above it</label>
                <p-select inputId="above" name="above" [options]="surfaces" optionLabel="label" optionValue="value" [(ngModel)]="aboveSnowLine" appendTo="body" />
              </div>
            </div>
          </fieldset>
          <p-button type="submit" label="Assess route" icon="pi pi-search" [loading]="busy()" [disabled]="!vehicleId || !routeId" />
        </form>

        <div class="results">
          @if (error(); as e) {
            <p-message severity="error">{{ e }}</p-message>
          }
          @if (result(); as res) {
            @let a = res.assessment;
            <section class="panel summary">
              <div>
                <h2>{{ a.routeName }}</h2>
                <p class="muted">
                  {{ cargoLabel[res.trip.cargo] }} at {{ res.trip.plannedSpeedMph }} mph, engine brake {{ res.trip.engineBrake ? 'on' : 'off' }}.
                  Case <a [routerLink]="['/cases', res.trip.caseId]">{{ res.trip.caseId }}</a> opened with this assessment.
                </p>
              </div>
              <dl class="kpis num">
                <div><dt>Hazards</dt><dd>{{ a.hazards.length }}</dd></div>
                <div><dt>Near miss or worse, whole trip</dt><dd [style.color]="color(a.crashLikelihood)">{{ a.crashLikelihood * 100 | number: '1.0-0' }}%</dd></div>
                <div><dt>Expected exposure</dt><dd>{{ money(a.expectedCarrierExposureUsd) }}</dd></div>
              </dl>
            </section>
            @for (c of a.compliance; track $index) {
              <p-message [severity]="c.code === 'hazmat_tunnel' ? 'error' : 'warn'">{{ c.message }}</p-message>
            }
            @if (res.alternative; as alt) {
              <section class="panel compare" aria-label="Route comparison">
                <h2>Compare with the hazmat detour</h2>
                <table class="num">
                  <thead><tr><th scope="col"></th><th scope="col">{{ a.routeName }}</th><th scope="col">{{ alt.routeName }}</th></tr></thead>
                  <tbody>
                    <tr><th scope="row">Allowed for this load</th><td>{{ hasTunnelBan(a) ? 'No: tunnel prohibits hazmat' : 'Yes' }}</td><td>{{ hasTunnelBan(alt) ? 'No' : 'Yes' }}</td></tr>
                    <tr><th scope="row">Hazards</th><td>{{ a.hazards.length }}</td><td>{{ alt.hazards.length }}</td></tr>
                    <tr><th scope="row">Worst segment</th><td>{{ worst(a) }}</td><td>{{ worst(alt) }}</td></tr>
                    <tr><th scope="row">Expected exposure</th><td>{{ money(a.expectedCarrierExposureUsd) }}</td><td>{{ money(alt.expectedCarrierExposureUsd) }}</td></tr>
                  </tbody>
                </table>
              </section>
            }
            @if (routeDetail.value(); as rd) {
              <section class="panel profile">
                <tv-route-profile [route]="rd" [segments]="a.segments" [snowLineFt]="a.conditions.snowLineFt"
                                  [markers]="hazardMarkers(a)" />
              </section>
            }
            <div class="hazards">
              @for (h of a.hazards; track h.segment.index) {
                <tv-hazard-card [hazard]="h" [caseId]="res.trip.caseId" (view3d)="show3d(h)" />
              } @empty {
                <div class="panel calm"><i class="pi pi-check-circle" aria-hidden="true"></i><p>No segment comes close to a physical limit with this plan.</p></div>
              }
            </div>
            @if (scene(); as s) {
              <section class="panel scene">
                <header class="scene-head">
                  <h2>{{ s.title }}</h2>
                  <p-button icon="pi pi-times" [text]="true" [rounded]="true" severity="secondary" ariaLabel="Close 3D view" (onClick)="scene.set(null)" />
                </header>
                <tv-scenario-panel [target]="s.target" />
              </section>
            }
            <p class="muted small">{{ a.calibration?.note }} {{ a.notes.join(' ') }}</p>
          } @else if (!busy()) {
            <div class="panel blank">
              <i class="pi pi-map" aria-hidden="true"></i>
              <p>Fill in the load and route, then assess. Each segment is scored with brake heat carried over from the ones before it.</p>
            </div>
          }
        </div>
      </div>
    </section>
  `,
  styles: `
    .head {
      margin-bottom: 1.25rem;
    }
    h1 {
      font-size: var(--tv-step-3);
    }
    .head p {
      margin: 0.5rem 0 0;
      max-width: 72ch;
    }
    h2 {
      font-size: var(--tv-step-1);
    }
    .layout {
      display: grid;
      grid-template-columns: 24rem minmax(0, 1fr);
      gap: 1rem;
      align-items: start;
    }
    .form {
      padding: 1rem;
      display: grid;
      gap: 0.85rem;
      position: sticky;
      top: 4.5rem;
    }
    .field {
      display: grid;
      gap: 0.3rem;
      min-width: 0;
    }
    .field label,
    legend {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
    }
    .field input,
    :host ::ng-deep .field .p-select,
    :host ::ng-deep .field .p-inputnumber {
      width: 100%;
      min-width: 0;
      max-width: 100%;
      box-sizing: border-box;
    }
    :host ::ng-deep .field .p-select-label {
      overflow: hidden;
      text-overflow: ellipsis;
      white-space: nowrap;
    }
    :host ::ng-deep .field .p-inputnumber input {
      width: 100%;
      min-width: 0;
    }
    .row {
      display: grid;
      grid-template-columns: 1fr 1fr;
      gap: 0.75rem;
    }
    .row.three {
      grid-template-columns: 1fr 1fr 1fr;
    }
    fieldset {
      border: 1px solid var(--tv-line);
      border-radius: 6px;
      padding: 0.6rem 0.75rem 0.75rem;
      margin: 0;
    }
    .toggle {
      display: flex;
      gap: 0.6rem;
      align-items: center;
    }
    .results {
      display: grid;
      gap: 1rem;
      min-width: 0;
    }
    .summary {
      padding: 1rem;
      display: flex;
      justify-content: space-between;
      gap: 1rem;
    }
    .summary p {
      margin: 0.25rem 0 0;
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
    .compare {
      padding: 1rem;
    }
    .compare table {
      width: 100%;
      border-collapse: collapse;
      margin-top: 0.5rem;
    }
    .compare th,
    .compare td {
      text-align: left;
      padding: 0.45rem 0.5rem;
      border-bottom: 1px solid var(--tv-line);
      vertical-align: top;
    }
    .compare thead th {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
      font-weight: 600;
    }
    .profile {
      padding: 1rem;
    }
    .hazards {
      display: grid;
      gap: 0.75rem;
    }
    .calm,
    .blank {
      padding: 1.25rem;
      display: flex;
      gap: 0.75rem;
      align-items: center;
    }
    .calm i {
      color: #2f9e6e;
      font-size: 1.3rem;
    }
    .blank i {
      font-size: 1.5rem;
      color: var(--p-primary-color);
    }
    .calm p,
    .blank p {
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
    .small {
      font-size: var(--tv-step--1);
    }
    @media (max-width: 1000px) {
      .layout {
        grid-template-columns: 1fr;
      }
      .form {
        position: static;
      }
    }
  `,
})
export class TripPlanner {
  private readonly api = inject(ApiService);
  private readonly activated = inject(ActivatedRoute);

  readonly cargoLabel = CARGO_LABEL;
  readonly mech = MECHANISM_LABEL;
  readonly calLabel = CALIBRATION_LABEL;
  readonly surfaces = SURFACES;
  readonly cargos = Object.entries(CARGO_LABEL).map(([value, label]) => ({ value, label }));
  readonly money = usd;
  readonly color = likelihoodColor;

  private readonly q = this.activated.snapshot.queryParamMap;
  vehicleId = this.q.get('vehicle') ?? 'truck-310';
  routeId: string | null = this.q.get('route');
  cargo: CargoKind = (this.q.get('cargo') as CargoKind) ?? 'dry_van';
  cargoValue = 120000;
  loadPct = 100;
  speedMph = Number(this.q.get('speed') ?? 60);
  fromMilepost: number | null = null;
  engineBrake = this.q.get('eb') !== 'false';
  driver = '';
  departAt = '';
  surface: Surface = (this.q.get('surface') as Surface) ?? 'dry';
  snowLineFt: number | null = this.q.get('snowline') ? Number(this.q.get('snowline')) : null;
  aboveSnowLine: Surface = 'snow';

  readonly busy = signal(false);
  readonly error = signal<string | null>(null);
  readonly result = signal<PreTripResult | null>(null);
  readonly scene = signal<{ title: string; target: ScenarioTarget } | null>(null);

  readonly routes = rxResource({ stream: () => this.api.routes() });
  readonly routeOptions = computed(() => (this.routes.value() ?? []).map((r) => ({ label: r.name, value: r.id })));
  readonly routeDetail = rxResource({
    params: () => this.result()?.assessment.routeId ?? null,
    stream: ({ params }) => (params ? this.api.route(params, 200) : of(null)),
  });

  assess() {
    if (!this.vehicleId || !this.routeId) return;
    const req: PreTripRequest = {
      vehicleId: this.vehicleId.trim(),
      routeId: this.routeId,
      cargo: this.cargo,
      loadFraction: this.cargo === 'empty' ? 0 : this.loadPct / 100,
      cargoValueUsd: this.cargo === 'empty' ? 0 : this.cargoValue,
      truckValueUsd: null,
      plannedSpeedMph: this.speedMph,
      engineBrake: this.engineBrake,
      driver: this.driver || null,
      departAt: this.departAt ? new Date(this.departAt).toISOString() : null,
      fromMilepost: this.fromMilepost,
      conditions: { surface: this.surface, snowLineFt: this.snowLineFt, aboveSnowLine: this.aboveSnowLine, night: false, source: 'trip plan' },
      user: 'dispatcher',
    };
    this.busy.set(true);
    this.error.set(null);
    this.scene.set(null);
    this.api.assessTrip(req).subscribe({
      next: (r) => {
        this.result.set(r);
        this.busy.set(false);
      },
      error: (e) => {
        this.busy.set(false);
        this.error.set(e.status === 503 ? 'The scenario engine is not configured on the API.' : e.error?.error ?? 'The assessment failed.');
      },
    });
  }

  hasTunnelBan(a: RoadAheadResult) {
    return a.compliance.some((c) => c.code === 'hazmat_tunnel');
  }

  worst(a: RoadAheadResult) {
    const h = [...a.hazards].sort((x, y) => (y.calibrated?.likelihood ?? y.likelihood) - (x.calibrated?.likelihood ?? x.likelihood))[0];
    return h ? `${this.mech[h.mechanism]}, ${h.segment.name} (${Math.round((h.calibrated?.likelihood ?? h.likelihood) * 100)}%)` : 'None above threshold';
  }

  hazardMarkers(a: RoadAheadResult) {
    return a.hazards.map((h) => ({ stationM: h.segment.top.stationM, label: this.mech[h.mechanism], tone: 'hazard' as const }));
  }

  show3d(h: Hazard) {
    this.scene.set({ title: `${this.mech[h.mechanism]}: ${h.segment.name}`, target: { corridorId: h.scene.sceneId, baseRequest: h.predictRequest } });
  }
}
