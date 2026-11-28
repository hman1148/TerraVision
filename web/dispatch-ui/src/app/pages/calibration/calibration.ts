import { DecimalPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, inject } from '@angular/core';
import { rxResource } from '@angular/core/rxjs-interop';
import { MessageModule } from 'primeng/message';
import { ProgressBarModule } from 'primeng/progressbar';
import { SkeletonModule } from 'primeng/skeleton';
import { TagModule } from 'primeng/tag';

import { ApiService } from '../../core/api.service';
import { CALIBRATION_LABEL, MECHANISM_LABEL } from '../../core/format';
import { MechanismCalibration } from '../../core/models';

const W = 260, H = 200, P = 30;

/**
 * Calibration: how the physics scores line up with what actually happened on the fleet's own trips,
 * and the fitted correction applied to every likelihood shown in the app.
 */
@Component({
  selector: 'tv-calibration',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [DecimalPipe, MessageModule, ProgressBarModule, SkeletonModule, TagModule],
  template: `
    <section class="page">
      <header class="head">
        <h1>Calibration</h1>
        <p class="muted">
          Every segment a tracked truck drives is a prediction. When it clears the segment, the prediction resolves:
          a near miss or worse (vendor crash event, hard-braking near miss, reported runaway-ramp use, a claim) counts as
          "it happened". Those outcomes fit the curve that turns physics scores into likelihoods for this fleet and these corridors.
        </p>
      </header>

      @if (report.value(); as r) {
        @if (r.bySource['simulated']) {
          <p-message severity="warn" styleClass="sim">
            {{ r.bySource['simulated'] | number }} of {{ r.observations | number }} observations are simulated pilot data
            (tools/simulate_pilot.py). Replace them with real outcomes before relying on calibrated numbers.
          </p-message>
        }
        <dl class="totals panel num">
          <div><dt>Resolved predictions</dt><dd>{{ r.observations | number }}</dd></div>
          <div><dt>Open (truck still approaching)</dt><dd>{{ r.openPredictions | number }}</dd></div>
          @for (s of sources(); track s.name) {
            <div><dt>From {{ s.name }}</dt><dd>{{ s.count | number }}</dd></div>
          }
          <div><dt>Calibrated needs</dt><dd class="small">{{ r.thresholds.calibrated.observations }} resolved, {{ r.thresholds.calibrated.positives }} positive</dd></div>
        </dl>

        <div class="cards">
          @for (m of r.mechanisms; track m.mechanism) {
            <article class="panel card">
              <header>
                <h2>{{ mech[m.mechanism] ?? m.mechanism }}</h2>
                <p-tag [value]="cal[m.status]" [severity]="m.status === 'calibrated' ? 'success' : m.status === 'provisional' ? 'warn' : 'secondary'" />
              </header>
              <svg [attr.viewBox]="'0 0 ' + W + ' ' + H" role="img" [attr.aria-label]="'Reliability diagram for ' + (mech[m.mechanism] ?? m.mechanism)">
                @for (t of [0, 0.25, 0.5, 0.75, 1]; track t) {
                  <line class="grid" [attr.x1]="x(0)" [attr.x2]="x(1)" [attr.y1]="y(t)" [attr.y2]="y(t)" />
                  <text class="tick" [attr.x]="P - 4" [attr.y]="y(t) + 3" text-anchor="end">{{ t * 100 }}%</text>
                  <text class="tick" [attr.x]="x(t)" [attr.y]="H - 8" text-anchor="middle">{{ t * 100 }}%</text>
                }
                <line class="diag" [attr.x1]="x(0)" [attr.y1]="y(0)" [attr.x2]="x(1)" [attr.y2]="y(1)" />
                <path class="curve" [attr.d]="curve(m)" />
                @for (b of m.bins; track b.from) {
                  <circle class="obs" [attr.cx]="x(b.meanPredicted)" [attr.cy]="y(b.observedRate)" [attr.r]="radius(b.count, m.observations)">
                    <title>Physics score {{ b.meanPredicted * 100 | number: '1.0-0' }}%: observed {{ b.observedRate * 100 | number: '1.0-0' }}% of {{ b.count }} passes</title>
                  </circle>
                }
              </svg>
              <p class="axis muted small">Across: physics score. Up: how often a near miss or worse happened. Dots on the dashed line = the physics was right.</p>
              <dl class="stats num">
                <div><dt>Resolved</dt><dd>{{ m.observations | number }} ({{ m.positives | number }} happened)</dd></div>
                <div><dt>Brier score</dt><dd>{{ m.brierRaw | number: '1.3-3' }} &rarr; {{ m.brierCalibrated | number: '1.3-3' }}
                  @if (m.brierRaw > 0) { <span class="gain">({{ (1 - m.brierCalibrated / m.brierRaw) * 100 | number: '1.0-0' }}% better)</span> }</dd></div>
              </dl>
              @if (offsets(m).length) {
                <h3>By corridor</h3>
                <ul class="offsets">
                  @for (o of offsets(m); track o.route) {
                    <li>
                      <span>{{ routeName(o.route) }}</span>
                      <span class="num" [class.up]="o.value >= 0.05" [class.down]="o.value <= -0.05">
                        {{ o.value >= 0.05 ? 'Riskier than' : o.value <= -0.05 ? 'Safer than' : 'In line with' }} the fleet curve
                        ({{ o.value > 0 ? '+' : '' }}{{ o.value | number: '1.2-2' }} log-odds)
                      </span>
                    </li>
                  }
                </ul>
              }
              @if (m.status !== 'calibrated') {
                <p-progressbar [value]="progress(m, r.thresholds.calibrated)" [showValue]="false" styleClass="prog" />
                <p class="muted small">{{ progress(m, r.thresholds.calibrated) | number: '1.0-0' }}% of the outcomes needed for full calibration.</p>
              }
            </article>
          } @empty {
            <div class="panel blank">
              <p>No resolved predictions yet. They accumulate as tracked trucks clear modeled segments, or import history with POST /api/v1/calibration/observations.</p>
            </div>
          }
        </div>
      } @else if (report.error()) {
        <p-message severity="warn">Calibration data couldn't be loaded.</p-message>
      } @else {
        <p-skeleton height="20rem" />
      }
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
      max-width: 80ch;
    }
    :host ::ng-deep .sim {
      margin-bottom: 1rem;
    }
    .totals {
      display: flex;
      flex-wrap: wrap;
      gap: 0.75rem 2rem;
      padding: 0.9rem 1.1rem;
      margin: 0 0 1rem;
    }
    .totals dt {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
    }
    .totals dd {
      margin: 0;
      font-size: var(--tv-step-1);
      font-weight: 700;
    }
    .totals dd.small {
      font-size: var(--tv-step-0);
      font-weight: 600;
    }
    .cards {
      display: grid;
      grid-template-columns: repeat(auto-fill, minmax(19rem, 1fr));
      gap: 1rem;
    }
    .card {
      padding: 1rem;
      display: grid;
      gap: 0.6rem;
      align-content: start;
    }
    .card header {
      display: flex;
      justify-content: space-between;
      align-items: center;
    }
    h2 {
      font-size: var(--tv-step-1);
    }
    h3 {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
      font-weight: 600;
      margin: 0.25rem 0 0;
    }
    svg {
      width: 100%;
      height: auto;
    }
    .grid {
      stroke: var(--tv-line);
    }
    .tick {
      fill: var(--tv-muted);
      font-size: 9px;
    }
    .diag {
      stroke: var(--tv-muted);
      stroke-dasharray: 4 3;
    }
    .curve {
      fill: none;
      stroke: var(--p-primary-color);
      stroke-width: 2.5;
    }
    .obs {
      fill: var(--tv-high);
      fill-opacity: 0.75;
      stroke: var(--tv-panel);
    }
    .axis,
    .small {
      font-size: var(--tv-step--1);
      margin: 0;
    }
    .stats {
      margin: 0;
      display: grid;
      gap: 0.3rem;
    }
    .stats div {
      display: flex;
      justify-content: space-between;
      gap: 1rem;
    }
    .stats dt {
      color: var(--tv-muted);
    }
    .stats dd {
      margin: 0;
      font-weight: 600;
      text-align: right;
    }
    .gain {
      color: #2f9e6e;
    }
    .offsets {
      list-style: none;
      margin: 0;
      padding: 0;
      display: grid;
      gap: 0.2rem;
      font-size: var(--tv-step--1);
    }
    .offsets li {
      display: grid;
    }
    .offsets .up {
      color: var(--tv-critical);
    }
    .offsets .down {
      color: #2f9e6e;
    }
    .blank {
      padding: 1.25rem;
    }
  `,
})
export class Calibration {
  private readonly api = inject(ApiService);
  readonly report = rxResource({ stream: () => this.api.calibration() });
  readonly mech = MECHANISM_LABEL;
  readonly cal = CALIBRATION_LABEL;
  readonly W = W;
  readonly H = H;
  readonly P = P;

  readonly routes = rxResource({ stream: () => this.api.routes() });
  routeName(id: string) {
    return this.routes.value()?.find((r) => r.id === id)?.name ?? id;
  }

  readonly sources = computed(() => Object.entries(this.report.value()?.bySource ?? {}).map(([name, count]) => ({ name, count })));

  x(v: number) {
    return P + v * (W - P - 10);
  }
  y(v: number) {
    return H - 22 - v * (H - 22 - 10);
  }
  radius(n: number, total: number) {
    return 2.5 + 7 * Math.sqrt(n / Math.max(1, total));
  }
  curve(m: MechanismCalibration) {
    const pts = [{ raw: 0, calibrated: 0 }, ...m.nodes];
    return pts.map((p, i) => `${i ? 'L' : 'M'}${this.x(p.raw).toFixed(1)} ${this.y(p.calibrated).toFixed(1)}`).join(' ');
  }
  offsets(m: MechanismCalibration) {
    return Object.entries(m.routeOffsets).map(([route, value]) => ({ route, value })).sort((a, b) => b.value - a.value);
  }
  progress(m: MechanismCalibration, t: { observations: number; positives: number }) {
    return Math.min(100, Math.min(m.observations / t.observations, m.positives / t.positives) * 100);
  }
}
