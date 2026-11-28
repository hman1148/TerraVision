import { ChangeDetectionStrategy, Component, computed, inject, signal } from '@angular/core';
import { rxResource } from '@angular/core/rxjs-interop';
import { MessageModule } from 'primeng/message';
import { SkeletonModule } from 'primeng/skeleton';

import { ApiService } from '../../core/api.service';
import { CARGO_LABEL, mph } from '../../core/format';
import { ScenarioPanel } from '../../shared/scenario-panel';

/**
 * Scenario library: the showcase corridors, each with its predicted incident in 3D. Useful for
 * demos, driver training and for testing what-ifs without a live truck.
 */
@Component({
  selector: 'tv-scenarios',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [MessageModule, SkeletonModule, ScenarioPanel],
  template: `
    <section class="page">
      <header class="head">
        <h1>Crash scenarios</h1>
        <p class="muted">
          Each corridor is a stretch of road with its own weather, load and driving. The scenario engine works out
          the most likely crash and how it would unfold, and the Vulkan renderer shows it in 3D.
        </p>
      </header>

      @if (corridors.error()) {
        <p-message severity="warn">The 3D scenario service is not reachable. Start tv-scenario-server and set Terravision:Scenario:Endpoint.</p-message>
      } @else if (!corridors.value()) {
        <p-skeleton height="30rem" />
      } @else {
        <div class="layout">
          <nav class="list" aria-label="Scenarios">
            @for (c of corridors.value(); track c.id) {
              <button type="button" [class.active]="c.id === selectedId()" (click)="selectedId.set(c.id)" [attr.aria-current]="c.id === selectedId() ? 'true' : null">
                <strong>{{ c.name }}</strong>
                <span class="muted">{{ c.description }}</span>
                <span class="meta muted num">
                  {{ cargo[c.defaults.truck.cargo] }}, {{ round(mph(c.defaults.driver.speedMps)) }} mph, {{ c.defaults.conditions.surface }}
                </span>
              </button>
            }
          </nav>
          <div class="panel detail">
            @if (target(); as t) {
              <tv-scenario-panel [target]="t" />
            }
          </div>
        </div>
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
      max-width: 72ch;
    }
    .layout {
      display: grid;
      grid-template-columns: 19rem minmax(0, 1fr);
      gap: 1rem;
      align-items: start;
    }
    .list {
      display: grid;
      gap: 0.5rem;
    }
    .list button {
      all: unset;
      box-sizing: border-box;
      display: grid;
      gap: 0.25rem;
      padding: 0.8rem 0.95rem;
      border: 1px solid var(--tv-line);
      border-left: 4px solid transparent;
      border-radius: 6px;
      background: var(--tv-panel);
      cursor: pointer;
    }
    .list button.active {
      border-left-color: var(--p-primary-color);
      background: color-mix(in srgb, var(--p-primary-color) 10%, var(--tv-panel));
    }
    .list button:focus-visible {
      outline: 2px solid var(--p-primary-color);
    }
    .list span {
      font-size: var(--tv-step--1);
      line-height: 1.35;
    }
    .detail {
      padding: 1.25rem;
    }
    @media (max-width: 1000px) {
      .layout {
        grid-template-columns: 1fr;
      }
    }
  `,
})
export class Scenarios {
  private readonly api = inject(ApiService);
  protected readonly corridors = rxResource({ stream: () => this.api.corridors() });
  protected readonly selectedId = signal<string | null>(null);
  protected readonly target = computed(() => {
    const id = this.selectedId() ?? this.corridors.value()?.[0]?.id;
    return id ? { corridorId: id } : null;
  });
  protected readonly cargo = CARGO_LABEL as Record<string, string>;
  protected readonly mph = mph;
  protected readonly round = (v: number | null) => Math.round(v ?? 0);
}
