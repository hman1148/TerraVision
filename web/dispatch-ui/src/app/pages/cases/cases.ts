import { DatePipe, DecimalPipe, JsonPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, inject, input, signal } from '@angular/core';
import { rxResource, takeUntilDestroyed } from '@angular/core/rxjs-interop';
import { FormsModule } from '@angular/forms';
import { Router, RouterLink } from '@angular/router';
import { MessageService } from 'primeng/api';
import { ButtonModule } from 'primeng/button';
import { InputNumberModule } from 'primeng/inputnumber';
import { InputTextModule } from 'primeng/inputtext';
import { MessageModule } from 'primeng/message';
import { SelectModule } from 'primeng/select';
import { SelectButtonModule } from 'primeng/selectbutton';
import { SkeletonModule } from 'primeng/skeleton';
import { TagModule } from 'primeng/tag';
import { TextareaModule } from 'primeng/textarea';
import { of } from 'rxjs';

import { ApiService } from '../../core/api.service';
import { FleetHubService } from '../../core/fleet-hub.service';
import { CASE_ACTION_LABEL, MECHANISM_LABEL, likelihoodColor, usd } from '../../core/format';
import { CaseAction, CaseSummary, EvidenceKind, MechanismKind } from '../../core/models';

const KIND: Record<EvidenceKind, { label: string; icon: string }> = {
  pre_trip_assessment: { label: 'Pre-trip assessment', icon: 'pi pi-map' },
  prediction_issued: { label: 'Warning issued', icon: 'pi pi-exclamation-triangle' },
  notification_delivered: { label: 'Dispatcher notified', icon: 'pi pi-inbox' },
  dispatcher_acknowledged: { label: 'Acknowledged', icon: 'pi pi-eye' },
  dispatcher_action: { label: 'Action taken', icon: 'pi pi-send' },
  residual_risk_assessed: { label: 'Risk after the action', icon: 'pi pi-chart-line' },
  outcome_recorded: { label: 'Outcome', icon: 'pi pi-flag' },
};

const STATUS_SEVERITY: Record<CaseSummary['status'], 'danger' | 'warn' | 'info' | 'success'> = {
  open: 'danger',
  acknowledged: 'warn',
  actioned: 'info',
  closed: 'success',
};

/**
 * Cases: every warning (live or pre-trip) and everything that followed it, from the hash-chained
 * evidence ledger. What Terravision predicted, when dispatch saw it, what they did, the risk after,
 * and what happened. Exportable as a verifiable packet for claims review or counsel.
 */
