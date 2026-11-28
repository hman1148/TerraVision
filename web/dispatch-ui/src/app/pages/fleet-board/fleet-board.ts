import { DecimalPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, inject } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { Router, RouterLink } from '@angular/router';
import { ButtonModule } from 'primeng/button';
import { IconFieldModule } from 'primeng/iconfield';
import { InputIconModule } from 'primeng/inputicon';
import { InputTextModule } from 'primeng/inputtext';
import { MessageModule } from 'primeng/message';
import { SkeletonModule } from 'primeng/skeleton';
import { TableModule } from 'primeng/table';

import { BAND_ACTION, BAND_HINT, BANDS, ago, featureLabel, mph } from '../../core/format';
import { FleetVehicleSummary, RiskBand } from '../../core/models';
import { ScorePlate } from '../../shared/score-plate';
import { FleetStore } from '../../state/fleet.store';

@Component({
  selector: 'tv-fleet-board',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [
    DecimalPipe,
    FormsModule,
    RouterLink,
    ButtonModule,
    IconFieldModule,
    InputIconModule,
    InputTextModule,
    MessageModule,
    SkeletonModule,
    TableModule,
    ScorePlate,
  ],
  templateUrl: './fleet-board.html',
  styleUrl: './fleet-board.scss',
})
export class FleetBoard {
  protected readonly store = inject(FleetStore);
  private readonly router = inject(Router);

  protected readonly action = BAND_ACTION;

  protected readonly levels = computed(() => {
    const c = this.store.bandCounts();
    return BANDS.map((band) => ({ band, action: BAND_ACTION[band], hint: BAND_HINT[band], count: c[band] }));
  });

  /** One plain sentence instead of a row of KPI tiles. */
  protected readonly headline = computed(() => {
    const c = this.store.bandCounts();
    const n = this.store.vehicles().length;
    if (n === 0) return 'No trucks are reporting yet.';
    if (c.Critical + c.High === 0) return `All ${n} trucks look fine right now.`;
    const parts = [];
    if (c.Critical) parts.push(`${c.Critical} ${c.Critical === 1 ? 'needs' : 'need'} you now`);
    if (c.High) parts.push(`${c.High} should be checked soon`);
    return `${c.Critical + c.High} of ${n} trucks need attention: ${parts.join(', ')}.`;
  });

  protected readonly mph = mph;
  protected readonly ago = ago;
  protected readonly featureLabel = featureLabel;

  protected setBand(value: RiskBand | 'All'): void {
    this.store.setBandFilter(value);
  }

  protected toggleBand(band: RiskBand): void {
    this.setBand(this.store.bandFilter() === band ? 'All' : band);
  }

  protected clearFilters(): void {
    this.store.setBandFilter('All');
    this.store.setSearch('');
  }

  protected open(v: FleetVehicleSummary): void {
    this.router.navigate(['/vehicles', v.vehicleId]);
  }
}
