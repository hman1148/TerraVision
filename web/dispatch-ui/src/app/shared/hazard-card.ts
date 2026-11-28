import { DecimalPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, input, output } from '@angular/core';
import { RouterLink } from '@angular/router';
import { ButtonModule } from 'primeng/button';
import { TagModule } from 'primeng/tag';
import { TooltipModule } from 'primeng/tooltip';

import { CALIBRATION_HINT, CALIBRATION_LABEL, MECHANISM_ICON, MECHANISM_LABEL, eta, likelihoodColor, likelihoodSeverity, usd } from '../core/format';
import { Hazard } from '../core/models';

/** One hazard on the road ahead: what, where, how likely, what it would cost, and what to tell the driver. */
@Component({
  selector: 'tv-hazard-card',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [DecimalPipe, RouterLink, ButtonModule, TagModule, TooltipModule],
  template: `
    @let h = hazard();
    <article class="hazard" [style.--accent]="color()">
      <header>
        <i [class]="icon()" aria-hidden="true"></i>
        <div class="title">
          <h3>{{ label() }}</h3>
          <p class="muted where num">
            {{ h.segment.name }} &middot;
            @if (h.distanceAheadM < 1) { now } @else { in {{ h.distanceAheadMi | number: '1.1-1' }} mi, about {{ etaText() }} }
          </p>
        </div>
        <div class="pct">
          <strong class="num">{{ likelihood() * 100 | number: '1.0-0' }}%</strong>
          <p-tag [value]="calLabel()" [severity]="severity()" [pTooltip]="calHint()" tooltipPosition="left" />
        </div>
      </header>
      <p class="headline">{{ h.headline }}</p>
      @if (h.advice.actions.length) {
        <div class="advice">
          <h4>Tell the driver</h4>
          <ol>
            @for (a of h.advice.actions; track $index) {
              <li>{{ a }}</li>
            }
          </ol>
          @if (h.advice.maxSpeedMph || h.advice.engineBrake || h.smoothBraking) {
            <p class="muted small">Re-scored with that change: {{ h.advice.likelihoodAfter * 100 | number: '1.0-0' }}% (physics score).</p>
          }
        </div>
      }
      <dl class="facts num">
        <div><dt>If it happens</dt><dd>{{ money(h.cost.carrierDirectTotal) }}</dd></div>
        <div><dt>Expected exposure</dt><dd>{{ money(h.expectedCarrierExposureUsd ?? h.cost.expectedCarrierExposure) }}</dd></div>
        <div><dt>Grade</dt><dd>{{ h.segment.maxGradePct | number: '1.0-1' }}%</dd></div>
        @if (h.mechanism === 'runaway') {
          <div><dt>Brakes peak</dt><dd>{{ h.segment.brakeTempPeakC | number: '1.0-0' }}&deg;C</dd></div>
        } @else if (h.segment.minRadiusM) {
          <div><dt>Tightest curve</dt><dd>{{ h.segment.minRadiusM | number: '1.0-0' }} m</dd></div>
        }
        <div><dt>Surface</dt><dd class="cap">{{ h.segment.surface }}</dd></div>
      </dl>
      <footer>
        @if (show3d()) {
          <p-button label="Show in 3D" icon="pi pi-box" size="small" [outlined]="true" (onClick)="view3d.emit(h)" />
        }
        @if (caseId(); as c) {
          <a class="case-link" [routerLink]="['/cases', c]"><i class="pi pi-folder-open" aria-hidden="true"></i> Open case</a>
        }
      </footer>
    </article>
  `,
  styles: `
    .hazard {
      border: 1px solid var(--tv-line);
      border-left: 4px solid var(--accent);
      border-radius: 6px;
      padding: 0.9rem 1rem;
      background: var(--tv-panel);
      display: grid;
      gap: 0.6rem;
    }
    header {
      display: grid;
      grid-template-columns: auto 1fr auto;
      gap: 0.75rem;
      align-items: start;
    }
    header > i {
      font-size: 1.25rem;
      color: var(--accent);
      margin-top: 0.15rem;
    }
    h3 {
      font-size: var(--tv-step-1);
    }
    .where {
      margin: 0.15rem 0 0;
      font-size: var(--tv-step--1);
    }
    .pct {
      text-align: right;
      display: grid;
      justify-items: end;
      gap: 0.25rem;
    }
    .pct strong {
      font-size: var(--tv-step-2);
      line-height: 1;
      color: var(--accent);
    }
    .headline {
      margin: 0;
    }
    .advice h4 {
      margin: 0 0 0.25rem;
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
      font-weight: 600;
    }
    .advice ol {
      margin: 0;
      padding-left: 1.2rem;
      display: grid;
      gap: 0.15rem;
    }
    .small {
      font-size: var(--tv-step--1);
      margin: 0.3rem 0 0;
    }
    .facts {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(7.5rem, 1fr));
      gap: 0.5rem 1rem;
      margin: 0;
    }
    .facts dt {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
    }
    .facts dd {
      margin: 0;
      font-weight: 700;
    }
    .cap {
      text-transform: capitalize;
    }
    footer {
      display: flex;
      gap: 0.75rem;
      align-items: center;
    }
    footer:empty {
      display: none;
    }
    .case-link {
      text-decoration: none;
      font-weight: 600;
      display: inline-flex;
      gap: 0.35rem;
      align-items: center;
    }
  `,
})
export class HazardCard {
  readonly hazard = input.required<Hazard>();
  readonly caseId = input<string | null>(null);
  readonly show3d = input(true);
  readonly view3d = output<Hazard>();

  readonly likelihood = computed(() => this.hazard().calibrated?.likelihood ?? this.hazard().likelihood);
  readonly color = computed(() => likelihoodColor(this.likelihood()));
  readonly severity = computed(() => likelihoodSeverity(this.likelihood()));
  readonly label = computed(() => MECHANISM_LABEL[this.hazard().mechanism] ?? this.hazard().mechanism);
  readonly icon = computed(() => MECHANISM_ICON[this.hazard().mechanism] ?? 'pi pi-exclamation-triangle');
  readonly calLabel = computed(() => CALIBRATION_LABEL[this.hazard().calibrated?.status ?? 'uncalibrated']);
  readonly calHint = computed(() => CALIBRATION_HINT[this.hazard().calibrated?.status ?? 'uncalibrated']);
  readonly etaText = computed(() => eta(this.hazard().etaS));
  readonly money = usd;
}