@Component({
  selector: 'tv-cases',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [
    DatePipe,
    DecimalPipe,
    JsonPipe,
    FormsModule,
    RouterLink,
    ButtonModule,
    InputNumberModule,
    InputTextModule,
    MessageModule,
    SelectModule,
    SelectButtonModule,
    SkeletonModule,
    TagModule,
    TextareaModule,
  ],
  template: `
    <section class="page">
      <header class="head">
        <div>
          <h1>Cases</h1>
          <p class="muted">Each warning and what dispatch did about it, in a tamper-evident record.</p>
        </div>
        @if (verify.value(); as v) {
          <p class="ledger" [class.bad]="!v.ok" role="status">
            <i [class]="v.ok ? 'pi pi-lock' : 'pi pi-exclamation-circle'" aria-hidden="true"></i>
            @if (v.ok) {
              Ledger intact: {{ v.count }} entries, head <code>{{ v.headHash.slice(0, 12) }}</code>
            } @else {
              Ledger chain broken at entry {{ v.brokenAtSeq }}: {{ v.reason }}
            }
          </p>
        }
      </header>

      <div class="layout">
        <nav class="panel list" aria-label="Cases">
          <p-selectbutton [options]="filters" optionLabel="label" optionValue="value" [ngModel]="filter()" (ngModelChange)="filter.set($event ?? 'all')" [allowEmpty]="false" size="small" />
          @if (!cases.value()) {
            <p-skeleton height="12rem" />
          }
          @for (c of filtered(); track c.caseId) {
            <a class="case" [routerLink]="['/cases', c.caseId]" [class.active]="c.caseId === caseId()" [attr.aria-current]="c.caseId === caseId() ? 'page' : null">
              <span class="top">
                <strong>{{ c.vehicleId }}</strong>
                <p-tag [value]="c.status" [severity]="statusSeverity[c.status]" />
              </span>
              <span class="title">{{ c.title }}</span>
              <span class="muted small num">
                {{ c.openedAt | date: 'MMM d, HH:mm' }}
                @if (c.likelihood) { &middot; <span [style.color]="color(c.likelihood)">{{ c.likelihood * 100 | number: '1.0-0' }}% {{ mech[c.mechanism ?? 'none'] }}</span> }
                @else { &middot; no hazards above threshold }
              </span>
            </a>
          } @empty {
            @if (cases.value()) {
              <p class="muted empty">No cases yet. A case opens when a road-ahead warning goes to the inbox or a trip is assessed.</p>
            }
          }
        </nav>

        <div class="detail">
          @if (!caseId()) {
            <div class="panel blank"><i class="pi pi-folder-open" aria-hidden="true"></i><p>Choose a case to see its timeline.</p></div>
          } @else if (detail.error()) {
            <p-message severity="warn">That case doesn't exist.</p-message>
          } @else if (detail.value(); as d) {
            @let s = d.summary;
            <section class="panel summary">
              <div>
                <p class="muted small">{{ d.caseId }}</p>
                <h2>{{ s?.title }}</h2>
                <p class="muted">
                  <a [routerLink]="['/vehicles', s?.vehicleId]">{{ s?.vehicleId }}</a> &middot; opened {{ s?.openedAt | date: 'MMM d, HH:mm:ss' }}
                </p>
              </div>
              <div class="facts num">
                @if (s?.likelihood != null) {
                  <div><span class="muted small">Likelihood</span><strong [style.color]="color(s?.likelihood)">{{ (s?.likelihood ?? 0) * 100 | number: '1.0-0' }}%</strong></div>
                }
                @if (s?.expectedCostUsd != null) {
                  <div><span class="muted small">Expected exposure</span><strong>{{ money(s?.expectedCostUsd) }}</strong></div>
                }
                <a class="link-btn" [href]="packetUrl()" [attr.download]="caseId() + '.json'"><i class="pi pi-download" aria-hidden="true"></i> Evidence packet</a>
              </div>
            </section>

            <ol class="timeline" aria-label="Case timeline">
              @for (e of d.entries; track e.seq) {
                <li [class]="'entry ' + e.kind">
                  <span class="icon" aria-hidden="true"><i [class]="kind[e.kind].icon"></i></span>
                  <div class="body">
                    <p class="meta muted small num">{{ e.at | date: 'MMM d, HH:mm:ss' }} &middot; {{ kind[e.kind].label }} &middot; {{ e.actor }}</p>
                    <p class="summary-text">{{ e.summary }}</p>
                    @if (e.kind === 'residual_risk_assessed') {
                      <p class="delta num">
                        <span [style.color]="color(e.data['likelihoodBefore'])">{{ (e.data['likelihoodBefore'] ?? 0) * 100 | number: '1.0-0' }}%</span>
                        <i class="pi pi-arrow-right" aria-hidden="true"></i>
                        <span [style.color]="color(e.data['likelihoodAfter'])">{{ (e.data['likelihoodAfter'] ?? 0) * 100 | number: '1.0-0' }}%</span>
                        <span class="muted">expected exposure {{ money(e.data['expectedCarrierExposureBeforeUsd']) }} &rarr; {{ money(e.data['expectedCarrierExposureAfterUsd']) }}</span>
                      </p>
                    }
                    @if (e.data['advice']?.actions?.length) {
                      <ul class="advice">
                        @for (a of e.data['advice'].actions; track $index) { <li>{{ a }}</li> }
                      </ul>
                    }
                    <details>
                      <summary class="muted small">Recorded data and hash</summary>
                      <pre>{{ e.data | json }}</pre>
                      <p class="hash muted small">hash {{ e.hash }}<br />prev {{ e.prevHash }}</p>
                    </details>
                  </div>
                </li>
              }
            </ol>

            @if (s?.status !== 'closed') {
              <section class="panel act" aria-label="Respond">
                <h2>Respond</h2>
                <div class="field">
                  <label for="user">Your name</label>
                  <input pInputText id="user" [(ngModel)]="user" autocomplete="name" />
                </div>
                @if (s?.status === 'open') {
                  <p-button label="Acknowledge" icon="pi pi-eye" [outlined]="true" (onClick)="acknowledge()" [disabled]="!user.trim()" />
                }
                <div class="action-row">
                  <div class="field">
                    <label for="action">What did you tell the driver?</label>
                    <p-select inputId="action" [options]="actionOptions" optionLabel="label" optionValue="value" [(ngModel)]="action" appendTo="body" />
                  </div>
                  @if (action === 'slow_down') {
                    <div class="field">
                      <label for="spd">Hold at or below</label>
                      <p-inputnumber inputId="spd" [(ngModel)]="speedMph" suffix=" mph" [min]="10" [max]="70" [showButtons]="true" />
                    </div>
                  }
                  @if (action === 'reroute') {
                    <div class="field">
                      <label for="rr">New route</label>
                      <p-select inputId="rr" [options]="routeOptions()" optionLabel="label" optionValue="value" [(ngModel)]="rerouteTo" appendTo="body" />
                    </div>
                  }
                </div>
                <div class="field">
                  <label for="note">Note</label>
                  <textarea pTextarea id="note" rows="2" [(ngModel)]="note"></textarea>
                </div>
                <p-button label="Record action" icon="pi pi-send" (onClick)="recordAction()" [loading]="busy()" [disabled]="!user.trim()" />

                <h3>Outcome</h3>
                <div class="action-row">
                  <p-selectbutton [options]="outcomeOptions" optionLabel="label" optionValue="value" [(ngModel)]="outcome" [allowEmpty]="false" />
                  <p-button label="Close case with outcome" icon="pi pi-flag" severity="secondary" [outlined]="true" (onClick)="recordOutcome(s?.vehicleId ?? '', s?.mechanism ?? null)" [disabled]="!user.trim()" />
                </div>
                <p class="muted small">Outcomes resolve the prediction for calibration: a near miss or worse counts as "it happened".</p>
              </section>
            }
          } @else {
            <p-skeleton height="20rem" />
          }
        </div>
      </div>
    </section>
  `,
  styles: `
    .head {
      display: flex;
      justify-content: space-between;
      align-items: flex-start;
      gap: 1rem;
      margin-bottom: 1.25rem;
    }
    h1 {
      font-size: var(--tv-step-3);
    }
    .head p {
      margin: 0.5rem 0 0;
    }
    .ledger {
      display: flex;
      align-items: center;
      gap: 0.45rem;
      padding: 0.45rem 0.75rem;
      border-radius: 6px;
      border: 1px solid var(--tv-line);
      background: var(--tv-panel);
      font-size: var(--tv-step--1);
    }
    .ledger i {
      color: #2f9e6e;
    }
    .ledger.bad {
      border-color: var(--tv-critical);
    }
    .ledger.bad i {
      color: var(--tv-critical);
    }
    h2 {
      font-size: var(--tv-step-1);
    }
    h3 {
      font-size: var(--tv-step-0);
      margin-top: 0.5rem;
    }
    .layout {
      display: grid;
      grid-template-columns: 22rem minmax(0, 1fr);
      gap: 1rem;
      align-items: start;
    }
    .list {
      padding: 0.75rem;
      display: grid;
      gap: 0.5rem;
    }
    .case {
      display: grid;
      gap: 0.2rem;
      padding: 0.65rem 0.75rem;
      border: 1px solid var(--tv-line);
      border-radius: 6px;
      text-decoration: none;
      color: inherit;
    }
    .case.active {
      border-color: var(--p-primary-color);
      box-shadow: inset 3px 0 0 var(--p-primary-color);
    }
    .case .top {
      display: flex;
      justify-content: space-between;
      align-items: center;
    }
    .case .title {
      font-size: var(--tv-step--1);
      display: -webkit-box;
      -webkit-line-clamp: 2;
      -webkit-box-orient: vertical;
      overflow: hidden;
    }
    .small {
      font-size: var(--tv-step--1);
    }
    .empty {
      margin: 0;
    }
    .detail {
      display: grid;
      gap: 1rem;
      min-width: 0;
    }
    .blank {
      padding: 1.25rem;
      display: flex;
      gap: 0.75rem;
      align-items: center;
    }
    .blank p {
      margin: 0;
    }
    .summary {
      padding: 1rem;
      display: flex;
      justify-content: space-between;
      gap: 1rem;
    }
    .summary p {
      margin: 0.2rem 0 0;
    }
    .facts {
      display: flex;
      gap: 1.25rem;
      align-items: center;
    }
    .facts div {
      display: grid;
      text-align: right;
    }
    .facts strong {
      font-size: var(--tv-step-2);
    }
    .timeline {
      list-style: none;
      margin: 0;
      padding: 0;
      display: grid;
    }
    .entry {
      display: grid;
      grid-template-columns: 2.25rem 1fr;
      gap: 0.75rem;
      position: relative;
      padding-bottom: 1rem;
    }
    .entry::before {
      content: '';
      position: absolute;
      left: 1.08rem;
      top: 2.1rem;
      bottom: 0;
      width: 2px;
      background: var(--tv-line);
    }
    .entry:last-child::before {
      display: none;
    }
    .icon {
      width: 2.2rem;
      height: 2.2rem;
      border-radius: 50%;
      display: grid;
      place-items: center;
      background: var(--tv-panel);
      border: 2px solid var(--tv-line);
      color: var(--tv-muted);
    }
    .prediction_issued .icon,
    .pre_trip_assessment .icon {
      border-color: var(--tv-critical);
      color: var(--tv-critical);
    }
    .dispatcher_action .icon,
    .dispatcher_acknowledged .icon {
      border-color: var(--p-primary-color);
      color: var(--p-primary-color);
    }
    .residual_risk_assessed .icon,
    .outcome_recorded .icon {
      border-color: #2f9e6e;
      color: #2f9e6e;
    }
    .body {
      background: var(--tv-panel);
      border: 1px solid var(--tv-line);
      border-radius: 6px;
      padding: 0.6rem 0.8rem;
      min-width: 0;
    }
    .meta,
    .summary-text {
      margin: 0;
    }
    .summary-text {
      margin-top: 0.15rem;
    }
    .delta {
      display: flex;
      gap: 0.5rem;
      align-items: center;
      font-weight: 700;
      margin: 0.35rem 0 0;
      flex-wrap: wrap;
    }
    .delta .muted {
      font-weight: 400;
      font-size: var(--tv-step--1);
    }
    .advice {
      margin: 0.35rem 0 0;
      padding-left: 1.1rem;
      font-size: var(--tv-step--1);
    }
    details {
      margin-top: 0.35rem;
    }
    summary {
      cursor: pointer;
    }
    pre {
      font-size: 11px;
      max-height: 16rem;
      overflow: auto;
      background: var(--tv-bg);
      padding: 0.5rem;
      border-radius: 4px;
    }
    .hash {
      word-break: break-all;
      font-family: ui-monospace, monospace;
    }
    .act {
      padding: 1rem;
      display: grid;
      gap: 0.75rem;
    }
    .field {
      display: grid;
      gap: 0.3rem;
    }
    .field label {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
    }
    .action-row {
      display: flex;
      flex-wrap: wrap;
      gap: 0.75rem;
      align-items: flex-end;
    }
    @media (max-width: 900px) {
      .layout {
        grid-template-columns: 1fr;
      }
      .summary,
      .head {
        flex-direction: column;
      }
    }
  `,
})
export class Cases {
  private readonly api = inject(ApiService);
  private readonly hub = inject(FleetHubService);
  private readonly toast = inject(MessageService);
  private readonly router = inject(Router);

