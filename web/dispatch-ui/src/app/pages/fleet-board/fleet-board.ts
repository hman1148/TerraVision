import { DecimalPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, inject } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { Router, RouterLink } from '@angular/router';
import { ButtonModule } from 'primeng/button';
import { IconFieldModule } from 'primeng/iconfield';
import { InputIconModule } from 'primeng/inputicon';
import { InputTextModule } from 'primeng/inputtext';
import { MessageModule } from 'primeng/message';
import { SelectButtonModule } from 'primeng/selectbutton';
import { SkeletonModule } from 'primeng/skeleton';
import { TableModule } from 'primeng/table';

import { ago, featureLabel, mph } from '../../core/format';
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
    SelectButtonModule,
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

  protected readonly bandOptions = computed(() => {
    const c = this.store.bandCounts();
    return [
      { label: `All ${this.store.vehicles().length}`, value: 'All' },
      { label: `Critical ${c.Critical}`, value: 'Critical' },
      { label: `High ${c.High}`, value: 'High' },
      { label: `Moderate ${c.Moderate}`, value: 'Moderate' },
      { label: `Low ${c.Low}`, value: 'Low' },
    ];
  });

  /** One plain sentence instead of a row of KPI tiles. */
  protected readonly headline = computed(() => {
    const c = this.store.bandCounts();
    const n = this.store.vehicles().length;
    if (n === 0) return 'No trucks are reporting yet.';
    const urgent = c.Critical + c.High;
    if (urgent === 0) return `All ${n} trucks are at low or moderate risk.`;
    const parts = [];
    if (c.Critical) parts.push(`${c.Critical} critical`);
    if (c.High) parts.push(`${c.High} high`);
    return `${urgent} of ${n} trucks need attention: ${parts.join(' and ')}.`;
  });

  protected readonly mph = mph;
  protected readonly ago = ago;
  protected readonly featureLabel = featureLabel;

  protected setBand(value: RiskBand | 'All' | null): void {
    this.store.setBandFilter(value ?? 'All');
  }

  protected open(v: FleetVehicleSummary): void {
    this.router.navigate(['/vehicles', v.vehicleId]);
  }
}
