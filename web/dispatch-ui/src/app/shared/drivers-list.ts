import { ChangeDetectionStrategy, Component, computed, input } from '@angular/core';

import { featureLabel, featureValue } from '../core/format';
import { RiskDriver } from '../core/models';

/** "Why this score": each driver's share of the risk above a clean baseline, largest first. */
@Component({
  selector: 'tv-drivers-list',
  changeDetection: ChangeDetectionStrategy.OnPush,
  template: `
    @if (rows().length === 0) {
      <p class="muted empty">No risky behaviour in this window.</p>
    } @else {
      <ol class="drivers">
        @for (r of rows(); track r.feature) {
          <li>
            <span class="name">{{ r.label }}</span>
            <span class="value num">{{ r.value }}</span>
            <span class="bar" aria-hidden="true"><span [style.width.%]="r.share"></span></span>
          </li>
        }
      </ol>
    }
  `,
  styles: `
    .drivers {
      list-style: none;
      margin: 0;
      padding: 0;
      display: grid;
      gap: 0.85rem;
    }
    li {
      display: grid;
      grid-template-columns: 1fr auto;
      row-gap: 0.3rem;
    }
    .name {
      font-weight: 600;
    }
    .value {
      color: var(--tv-muted);
    }
    .bar {
      grid-column: 1 / -1;
      height: 6px;
      border-radius: 3px;
      background: var(--tv-line);
      overflow: hidden;
    }
    .bar > span {
      display: block;
      height: 100%;
      background: var(--tv-text);
      border-radius: 3px;
    }
    .empty {
      margin: 0;
    }
  `,
})
export class DriversList {
  readonly drivers = input.required<RiskDriver[]>();
  readonly limit = input(6);

  protected readonly rows = computed(() => {
    const ds = this.drivers().slice(0, this.limit());
    const max = Math.max(...ds.map((d) => d.contribution), 1e-9);
    return ds.map((d) => ({
      feature: d.feature,
      label: featureLabel(d.feature),
      value: featureValue(d.feature, d.value),
      share: Math.max(4, (d.contribution / max) * 100),
    }));
  });
}
