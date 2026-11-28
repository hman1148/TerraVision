import { computed, inject } from '@angular/core';
import { takeUntilDestroyed } from '@angular/core/rxjs-interop';
import { patchState, signalStore, type, withComputed, withHooks, withMethods, withState } from '@ngrx/signals';
import { entityConfig, setAllEntities, upsertEntity, withEntities } from '@ngrx/signals/entities';
import { rxMethod } from '@ngrx/signals/rxjs-interop';
import { EMPTY, catchError, pipe, switchMap, tap } from 'rxjs';

import { ApiService } from '../core/api.service';
import { FleetHubService } from '../core/fleet-hub.service';
import { FleetVehicleSummary, RiskBand } from '../core/models';

interface FleetState {
  loading: boolean;
  error: string | null;
  bandFilter: RiskBand | 'All';
  search: string;
  lastUpdated: string | null;
}

const vehicleConfig = entityConfig({
  entity: type<FleetVehicleSummary>(),
  selectId: (v) => v.vehicleId,
});

const BAND_ORDER: Record<RiskBand, number> = { Critical: 3, High: 2, Moderate: 1, Low: 0 };

/**
 * Fleet board state: one entity per truck, loaded from /fleet/overview and kept current by
 * `assessmentUpdated` pushes from the backend's scoring worker.
 */
export const FleetStore = signalStore(
  { providedIn: 'root' },
  withEntities(vehicleConfig),
  withState<FleetState>({ loading: false, error: null, bandFilter: 'All', search: '', lastUpdated: null }),
  withComputed((store) => {
    const all = store.entities;
    return {
      vehicles: all,
      ranked: computed(() =>
        [...all()].sort(
          (a, b) => b.score - a.score || BAND_ORDER[b.band] - BAND_ORDER[a.band] || a.vehicleId.localeCompare(b.vehicleId),
        ),
      ),
      bandCounts: computed(() => {
        const c: Record<RiskBand, number> = { Critical: 0, High: 0, Moderate: 0, Low: 0 };
        for (const v of all()) c[v.band]++;
        return c;
      }),
      openAlerts: computed(() => all().reduce((n, v) => n + v.openAlerts, 0)),
      eventsLastHour: computed(() => all().reduce((n, v) => n + v.eventsLastHour, 0)),
    };
  }),
  withComputed((store) => ({
    filtered: computed(() => {
      const band = store.bandFilter();
      const q = store.search().trim().toLowerCase();
      return store
        .ranked()
        .filter((v) => (band === 'All' || v.band === band) && (!q || v.vehicleId.toLowerCase().includes(q)));
    }),
  })),
  withMethods((store, api = inject(ApiService)) => ({
    load: rxMethod<void>(
      pipe(
        tap(() => patchState(store, { loading: true, error: null })),
        switchMap(() =>
          api.fleetOverview().pipe(
            tap((vehicles) =>
              patchState(
                store,
                setAllEntities(vehicles, vehicleConfig),
                { loading: false, lastUpdated: new Date().toISOString() },
              ),
            ),
            catchError(() => {
              patchState(store, { loading: false, error: 'Could not load the fleet. Is the API running?' });
              return EMPTY;
            }),
          ),
        ),
      ),
    ),
    upsert(summary: FleetVehicleSummary): void {
      patchState(store, upsertEntity(summary, vehicleConfig), {
        lastUpdated: new Date().toISOString(),
      });
    },
    setBandFilter(bandFilter: RiskBand | 'All'): void {
      patchState(store, { bandFilter });
    },
    setSearch(search: string): void {
      patchState(store, { search });
    },
  })),
  withHooks({
    onInit(store, hub = inject(FleetHubService)) {
      store.load();
      hub.assessmentUpdated$.pipe(takeUntilDestroyed()).subscribe((s) => store.upsert(s));
      hub.reconnected$.pipe(takeUntilDestroyed()).subscribe(() => store.load());
    },
  }),
);
