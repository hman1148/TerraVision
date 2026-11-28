import { DecimalPipe, PercentPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, effect, inject, input, output, signal, untracked } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { ButtonModule } from 'primeng/button';
import { InputNumberModule } from 'primeng/inputnumber';
import { MessageModule } from 'primeng/message';
import { ProgressBarModule } from 'primeng/progressbar';
import { SelectModule } from 'primeng/select';
import { SkeletonModule } from 'primeng/skeleton';
import { SliderModule } from 'primeng/slider';
import { ToggleSwitchModule } from 'primeng/toggleswitch';
import { TooltipModule } from 'primeng/tooltip';

import { CARGO_LABEL, INCIDENT_ICON, eta, mph, usd } from '../core/format';
import { CargoKind, ScenarioOverrides, ScenarioResult, SurfaceKind } from '../core/models';
import { ScenarioStore, ScenarioTarget } from '../state/scenario.store';

/**
 * Predicted incident for a truck (or a showcase corridor): the 3D clip from the Vulkan renderer,
 * the ranked crash mechanisms, the cost if it happens, and what-if controls.
 */
@Component({
  selector: 'tv-scenario-panel',
  changeDetection: ChangeDetectionStrategy.OnPush,
  providers: [ScenarioStore],
  imports: [
    DecimalPipe,
    PercentPipe,
    FormsModule,
    ButtonModule,
    InputNumberModule,
    MessageModule,
    ProgressBarModule,
    SelectModule,
    SkeletonModule,
    SliderModule,
    ToggleSwitchModule,
    TooltipModule,
  ],
  templateUrl: './scenario-panel.html',
  styleUrl: './scenario-panel.scss',
})
export class ScenarioPanel {
  readonly target = input.required<ScenarioTarget>();
  readonly autoRun = input(true);
  readonly predicted = output<ScenarioResult>();

  protected readonly store = inject(ScenarioStore);
  protected readonly usd = usd;
  protected readonly eta = eta;
  protected readonly mph = mph;
  protected readonly icon = INCIDENT_ICON;

  // What-if controls, seeded from the first prediction.
  protected readonly speedMph = signal(55);
  protected readonly headwayS = signal(3);
  protected readonly surface = signal<SurfaceKind>('dry');
  protected readonly cargo = signal<CargoKind>('dry_van');
  protected readonly cargoValue = signal(100_000);
  protected readonly engineBrake = signal(true);
  private seeded = false;

  protected readonly surfaces = [
    { label: 'Dry', value: 'dry' },
    { label: 'Wet', value: 'wet' },
    { label: 'Snow', value: 'snow' },
    { label: 'Ice', value: 'ice' },
  ];
  protected readonly cargos = Object.entries(CARGO_LABEL).map(([value, label]) => ({ value, label }));

  protected readonly result = this.store.result;
  protected readonly likely = computed(() => {
    const r = this.result();
    return r ? r.mostLikely.type !== 'none' && r.mostLikely.likelihood >= 0.02 : false;
  });
  protected readonly severityRows = computed(() => {
    const s = this.result()?.severity;
    if (!s) return [];
    return [
      { label: 'Fatality', value: s.pFatal, cls: 'fatal' },
      { label: 'Injury', value: s.pInjury, cls: 'injury' },
      { label: 'Property only', value: s.pPropertyOnly, cls: 'pdo' },
    ];
  });

  constructor() {
    // Run when the target changes (truck page navigation, library selection).
    effect(() => {
      const t = this.target();
      if (this.autoRun() && (t.vehicleId || t.corridorId)) {
        this.seeded = false;
        untracked(() => this.store.run({ target: t, overrides: null }));
      }
    });
    effect(() => {
      const r = this.result();
      if (!r) return;
      untracked(() => {
        this.predicted.emit(r);
        if (!this.seeded) {
          this.seeded = true;
          this.speedMph.set(Math.round(mph(r.input.driver.speedMps) ?? 55));
          this.headwayS.set(Math.round(r.input.driver.headwayS * 10) / 10);
          this.surface.set(r.input.conditions.surface);
          this.cargo.set(r.input.truck.cargo);
          this.cargoValue.set(r.input.truck.cargoValueUsd);
          this.engineBrake.set(r.input.driver.usesEngineBrake);
        }
      });
    });
  }

  protected runWhatIf(): void {
    const o: ScenarioOverrides = {
      driver: { speedMps: this.speedMph() * 0.44704, headwayS: this.headwayS(), usesEngineBrake: this.engineBrake() },
      conditions: { surface: this.surface() },
      truck: { cargo: this.cargo(), cargoValueUsd: this.cargoValue(), ...(this.cargo() === 'empty' ? { loadFraction: 0 } : {}) },
    };
    this.store.run({ target: this.target(), overrides: o });
  }

  protected reset(): void {
    this.seeded = false;
    this.store.run({ target: this.target(), overrides: null });
  }

  protected rerun(): void {
    this.store.run({ target: this.target(), overrides: this.store.overrides() });
  }
}
