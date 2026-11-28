import { ChangeDetectionStrategy, Component, computed, effect, inject, signal } from '@angular/core';
import { RouterLink, RouterLinkActive, RouterOutlet } from '@angular/router';
import { BadgeModule } from 'primeng/badge';
import { ButtonModule } from 'primeng/button';
import { ToastModule } from 'primeng/toast';
import { TooltipModule } from 'primeng/tooltip';

import { FleetHubService } from './core/fleet-hub.service';
import { NotificationsPanel } from './shared/notifications-panel';
import { AlertsStore } from './state/alerts.store';
import { FleetStore } from './state/fleet.store';
import { NotificationsStore } from './state/notifications.store';

const THEME_KEY = 'tv.theme';

@Component({
  selector: 'app-root',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [RouterOutlet, RouterLink, RouterLinkActive, BadgeModule, ButtonModule, ToastModule, TooltipModule, NotificationsPanel],
  templateUrl: './app.html',
  styleUrl: './app.scss',
})
export class App {
  protected readonly hub = inject(FleetHubService);
  protected readonly alerts = inject(AlertsStore);
  protected readonly fleet = inject(FleetStore);
  protected readonly notifications = inject(NotificationsStore);

  protected readonly dark = signal(readTheme() !== 'light');
  protected readonly statusLabel = computed(
    () =>
      ({
        live: 'Live',
        connecting: 'Connecting',
        reconnecting: 'Reconnecting',
        offline: 'Offline, retrying',
      })[this.hub.status()],
  );

  constructor() {
    effect(() => {
      const dark = this.dark();
      document.documentElement.classList.toggle('app-dark', dark);
      try {
        localStorage.setItem(THEME_KEY, dark ? 'dark' : 'light');
      } catch {
        /* storage unavailable: preference lasts for this session only */
      }
    });
  }

  protected toggleTheme(): void {
    this.dark.update((d) => !d);
  }
}

function readTheme(): string | null {
  try {
    return localStorage.getItem(THEME_KEY);
  } catch {
    return null;
  }
}
