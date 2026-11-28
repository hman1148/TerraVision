import { ChangeDetectionStrategy, Component, computed, effect, inject, signal } from '@angular/core';
import { toSignal } from '@angular/core/rxjs-interop';
import { NavigationEnd, Router, RouterLink, RouterLinkActive, RouterOutlet } from '@angular/router';
import { MenuItem } from 'primeng/api';
import { BadgeModule } from 'primeng/badge';
import { ButtonModule } from 'primeng/button';
import { MenuModule } from 'primeng/menu';
import { ToastModule } from 'primeng/toast';
import { TooltipModule } from 'primeng/tooltip';
import { filter, map } from 'rxjs';

import { FleetHubService } from './core/fleet-hub.service';
import { NotificationsPanel } from './shared/notifications-panel';
import { AlertsStore } from './state/alerts.store';
import { FleetStore } from './state/fleet.store';
import { NotificationsStore } from './state/notifications.store';

const THEME_KEY = 'tv.theme';

/** Specialist pages, kept out of the main bar so everyday users see only what they need. */
const MORE_TOOLS: MenuItem[] = [
  { label: 'Mountain routes', title: 'Steep grades and curves on the road ahead', icon: 'pi pi-sort-amount-down', routerLink: '/road-ahead' },
  { label: 'Cases', title: 'Follow-ups on risky stretches of road', icon: 'pi pi-folder-open', routerLink: '/cases' },
  { label: 'Crash simulator', title: 'Replay what could happen in a 3D scene', icon: 'pi pi-box', routerLink: '/scenarios' },
  { label: 'Accuracy check', title: 'How well predictions match real outcomes', icon: 'pi pi-chart-scatter', routerLink: '/calibration' },
  { label: 'Truck data sources', title: 'Connect ELD and telematics providers', icon: 'pi pi-link', routerLink: '/integrations' },
];

@Component({
  selector: 'app-root',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [RouterOutlet, RouterLink, RouterLinkActive, BadgeModule, ButtonModule, MenuModule, ToastModule, TooltipModule, NotificationsPanel],
  templateUrl: './app.html',
  styleUrl: './app.scss',
})
export class App {
  protected readonly hub = inject(FleetHubService);
  protected readonly alerts = inject(AlertsStore);
  protected readonly fleet = inject(FleetStore);
  protected readonly notifications = inject(NotificationsStore);

  protected readonly moreTools = MORE_TOOLS;
  private readonly url = toSignal(
    inject(Router).events.pipe(
      filter((e) => e instanceof NavigationEnd),
      map((e) => e.urlAfterRedirects),
    ),
    { initialValue: '' },
  );
  protected readonly moreActive = computed(() => MORE_TOOLS.some((t) => this.url().startsWith(t.routerLink as string)));

  protected readonly dark = signal(readTheme() !== 'light');
  protected readonly statusLabel = computed(
    () =>
      ({
        live: 'Live updates on',
        connecting: 'Connecting…',
        reconnecting: 'Reconnecting…',
        offline: 'Connection lost, retrying',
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
