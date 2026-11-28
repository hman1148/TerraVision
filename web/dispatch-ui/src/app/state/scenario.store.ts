import { HttpErrorResponse } from '@angular/common/http';
import { computed, inject } from '@angular/core';
import { patchState, signalStore, withComputed, withMethods, withState } from '@ngrx/signals';
import { rxMethod } from '@ngrx/signals/rxjs-interop';
import { EMPTY, catchError, pipe, switchMap, takeWhile, tap, timer } from 'rxjs';

import { ApiService } from '../core/api.service';
import { RenderStatus, ScenarioOverrides, ScenarioResult } from '../core/models';

export interface ScenarioTarget {
  vehicleId?: string;
  corridorId?: string;
  /** A ready-made /predict request (e.g. a road-ahead hazard's scene); what-ifs merge into it. */
  baseRequest?: Record<string, unknown>;
}

const IN_PROGRESS = ['queued', 'rendering_preview', 'preview_ready', 'rendering'];

interface ScenarioState {
  target: ScenarioTarget | null;
  result: ScenarioResult | null;
  baseline: ScenarioResult | null;   // first prediction, so what-ifs can be compared with it
  overrides: ScenarioOverrides | null;
  render: RenderStatus | null;
  loading: boolean;
  error: string | null;
}

/**
 * One scenario prediction and its 3D render. Provided per panel, so the truck page and the scenario
 * library each have their own. Rendering runs on the scenario service; this store polls its status.
 */
export const ScenarioStore = signalStore(
  withState<ScenarioState>({ target: null, result: null, baseline: null, overrides: null, render: null, loading: false, error: null }),
  withComputed((store) => ({
    clipUrl: computed(() => (store.render()?.status === 'done' ? store.render()!.clipUrl ?? null : null)),
    posterUrl: computed(() => (store.render()?.status === 'done' ? store.render()!.posterUrl ?? null : null)),
    rendering: computed(() => IN_PROGRESS.includes(store.render()?.status ?? '')),
    /** Low-resolution preview, shown while the full-quality clip is still rendering. */
    previewUrl: computed(() => (store.render()?.status !== 'done' ? store.render()?.previewUrl ?? null : null)),
    previewPosterUrl: computed(() => store.render()?.previewPosterUrl ?? null),
    isWhatIf: computed(() => store.overrides() !== null),
    exposureDelta: computed(() => {
      const r = store.result(), b = store.baseline();
      return r && b && r !== b ? r.cost.expectedCarrierExposure - b.cost.expectedCarrierExposure : null;
    }),
  })),
  withMethods((store, api = inject(ApiService)) => {
    const pollRender = rxMethod<string>(
      pipe(
        switchMap((key) =>
          timer(1500, 2000).pipe(
            switchMap(() => api.renderStatus(key).pipe(catchError(() => EMPTY))),
            tap((render) => patchState(store, { render })),
            takeWhile((r) => IN_PROGRESS.includes(r.status), true),
          ),
        ),
      ),
    );

    const describe = (err: HttpErrorResponse): string => {
      if (err.status === 409) return err.error?.error ?? 'This truck is not on a modeled corridor yet.';
      if (err.status === 503) return 'The 3D scenario service is not configured on the API (Terravision:Scenario:Endpoint).';
      if (err.status === 404) return 'This truck has not reported a position yet.';
      return 'Could not reach the scenario service. Check that tv-scenario-server is running.';
    };

    return {
      run: rxMethod<{ target: ScenarioTarget; overrides: ScenarioOverrides | null }>(
        pipe(
          tap(({ target, overrides }) => patchState(store, { target, overrides, loading: true, error: null })),
          switchMap(({ target, overrides }) => {
            const call = target.vehicleId
              ? api.vehicleScenario(target.vehicleId, overrides)
              : target.baseRequest
                ? api.scenarioFromRequest(target.baseRequest, overrides)
                : api.corridorScenario(target.corridorId!, overrides);
            return call.pipe(
              tap((result) => {
                patchState(store, (s) => ({
                  result,
                  baseline: overrides === null || !s.baseline ? result : s.baseline,
                  render: result.render ?? null,
                  loading: false,
                }));
                if (result.render && result.render.status !== 'done' && result.render.status !== 'failed') pollRender(result.render.key);
              }),
              catchError((err: HttpErrorResponse) => {
                patchState(store, { loading: false, error: describe(err) });
                return EMPTY;
              }),
            );
          }),
        ),
      ),
    };
  }),
);
