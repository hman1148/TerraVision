import { computed, inject } from '@angular/core';
import { takeUntilDestroyed } from '@angular/core/rxjs-interop';
import { patchState, signalStore, withComputed, withHooks, withMethods, withState } from '@ngrx/signals';
import { rxMethod } from '@ngrx/signals/rxjs-interop';
import { EMPTY, Subject, catchError, debounceTime, filter, forkJoin, pipe, switchMap, tap } from 'rxjs';

import { ApiService } from '../core/api.service';
import { FleetHubService } from '../core/fleet-hub.service';
import { RiskAssessment, SafetyEvent, ScorePoint, StoredFrame, TrackPoint } from '../core/models';

interface VehicleDetailState {
  vehicleId: string | null;
  assessment: RiskAssessment | null;
  history: ScorePoint[];
  events: SafetyEvent[];
  track: TrackPoint[];
  frames: StoredFrame[];
  loading: boolean;
  notFound: boolean;
  error: string | null;
}

const initial: VehicleDetailState = {
  vehicleId: null,
  assessment: null,
  history: [],
  events: [],
  track: [],
  frames: [],
  loading: false,
  notFound: false,
  error: null,
};

/**
 * Per-page store for one truck (provided by the detail component, so it is created and destroyed
 * with the page). Live pushes for this truck trigger a debounced refresh of score, history and track.
 */
export const VehicleDetailStore = signalStore(
  withState<VehicleDetailState>(initial),
  withComputed((store) => ({
    currentEvents: computed(() => store.events().slice(0, 200)),
    latestFrame: computed(() => store.frames()[0] ?? null),
  })),
  withMethods((store, api = inject(ApiService)) => {
    const fetchAll = (id: string, quiet: boolean) => {
      if (!quiet) patchState(store, { ...initial, vehicleId: id, loading: true });
      return forkJoin({
        assessment: api.assessment(id),
        history: api.history(id, 12, 15),
        events: api.events(id),
        track: api.track(id, 30),
        frames: api.frames(id),
      }).pipe(
        tap((r) => patchState(store, { ...r, loading: false, notFound: false, error: null })),
        catchError((err) => {
          patchState(store, {
            loading: false,
            notFound: err?.status === 404,
            error: err?.status === 404 ? null : 'Could not load this truck.',
          });
          return EMPTY;
        }),
      );
    };
    return {
      load: rxMethod<string>(pipe(switchMap((id) => fetchAll(id, false)))),
      refresh: rxMethod<void>(
        pipe(
          filter(() => store.vehicleId() !== null),
          switchMap(() => fetchAll(store.vehicleId()!, true)),
        ),
      ),
      frameReceived(frame: StoredFrame): void {
        patchState(store, (s) => ({ frames: [frame, ...s.frames].slice(0, 25) }));
      },
    };
  }),
  withHooks({
    onInit(store, hub = inject(FleetHubService)) {
      const mine = <T extends { vehicleId: string }>(x: T) => x.vehicleId === store.vehicleId();
      const changed = new Subject<void>();
      changed.pipe(debounceTime(1500), takeUntilDestroyed()).subscribe(() => store.refresh());

      hub.assessmentUpdated$.pipe(filter(mine), takeUntilDestroyed()).subscribe(() => changed.next());
      hub.eventsDetected$
        .pipe(filter((evs) => evs.some(mine)), takeUntilDestroyed())
        .subscribe(() => changed.next());
      hub.frameAnalyzed$.pipe(filter(mine), takeUntilDestroyed()).subscribe((f) => store.frameReceived(f));
    },
  }),
);
