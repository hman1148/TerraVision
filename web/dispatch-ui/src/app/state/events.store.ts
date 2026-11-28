import { computed, inject } from '@angular/core';
import { takeUntilDestroyed } from '@angular/core/rxjs-interop';
import { patchState, signalStore, withComputed, withHooks, withMethods, withState } from '@ngrx/signals';
import { rxMethod } from '@ngrx/signals/rxjs-interop';
import { EMPTY, catchError, pipe, switchMap, tap } from 'rxjs';

import { ApiService } from '../core/api.service';
import { EVENT_TYPES } from '../core/format';
import { FleetHubService } from '../core/fleet-hub.service';
import { SafetyEvent, SafetyEventType } from '../core/models';

const MAX_EVENTS = 10_000;

interface EventsState {
  events: SafetyEvent[];
  loading: boolean;
  error: string | null;
  types: SafetyEventType[];
  windowHours: number;
}

/** Fleet-wide safety events for the map. Time window is relative to the newest event, so replays work too. */
export const EventsStore = signalStore(
  { providedIn: 'root' },
  withState<EventsState>({ events: [], loading: false, error: null, types: [...EVENT_TYPES], windowHours: 12 }),
  withComputed((store) => {
    const newest = computed(() => store.events()[0]?.timestamp ?? null);
    return {
      newest,
      visible: computed(() => {
        const types = new Set(store.types());
        const n = newest();
        const from = n ? new Date(n).getTime() - store.windowHours() * 3_600_000 : 0;
        return store
          .events()
          .filter((e) => types.has(e.type) && e.latitude != null && new Date(e.timestamp).getTime() >= from);
      }),
      countsByType: computed(() => {
        const c = Object.fromEntries(EVENT_TYPES.map((t) => [t, 0])) as Record<SafetyEventType, number>;
        for (const e of store.events()) c[e.type]++;
        return c;
      }),
    };
  }),
  withMethods((store, api = inject(ApiService)) => ({
    load: rxMethod<void>(
      pipe(
        tap(() => patchState(store, { loading: true, error: null })),
        switchMap(() =>
          api.fleetEvents(undefined, MAX_EVENTS).pipe(
            tap((events) => patchState(store, { events, loading: false })),
            catchError(() => {
              patchState(store, { loading: false, error: 'Could not load events.' });
              return EMPTY;
            }),
          ),
        ),
      ),
    ),
    received(events: SafetyEvent[]): void {
      const merged = [...events].sort((a, b) => b.timestamp.localeCompare(a.timestamp));
      patchState(store, (s) => ({ events: [...merged, ...s.events].slice(0, MAX_EVENTS) }));
    },
    setTypes(types: SafetyEventType[]): void {
      patchState(store, { types });
    },
    setWindowHours(windowHours: number): void {
      patchState(store, { windowHours });
    },
  })),
  withHooks({
    onInit(store, hub = inject(FleetHubService)) {
      store.load();
      hub.eventsDetected$.pipe(takeUntilDestroyed()).subscribe((e) => store.received(e));
      hub.reconnected$.pipe(takeUntilDestroyed()).subscribe(() => store.load());
    },
  }),
);
