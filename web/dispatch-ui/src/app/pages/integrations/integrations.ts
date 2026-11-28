import { DatePipe, DecimalPipe, KeyValuePipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, inject } from '@angular/core';
import { rxResource } from '@angular/core/rxjs-interop';
import { MessageModule } from 'primeng/message';
import { SkeletonModule } from 'primeng/skeleton';
import { TagModule } from 'primeng/tag';
import { interval, startWith, switchMap } from 'rxjs';

import { ApiService } from '../../core/api.service';
import { SourceStatus } from '../../core/models';

const VENDOR: Record<string, string> = { samsara: 'Samsara', motive: 'Motive' };

/** Telematics sources feeding Terravision: it sits on top of the hardware a fleet already runs. */
@Component({
  selector: 'tv-integrations',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [DatePipe, DecimalPipe, KeyValuePipe, MessageModule, SkeletonModule, TagModule],
  template: `
    <section class="page">
      <header class="head">
        <h1>Telematics sources</h1>
        <p class="muted">
          Terravision reads the gateways and cameras a fleet already has. Mixed fleets are normal: each source feeds the
          same risk pipeline, and trucks are matched across vendors by name or an explicit id map.
        </p>
      </header>
      @if (report.value(); as r) {
        <div class="cards">
          @for (s of r.sources; track s.name) {
            <article class="panel card">
              <header>
                <h2>{{ vendor(s.vendor) }}</h2>
                <p-tag [value]="state(s).label" [severity]="state(s).severity" />
              </header>
              <dl class="num">
                <div><dt>Data lag</dt><dd>{{ s.dataLagSeconds == null ? 'n/a' : (s.dataLagSeconds | number: '1.0-0') + ' s' }}</dd></div>
                <div><dt>Trucks seen</dt><dd>{{ s.vehiclesSeen }}</dd></div>
                <div><dt>Positions</dt><dd>{{ s.pointsIngested | number }}</dd></div>
                <div><dt>Camera safety events</dt><dd>{{ s.safetyEventsIngested | number }}</dd></div>
                <div><dt>Last poll</dt><dd>{{ s.lastPollAt ? (s.lastPollAt | date: 'HH:mm:ss') : 'never' }}</dd></div>
              </dl>
              @if (s.lastError) {
                <p-message severity="warn" styleClass="err">{{ s.lastError }}</p-message>
              }
              <p class="muted small">{{ blurb(s.vendor) }}</p>
            </article>
          }
          <article class="panel card">
            <header>
              <h2>Any gateway</h2>
              <p-tag value="Push" severity="info" />
            </header>
            <p>POST batches of positions to <code>{{ r.generic.endpoint }}</code>.</p>
            <p class="muted small">{{ r.generic.note }} Units are SI; adapters convert vendor units at the edge.</p>
          </article>
        </div>
        @if (!r.sources.length) {
          <p-message severity="info" styleClass="none">
            No polled sources configured. Set Terravision:Telematics:Samsara:ApiToken or Terravision:Telematics:Motive:ApiKey
            (or run tools/mock_telematics.py for the demo).
          </p-message>
        }
        @if ((r.vehicleMap | keyvalue).length) {
          <section class="panel map">
            <h2>Vehicle id map</h2>
            <ul>
              @for (e of r.vehicleMap | keyvalue; track e.key) {
                <li><code>{{ e.key }}</code> &rarr; <strong>{{ e.value }}</strong></li>
              }
            </ul>
          </section>
        }
      } @else {
        <p-skeleton height="14rem" />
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
      max-width: 75ch;
    }
    .cards {
      display: grid;
      grid-template-columns: repeat(auto-fill, minmax(18rem, 1fr));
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
    dl {
      margin: 0;
      display: grid;
      gap: 0.3rem;
    }
    dl div {
      display: flex;
      justify-content: space-between;
    }
    dt {
      color: var(--tv-muted);
    }
    dd {
      margin: 0;
      font-weight: 600;
    }
    .small {
      font-size: var(--tv-step--1);
      margin: 0;
    }
    p {
      margin: 0;
    }
    :host ::ng-deep .none {
      margin-top: 1rem;
    }
    .map {
      padding: 1rem;
      margin-top: 1rem;
    }
  `,
})
export class Integrations {
  private readonly api = inject(ApiService);
  readonly report = rxResource({ stream: () => interval(5000).pipe(startWith(0), switchMap(() => this.api.integrations())) });

  vendor(v: string) {
    return VENDOR[v] ?? v;
  }

  state(s: SourceStatus): { label: string; severity: 'success' | 'warn' | 'danger' | 'secondary' } {
    if (!s.enabled) return { label: 'Off', severity: 'secondary' };
    if (s.consecutiveFailures >= 3) return { label: 'Failing', severity: 'danger' };
    if (s.consecutiveFailures > 0 || (s.dataLagSeconds ?? 0) > 120) return { label: 'Degraded', severity: 'warn' };
    return s.lastSuccessAt ? { label: 'Live', severity: 'success' } : { label: 'Connecting', severity: 'secondary' };
  }

  blurb(v: string) {
    return v === 'samsara'
      ? 'Vehicle stats feed (GPS, ECU speed) every 5 s, following its cursor, plus the safety events stream from Samsara cameras.'
      : v === 'motive'
        ? 'Last-known vehicle locations; only fixes newer than the previous one are used.'
        : '';
  }
}
