import { ChangeDetectionStrategy, Component, computed, inject } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { Router } from '@angular/router';
import { CheckboxModule } from 'primeng/checkbox';
import { SelectButtonModule } from 'primeng/selectbutton';

import { BAND_COLOR, BANDS, EVENT_META, EVENT_TYPES } from '../../core/format';
import { SafetyEventType } from '../../core/models';
import { FleetMap } from '../../shared/fleet-map';
import { EventsStore } from '../../state/events.store';
import { FleetStore } from '../../state/fleet.store';

@Component({
  selector: 'tv-events-map',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [FormsModule, CheckboxModule, SelectButtonModule, FleetMap],
  template: `
    <section class="layout">
      <aside class="side" aria-label="Map filters">
        <h1>Event map</h1>
        <p class="muted">
          Where trucks are now and where risky driving happened. Clusters from several trucks on one stretch
          of road usually mean a road or traffic hazard, not one driver.
        </p>

        <h2>Time window</h2>
        <p-selectbutton
          [options]="windows"
          [ngModel]="events.windowHours()"
          (ngModelChange)="events.setWindowHours($event)"
          optionLabel="label"
          optionValue="value"
          [allowEmpty]="false"
        />

        <h2>Events</h2>
        <ul class="types">
          @for (t of types; track t) {
            <li>
              <p-checkbox
                [inputId]="'t-' + t"
                [value]="t"
                [ngModel]="events.types()"
                (ngModelChange)="setTypes($event)"
              />
              <label [for]="'t-' + t">
                <span class="swatch" [style.background]="meta[t].color" aria-hidden="true"></span>
                {{ meta[t].label }}
              </label>
              <span class="num muted">{{ events.countsByType()[t] }}</span>
            </li>
          }
        </ul>

        <h2>Trucks</h2>
        <ul class="legend">
          @for (b of bands; track b) {
            <li>
              <span class="plate" [style.background]="b === 'Low' ? 'transparent' : bandColor[b]" [style.border-color]="bandColor[b]" aria-hidden="true"></span>
              {{ b }}
              <span class="num muted">{{ fleet.bandCounts()[b] }}</span>
            </li>
          }
        </ul>
        <p class="muted small">Select a truck to open its page. Showing {{ events.visible().length }} events.</p>
      </aside>

      <tv-fleet-map
        class="map"
        [vehicles]="fleet.vehicles()"
        [events]="events.visible()"
        [fitKey]="fitKey()"
        (vehicleSelected)="openVehicle($event)"
      />
    </section>
  `,
  styles: `
    .layout {
      display: grid;
      grid-template-columns: 20rem minmax(0, 1fr);
      height: calc(100vh - 3.5rem);
    }
    .side {
      padding: 1.5rem;
      overflow: auto;
      border-right: 1px solid var(--tv-line);
      background: var(--tv-panel);
    }
    h1 {
      font-size: var(--tv-step-2);
    }
    .side > p {
      margin: 0.5rem 0 0;
    }
    h2 {
      font-size: var(--tv-step-0);
      margin: 1.5rem 0 0.6rem;
    }
    ul {
      list-style: none;
      margin: 0;
      padding: 0;
      display: grid;
      gap: 0.55rem;
    }
    .types li,
    .legend li {
      display: grid;
      grid-template-columns: auto 1fr auto;
      align-items: center;
      gap: 0.6rem;
    }
    .legend li {
      grid-template-columns: auto 1fr auto;
    }
    label {
      display: inline-flex;
      align-items: center;
      gap: 0.5rem;
      cursor: pointer;
    }
    .swatch {
      width: 0.75rem;
      height: 0.75rem;
      border-radius: 50%;
    }
    .plate {
      width: 1.5rem;
      height: 0.95rem;
      border-radius: 3px;
      border: 1.5px solid;
    }
    .small {
      font-size: var(--tv-step--1);
      margin-top: 1.5rem;
    }
    .map {
      height: 100%;
    }
    :host ::ng-deep .map .map {
      border-radius: 0;
    }
    @media (max-width: 800px) {
      .layout {
        grid-template-columns: 1fr;
        grid-template-rows: auto 70vh;
        height: auto;
      }
    }
  `,
})
export class EventsMap {
  protected readonly events = inject(EventsStore);
  protected readonly fleet = inject(FleetStore);
  private readonly router = inject(Router);

  protected readonly types = EVENT_TYPES;
  protected readonly meta = EVENT_META;
  protected readonly bands = BANDS;
  protected readonly bandColor = BAND_COLOR;
  protected readonly windows = [
    { label: '1 h', value: 1 },
    { label: '6 h', value: 6 },
    { label: '12 h', value: 12 },
    { label: '24 h', value: 24 },
  ];

  /** Refit the view when the data first arrives or the window changes, not on every live update. */
  protected readonly fitKey = computed(
    () => `${this.events.windowHours()}:${this.fleet.vehicles().length > 0}:${this.events.events().length > 0}`,
  );

  protected setTypes(types: SafetyEventType[]): void {
    this.events.setTypes(types ?? []);
  }

  protected openVehicle(id: string): void {
    this.router.navigate(['/vehicles', id]);
  }
}
