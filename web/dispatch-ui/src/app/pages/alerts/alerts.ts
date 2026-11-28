import { DatePipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, inject, signal } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { RouterLink } from '@angular/router';
import { ButtonModule } from 'primeng/button';
import { DialogModule } from 'primeng/dialog';
import { InputTextModule } from 'primeng/inputtext';
import { MessageModule } from 'primeng/message';
import { SelectButtonModule } from 'primeng/selectbutton';
import { TableModule } from 'primeng/table';
import { TextareaModule } from 'primeng/textarea';

import { ago, featureLabel } from '../../core/format';
import { AlertRecord, AlertStatus } from '../../core/models';
import { ScorePlate } from '../../shared/score-plate';
import { AlertsStore } from '../../state/alerts.store';

const USER_KEY = 'tv.dispatcher';

@Component({
  selector: 'tv-alerts',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [
    DatePipe,
    FormsModule,
    RouterLink,
    ButtonModule,
    DialogModule,
    InputTextModule,
    MessageModule,
    SelectButtonModule,
    TableModule,
    TextareaModule,
    ScorePlate,
  ],
  template: `
    <section class="page">
      <header class="head">
        <h1>{{ store.openCount() === 0 ? 'No open alerts' : store.openCount() + ' open ' + (store.openCount() === 1 ? 'alert' : 'alerts') }}</h1>
        <p class="muted">An alert is raised when a truck moves up into high or critical risk. Acknowledge it once someone has acted.</p>
      </header>

      <p-selectbutton
        [options]="statusOptions"
        [ngModel]="store.statusFilter()"
        (ngModelChange)="store.setStatusFilter($event ?? 'Open')"
        optionLabel="label"
        optionValue="value"
        [allowEmpty]="false"
        styleClass="filter"
      />

      @if (store.error()) {
        <p-message severity="error">{{ store.error()! }}</p-message>
      }

      <div class="panel">
        <p-table [value]="store.filtered()" dataKey="alert.id" [rowHover]="true" [tableStyle]="{ 'min-width': '52rem' }">
          <ng-template #header>
            <tr>
              <th scope="col" style="width: 5rem">Score</th>
              <th scope="col">Truck</th>
              <th scope="col">Change</th>
              <th scope="col">Main reasons</th>
              <th scope="col">Raised</th>
              <th scope="col">Status</th>
              <th scope="col"><span class="sr-only">Actions</span></th>
            </tr>
          </ng-template>
          <ng-template #body let-a>
            <tr [class.done]="a.status === 'Acknowledged'">
              <td><tv-score-plate [score]="a.alert.score" [band]="a.alert.band" /></td>
              <td><a class="truck" [routerLink]="['/vehicles', a.alert.vehicleId]">{{ a.alert.vehicleId }}</a></td>
              <td>{{ a.alert.previousBand }} to <strong>{{ a.alert.band }}</strong></td>
              <td class="why">
                @for (d of a.alert.topDrivers; track d.feature; let last = $last) {
                  {{ label(d.feature) }}{{ last ? '' : ', ' }}
                }
              </td>
              <td class="num" [title]="a.alert.raisedAt | date: 'medium'">{{ ago(a.alert.raisedAt) }}</td>
              <td>
                @if (a.status === 'Open') {
                  <strong class="open">Open</strong>
                } @else {
                  <span class="muted">Acknowledged by {{ a.acknowledgedBy }}</span>
                  @if (a.note) {
                    <div class="note">{{ a.note }}</div>
                  }
                }
              </td>
              <td class="actions">
                @if (a.status === 'Open') {
                  <p-button
                    label="Acknowledge"
                    size="small"
                    [loading]="store.acknowledging() === a.alert.id"
                    (onClick)="startAck(a)"
                  />
                }
              </td>
            </tr>
          </ng-template>
          <ng-template #emptymessage>
            <tr>
              <td colspan="7" class="empty">
                {{ store.statusFilter() === 'Open' ? 'Nothing needs attention right now.' : 'No alerts in this view.' }}
              </td>
            </tr>
          </ng-template>
        </p-table>
      </div>
    </section>

    <p-dialog
      [visible]="acking() !== null"
      (visibleChange)="!$event && acking.set(null)"
      [modal]="true"
      [style]="{ width: 'min(30rem, 94vw)' }"
      [header]="'Acknowledge ' + (acking()?.alert?.vehicleId ?? '')"
    >
      <form class="ack" (ngSubmit)="confirmAck()">
        <label for="ackUser">Your name</label>
        <input pInputText id="ackUser" name="user" [(ngModel)]="user" required autocomplete="name" />
        <label for="ackNote">What was done (optional)</label>
        <textarea pTextarea id="ackNote" name="note" rows="3" [(ngModel)]="note" placeholder="Called the driver, scheduled coaching"></textarea>
        <div class="buttons">
          <p-button label="Cancel" severity="secondary" [text]="true" type="button" (onClick)="acking.set(null)" />
          <p-button label="Acknowledge" type="submit" [disabled]="!user.trim()" />
        </div>
      </form>
    </p-dialog>
  `,
  styles: `
    .head {
      margin-bottom: 1.25rem;
    }
    h1 {
      font-size: var(--tv-step-3);
    }
    .head p {
      margin: 0.5rem 0 0;
      max-width: 70ch;
    }
    :host ::ng-deep .filter {
      margin-bottom: 1rem;
    }
    .panel {
      overflow: hidden;
    }
    .truck {
      font-weight: 700;
      text-decoration: none;
    }
    .why {
      max-width: 24rem;
    }
    .open {
      color: var(--tv-critical);
    }
    tr.done td {
      color: var(--tv-muted);
    }
    .note {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
      max-width: 20rem;
    }
    .actions {
      text-align: right;
    }
    .empty {
      padding: 2.5rem 1rem;
      text-align: center;
      color: var(--tv-muted);
    }
    .ack {
      display: grid;
      gap: 0.5rem;
    }
    .ack label {
      font-weight: 600;
      margin-top: 0.5rem;
    }
    .buttons {
      display: flex;
      justify-content: flex-end;
      gap: 0.5rem;
      margin-top: 1rem;
    }
    .sr-only {
      position: absolute;
      width: 1px;
      height: 1px;
      overflow: hidden;
      clip: rect(0 0 0 0);
    }
  `,
})
export class Alerts {
  protected readonly store = inject(AlertsStore);
  protected readonly acking = signal<AlertRecord | null>(null);
  protected user = readUser();
  protected note = '';

  protected readonly statusOptions: { label: string; value: AlertStatus | 'All' }[] = [
    { label: 'Open', value: 'Open' },
    { label: 'Acknowledged', value: 'Acknowledged' },
    { label: 'All', value: 'All' },
  ];
  protected readonly ago = ago;
  protected readonly label = featureLabel;

  protected startAck(a: AlertRecord): void {
    this.note = '';
    this.acking.set(a);
  }

  protected confirmAck(): void {
    const a = this.acking();
    const user = this.user.trim();
    if (!a || !user) return;
    try {
      localStorage.setItem(USER_KEY, user);
    } catch {
      /* not persisted; fine */
    }
    this.store.acknowledge({ id: a.alert.id, user, note: this.note.trim() || null });
    this.acking.set(null);
  }
}

function readUser(): string {
  try {
    return localStorage.getItem(USER_KEY) ?? '';
  } catch {
    return '';
  }
}
