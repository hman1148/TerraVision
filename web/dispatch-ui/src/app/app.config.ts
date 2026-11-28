import { provideHttpClient, withFetch } from '@angular/common/http';
import { ApplicationConfig, provideBrowserGlobalErrorListeners } from '@angular/core';
import { provideRouter, withComponentInputBinding } from '@angular/router';
import { MessageService } from 'primeng/api';
import { providePrimeNG } from 'primeng/config';

import { routes } from './app.routes';
import { TerravisionPreset } from './theme';

export const appConfig: ApplicationConfig = {
  providers: [
    provideBrowserGlobalErrorListeners(),
    provideRouter(routes, withComponentInputBinding()),
    provideHttpClient(withFetch()),
    providePrimeNG({
      license: (typeof PRIMEUI_LICENSE !== 'undefined' && PRIMEUI_LICENSE) || undefined,
      theme: {
        preset: TerravisionPreset,
        options: { darkModeSelector: '.app-dark', cssLayer: { name: 'primeng', order: 'base, primeng, app' } },
      },
    }),
    MessageService,
  ],
};
