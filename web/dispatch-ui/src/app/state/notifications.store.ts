import { computed, inject } from '@angular/core';
import { takeUntilDestroyed } from '@angular/core/rxjs-interop';
import { patchState, signalStore, type, withComputed, withHooks, withMethods, withState } from '@ngrx/signals';
import {
  entityConfig,
  setAllEntities,
  updateAllEntities,
  updateEntities,
  upsertEntity,
  withEntities,
} from '@ngrx/signals/entities';
import { rxMethod } from '@ngrx/signals/rxjs-interop';
import { MessageService } from 'primeng/api';
import { EMPTY, catchError, mergeMap, pipe, switchMap, tap } from 'rxjs';

import { ApiService } from '../core/api.service';
import { FleetHubService } from '../core/fleet-hub.service';
import { DispatchNotification } from '../core/models';

const notificationConfig = entityConfig({
  entity: type<DispatchNotification>(),
  selectId: (n) => n.id,
});

interface NotificationsState {
  panelOpen: boolean;
  loading: boolean;
  error: string | null;
}

/**
 * Dispatcher inbox: messages published to the Kafka topic terravision.notifications arrive here
 * over SignalR. Read state is shared, so marking read on one screen clears it everywhere.
 */
export const NotificationsStore = signalStore(
  { providedIn: 'root' },
  withEntities(notificationConfig),
  withState<NotificationsState>({ panelOpen: false, loading: false, error: null }),
  withComputed((store) => ({
    newestFirst: computed(() =>
      [...store.entities()].sort((a, b) => b.producedAt.localeCompare(a.producedAt)),
    ),
    unreadCount: computed(() => store.entities().filter((n) => !n.read).length),
    unreadCritical: computed(() => store.entities().filter((n) => !n.read && n.severity === 'Critical').length),
  })),
  withMethods((store, api = inject(ApiService), toast = inject(MessageService)) => ({
    load: rxMethod<void>(
      pipe(
        tap(() => patchState(store, { loading: true, error: null })),
        switchMap(() =>
          api.notifications().pipe(
            tap((r) => patchState(store, setAllEntities(r.items, notificationConfig), { loading: false })),
            catchError(() => {
              patchState(store, { loading: false, error: 'Could not load notifications.' });
              return EMPTY;
            }),
          ),
        ),
      ),
    ),
    markRead: rxMethod<string>(
      pipe(
        // Optimistic: the dot disappears immediately; the server push confirms it for everyone.
        tap((id) => patchState(store, updateEntities({ ids: [id], changes: { read: true } }, notificationConfig))),
        mergeMap((id) => api.markNotificationRead(id).pipe(catchError(() => EMPTY))),
      ),
    ),
    markAllRead: rxMethod<void>(
      pipe(
        tap(() => patchState(store, updateAllEntities({ read: true }, notificationConfig))),
        switchMap(() => api.markAllNotificationsRead().pipe(catchError(() => EMPTY))),
      ),
    ),
    received(n: DispatchNotification): void {
      patchState(store, upsertEntity(n, notificationConfig));
      // Only critical messages interrupt with a toast; everything else waits in the panel.
      if (n.severity === 'Critical' && !store.panelOpen()) {
        toast.add({ severity: 'error', summary: n.title, detail: n.body ?? undefined, life: 10000 });
      }
    },
    readElsewhere(ids: string[]): void {
      patchState(
        store,
        ids.length === 0
          ? updateAllEntities({ read: true }, notificationConfig)
          : updateEntities({ ids, changes: { read: true } }, notificationConfig),
      );
    },
    setPanelOpen(panelOpen: boolean): void {
      patchState(store, { panelOpen });
    },
  })),
  withHooks({
    onInit(store, hub = inject(FleetHubService)) {
      store.load();
      hub.notificationReceived$.pipe(takeUntilDestroyed()).subscribe((n) => store.received(n));
      hub.notificationsRead$.pipe(takeUntilDestroyed()).subscribe((ids) => store.readElsewhere(ids));
      hub.reconnected$.pipe(takeUntilDestroyed()).subscribe(() => store.load());
    },
  }),
);
