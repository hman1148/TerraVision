import { Routes } from '@angular/router';

export const routes: Routes = [
  { path: '', pathMatch: 'full', redirectTo: 'fleet' },
  {
    path: 'fleet',
    title: 'Fleet risk | TerraVision',
    loadComponent: () => import('./pages/fleet-board/fleet-board').then((m) => m.FleetBoard),
  },
  {
    path: 'vehicles/:vehicleId',
    title: 'Truck | TerraVision',
    loadComponent: () => import('./pages/vehicle-detail/vehicle-detail').then((m) => m.VehicleDetail),
  },
  {
    path: 'map',
    title: 'Event map | TerraVision',
    loadComponent: () => import('./pages/events-map/events-map').then((m) => m.EventsMap),
  },
  {
    path: 'scenarios',
    title: 'Scenarios | TerraVision',
    loadComponent: () => import('./pages/scenarios/scenarios').then((m) => m.Scenarios),
  },
  {
    path: 'alerts',
    title: 'Alerts | TerraVision',
    loadComponent: () => import('./pages/alerts/alerts').then((m) => m.Alerts),
  },
  {
    path: 'frames/:frameId',
    title: 'Dashcam frame | TerraVision',
    loadComponent: () => import('./pages/frame-page/frame-page').then((m) => m.FramePage),
  },
  { path: '**', redirectTo: 'fleet' },
];
