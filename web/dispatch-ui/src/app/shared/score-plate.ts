import { ChangeDetectionStrategy, Component, input } from '@angular/core';

import { BAND_ACTION } from '../core/format';
import { RiskBand } from '../core/models';

/**
 * The score as a road-sign plate: band-coloured face, inset border like a reflective sign.
 * Low is drawn as an outline only so quiet trucks recede on the board.
 */
@Component({
  selector: 'tv-score-plate',
  changeDetection: ChangeDetectionStrategy.OnPush,
  template: `
    <span
      [class]="'plate band-' + band().toLowerCase() + ' size-' + size()"
      [attr.aria-label]="insufficient() ? 'Not enough driving yet' : action[band()] + ', risk ' + score() + ' out of 100'"
      role="img"
    >
      <span class="value num">{{ insufficient() ? '–' : score() }}</span>
      @if (size() === 'lg') {
        <span class="band">{{ insufficient() ? 'Not enough driving yet' : action[band()] }}</span>
      }
    </span>
  `,
  styles: `
    :host {
      display: inline-flex;
    }
    .plate {
      --face: var(--tv-low);
      --ink: #fff;
      position: relative;
      display: inline-flex;
      flex-direction: column;
      align-items: center;
      justify-content: center;
      background: var(--face);
      color: var(--ink);
      border-radius: 7px;
      font-weight: 800;
      line-height: 1;
    }
    /* Inset rule: the white border every highway sign carries. */
    .plate::after {
      content: '';
      position: absolute;
      inset: 3px;
      border: 1.5px solid color-mix(in srgb, var(--ink) 85%, transparent);
      border-radius: 5px;
      pointer-events: none;
    }
    .band-critical {
      --face: var(--tv-critical);
    }
    .band-high {
      --face: var(--tv-high);
      --ink: #1b2026;
    }
    .band-moderate {
      --face: var(--tv-moderate);
      --ink: #10161d;
    }
    .band-low {
      --face: transparent;
      --ink: var(--tv-muted);
    }
    .size-sm {
      width: 3rem;
      height: 2.1rem;
      font-size: 1.05rem;
    }
    .size-lg {
      min-width: 9rem;
      padding: 1rem 1.25rem 0.85rem;
      gap: 0.35rem;
    }
    .size-lg .value {
      font-size: var(--tv-step-4);
      letter-spacing: -0.02em;
    }
    .band {
      font-size: var(--tv-step-0);
      font-weight: 700;
    }
  `,
})
export class ScorePlate {
  readonly score = input.required<number>();
  readonly band = input.required<RiskBand>();
  readonly size = input<'sm' | 'lg'>('sm');
  readonly insufficient = input(false);
  protected readonly action = BAND_ACTION;
}