  /** Route parameter (withComponentInputBinding). */
  readonly caseIdParam = input<string | undefined>(undefined, { alias: 'caseId' });
  readonly caseId = computed(() => this.caseIdParam() ?? null);

  readonly kind = KIND;
  readonly mech = MECHANISM_LABEL;
  readonly statusSeverity = STATUS_SEVERITY;
  readonly color = likelihoodColor;
  readonly money = usd;
  readonly filters = [
    { label: 'All', value: 'all' },
    { label: 'Open', value: 'open' },
    { label: 'Closed', value: 'closed' },
  ];
  readonly actionOptions = Object.entries(CASE_ACTION_LABEL).map(([value, label]) => ({ value, label }));
  readonly outcomeOptions = [
    { label: 'Nothing happened', value: 'none' },
    { label: 'Near miss', value: 'near_miss' },
    { label: 'Incident', value: 'incident' },
  ];

  readonly filter = signal<'all' | 'open' | 'closed'>('all');
  readonly busy = signal(false);
  private readonly tick = signal(0);

  user = '';
  action: CaseAction = 'slow_down';
  speedMph = 40;
  rerouteTo: string | null = null;
  note = '';
  outcome: 'none' | 'near_miss' | 'incident' = 'none';

  readonly cases = rxResource({ params: () => this.tick(), stream: () => this.api.cases() });
  readonly filtered = computed(() =>
    (this.cases.value() ?? []).filter((c) => this.filter() === 'all' || (this.filter() === 'closed' ? c.status === 'closed' : c.status !== 'closed')),
  );
  readonly detail = rxResource({
    params: () => ({ id: this.caseId(), t: this.tick() }),
    stream: ({ params }) => (params.id ? this.api.caseDetail(params.id) : of(null)),
  });
  readonly verify = rxResource({ params: () => this.tick(), stream: () => this.api.verifyEvidence() });
  readonly routes = rxResource({ stream: () => this.api.routes() });
  readonly routeOptions = computed(() => (this.routes.value() ?? []).map((r) => ({ label: r.name, value: r.id })));
  readonly packetUrl = computed(() => (this.caseId() ? this.api.casePacketUrl(this.caseId()!) : ''));

