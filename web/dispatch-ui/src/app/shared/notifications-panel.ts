import { DatePipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, inject, signal } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { Router } from '@angular/router';
import { ButtonModule } from 'primeng/button';
import { DrawerModule } from 'primeng/drawer';
import { SelectButtonModule } from 'primeng/selectbutton';

import { ago } from '../core/format';
import { DispatchNotification } from '../core/models';
import { NotificationsStore } from '../state/notifications.store';

/**
 * Slide-in inbox for dispatcher notifications from Kafka. Opening an item marks it read and
 * follows its link (a truck page, or an external page in a new tab).
 */
@Component({
  selector: 'tv-notifications-panel',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [DatePipe, FormsModule, ButtonModule, DrawerModule, SelectButtonModule],
  template: `
    <p-drawer
      [visible]="store.panelOpen()"
      (visibleChange)="store.setPanelOpen($event)"
      position="right"
      [modal]="true"
      [blockScroll]="true"
      styleClass="tv-notifications"
      [style]="{ width: 'min(26rem, 100vw)' }"
    >
      <ng-template #header>
        <div class="head">
          <h2>Notifications</h2>
          <span class="muted num">{{ store.unreadCount() ? store.unreadCount() + ' unread' : 'All read' }}</span>
        </div>
      </ng-template>

      <div class="controls">
        <p-selectbutton
          [options]="views"
          [ngModel]="view()"
          (ngModelChange)="view.set($event ?? 'all')"
          optionLabel="label"
          optionValue="value"
          [allowEmpty]="false"
          size="small"
        />
        <p-button
          label="Mark all read"
          [text]="true"
          size="small"
          [disabled]="store.unreadCount() === 0"
          (onClick)="store.markAllRead()"
        />
      </div>

      @if (store.error()) {
        <p class="muted">{{ store.error() }}</p>
      }

      <ul class="list" aria-live="polite">
        @for (n of shown(); track n.id) {
          <li [class]="'item sev-' + n.severity.toLowerCase()" [class.unread]="!n.read">
            <button type="button" class="hit" (click)="open(n)" [attr.aria-label]="(n.read ? '' : 'Unread. ') + n.title">
              <span class="title">
                @if (!n.read) {
                  <span class="dot" aria-hidden="true"></span>
                }
                {{ n.title }}
              </span>
              @if (n.body) {
                <span class="body">{{ n.body }}</span>
              }
              <span class="meta muted">
                <span [title]="n.producedAt | date: 'medium'">{{ ago(n.producedAt) }}</span>
                @if (n.vehicleId) {
                  <span>{{ n.vehicleId }}</span>
                }
                <span>from {{ n.producer }}</span>
              </span>
            </button>
          </li>
        } @empty {
          <li class="empty muted">
            @if (view() === 'unread') {
              Nothing unread.
            } @else {
              No notifications yet. Services publish them to the Kafka topic
              <code>terravision.notifications</code>.
            }
          </li>
        }
      </ul>
    </p-drawer>
  `,
  styles: `
    .head {
      display: flex;
      align-items: baseline;
      gap: 0.75rem;
    }
    h2 {
      font-size: var(--tv-step-1);
    }
    .controls {
      display: flex;
      justify-content: space-between;
      align-items: center;
      margin-bottom: 0.75rem;
    }
    .list {
      list-style: none;
      margin: 0;
      padding: 0;
      display: grid;
      gap: 0.5rem;
    }
    .item {
      --sev: var(--tv-low);
      border: 1px solid var(--tv-line);
      border-left: 4px solid var(--sev);
      border-radius: 6px;
      background: var(--tv-panel);
    }
    .sev-critical {
      --sev: var(--tv-critical);
    }
    .sev-warning {
      --sev: var(--tv-high);
    }
    .item:not(.unread) {
      opacity: 0.72;
    }
    .hit {
      all: unset;
      box-sizing: border-box;
      display: grid;
      gap: 0.3rem;
      width: 100%;
      padding: 0.7rem 0.85rem;
      cursor: pointer;
    }
    .hit:focus-visible {
      outline: 2px solid var(--p-primary-color);
      outline-offset: -2px;
      border-radius: 4px;
    }
    .title {
      display: flex;
      align-items: center;
      gap: 0.45rem;
      font-weight: 700;
    }
    .dot {
      flex: none;
      width: 0.5rem;
      height: 0.5rem;
      border-radius: 50%;
      background: var(--sev);
    }
    .sev-info .dot {
      background: var(--p-primary-color);
    }
    .body {
      font-size: var(--tv-step--1);
      line-height: 1.4;
    }
    .meta {
      display: flex;
      flex-wrap: wrap;
      gap: 0.25rem 0.9rem;
      font-size: var(--tv-step--1);
    }
    .empty {
      padding: 2rem 0.5rem;
      text-align: center;
    }
  `,
})
export class NotificationsPanel {
  protected readonly store = inject(NotificationsStore);
  private readonly router = inject(Router);

  protected readonly view = signal<'all' | 'unread'>('all');
  protected readonly views = [
    { label: 'All', value: 'all' },
    { label: 'Unread', value: 'unread' },
  ];
  protected readonly shown = computed(() =>
    this.view() === 'unread' ? this.store.newestFirst().filter((n) => !n.read) : this.store.newestFirst(),
  );
  protected readonly ago = ago;

  protected open(n: DispatchNotification): void {
    if (!n.read) this.store.markRead(n.id);
    const link = n.link ?? (n.caseId ? `/cases/${n.caseId}` : n.vehicleId ? `/vehicles/${n.vehicleId}` : null);
    if (!link) return;
    if (link.startsWith('/')) {
      this.store.setPanelOpen(false);
      this.router.navigateByUrl(link);
    } else {
      window.open(link, '_blank', 'noopener');
    }
  }
}
