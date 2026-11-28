import { computed, inject } from '@angular/core';
import { takeUntilDestroyed } from '@angular/core/rxjs-interop';
import { patchState, signalStore, type, withComputed, withHooks, withMethods, withState } from '@ngrx/signals';
import { entityConfig, prependEntity, setAllEntities, upsertEntity, withEntities } from '@ngrx/signals/entities';
import { rxMethod } from '@ngrx/signals/rxjs-interop';
import { MessageService } from 'primeng/api';
import { EMPTY, catchError, concatMap, pipe, switchMap, tap } from 'rxjs';

import { ApiService } from '../core/api.service';
import { FleetHubService } from '../core/fleet-hub.service';
import { featureLabel } from '../core/format';
import { AlertRecord, AlertStatus } from '../core/models';

const alertConfig = entityConfig({
  entity: type<AlertRecord>(),
  selectId: (a) => a.alert.id,
});

interface AlertsState {
  loading: boolean;
  error: string | null;
  statusFilter: AlertStatus | 'All';
  acknowledging: string | null; // alert id in flight
}

/** Alert feed. New escalations arrive over SignalR, also raise a toast, and are acknowledged via REST. */
export const AlertsStore = signalStore(
  { providedIn: 'root' },
  withEntities(alertConfig),
  withState<AlertsState>({ loading: false, error: null, statusFilter: 'Open', acknowledging: null }),
  withComputed((store) => ({
    newestFirst: computed(() =>
      [...store.entities()].sort((a, b) => b.alert.raisedAt.localeCompare(a.alert.raisedAt)),
    ),
    openCount: computed(() => store.entities().filter((a) => a.status === 'Open').length),
  })),
  withComputed((store) => ({
    filtered: computed(() => {
      const f = store.statusFilter();
      return store.newestFirst().filter((a) => f === 'All' || a.status === f);
    }),
  })),
  withMethods((store, api = inject(ApiService), toast = inject(MessageService)) => ({
    load: rxMethod<void>(
      pipe(
        tap(() => patchState(store, { loading: true, error: null })),
        switchMap(() =>
          api.alerts().pipe(
            tap((alerts) => patchState(store, setAllEntities(alerts, alertConfig), { loading: false })),
            catchError(() => {
              patchState(store, { loading: false, error: 'Could not load alerts.' });
              return EMPTY;
            }),
          ),
        ),
      ),
    ),
    acknowledge: rxMethod<{ id: string; user: string; note: string | null }>(
      pipe(
        tap(({ id }) => patchState(store, { acknowledging: id })),
        concatMap(({ id, user, note }) =>
          api.acknowledge(id, user, note).pipe(
            tap((rec) => {
              patchState(store, upsertEntity(rec, alertConfig), { acknowledging: null });
              toast.add({ severity: 'success', summary: 'Alert acknowledged', detail: rec.alert.vehicleId, life: 3000 });
            }),
            catchError(() => {
              patchState(store, { acknowledging: null });
              toast.add({ severity: 'error', summary: 'Acknowledge failed', detail: 'Please try again.' });
              return EMPTY;
            }),
          ),
        ),
      ),
    ),
    setStatusFilter(statusFilter: AlertStatus | 'All'): void {
      patchState(store, { statusFilter });
    },
    received(rec: AlertRecord): void {
      patchState(store, prependEntity(rec, alertConfig));
      const top = rec.alert.topDrivers[0];
      toast.add({
        severity: rec.alert.band === 'Critical' ? 'error' : 'warn',
        summary: `${rec.alert.vehicleId} is now ${rec.alert.band}`,
        detail: `Score ${rec.alert.score}${top ? `, ${featureLabel(top.feature).toLowerCase()}` : ''}`,
        life: 8000,
      });
    },
    updated(rec: AlertRecord): void {
      patchState(store, upsertEntity(rec, alertConfig));
    },
  })),
  withHooks({
    onInit(store, hub = inject(FleetHubService)) {
      store.load();
      hub.alertRaised$.pipe(takeUntilDestroyed()).subscribe((a) => store.received(a));
      hub.alertUpdated$.pipe(takeUntilDestroyed()).subscribe((a) => store.updated(a));
      hub.reconnected$.pipe(takeUntilDestroyed()).subscribe(() => store.load());
    },
  }),
);