  constructor() {
    this.hub.caseUpdated$.pipe(takeUntilDestroyed()).subscribe(() => this.tick.update((t) => t + 1));
  }

  acknowledge() {
    const id = this.caseId();
    if (!id) return;
    this.api.acknowledgeCase(id, this.user.trim(), this.note || null).subscribe(() => this.tick.update((t) => t + 1));
  }

  recordAction() {
    const id = this.caseId();
    if (!id) return;
    this.busy.set(true);
    this.api
      .caseAction(id, {
        user: this.user.trim(),
        action: this.action,
        note: this.note || null,
        speedMph: this.action === 'slow_down' ? this.speedMph : null,
        engineBrake: this.action === 'engine_brake' ? true : null,
        routeId: this.action === 'reroute' ? this.rerouteTo : null,
      })
      .subscribe({
        next: (r) => {
          this.busy.set(false);
          this.note = '';
          this.tick.update((t) => t + 1);
          const d = r.residual?.data;
          this.toast.add({
            severity: 'success',
            summary: 'Action recorded',
            detail: d ? `Risk on that stretch: ${Math.round((d['likelihoodBefore'] ?? 0) * 100)}% → ${Math.round((d['likelihoodAfter'] ?? 0) * 100)}%` : 'Added to the case.',
            life: 5000,
          });
        },
        error: (e) => {
          this.busy.set(false);
          this.toast.add({ severity: 'error', summary: 'Not recorded', detail: e.error?.error ?? 'The API rejected the action.', life: 5000 });
        },
      });
  }

  recordOutcome(vehicleId: string, mechanism: MechanismKind | null) {
    const id = this.caseId();
    if (!id || !vehicleId) return;
    this.api
      .recordOutcome({ vehicleId, kind: this.outcome, mechanism: this.outcome === 'none' ? null : mechanism, caseId: id, source: this.user.trim(), note: this.note || null })
      .subscribe(() => this.tick.update((t) => t + 1));
  }
}
