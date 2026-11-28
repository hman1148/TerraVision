import { Routes } from '@angular/router';

export const routes: Routes = [
  { path: '', pathMatch: 'full', redirectTo: 'fleet' },
  {
    path: 'fleet',
    title: 'Trucks | TerraVision',
    loadComponent: () => import('./pages/fleet-board/fleet-board').then((m) => m.FleetBoard),
  },
  {
    path: 'vehicles/:vehicleId',
    title: 'Truck | TerraVision',
    loadComponent: () => import('./pages/vehicle-detail/vehicle-detail').then((m) => m.VehicleDetail),
  },
  {
    path: 'road-ahead',
    title: 'Mountain routes | TerraVision',
    loadComponent: () => import('./pages/road-ahead/road-ahead').then((m) => m.RoadAhead),
  },
  {
    path: 'trips',
    title: 'Plan a trip | TerraVision',
    loadComponent: () => import('./pages/trip-planner/trip-planner').then((m) => m.TripPlanner),
  },
  {
    path: 'cases',
    title: 'Cases | TerraVision',
    loadComponent: () => import('./pages/cases/cases').then((m) => m.Cases),
  },
  {
    path: 'cases/:caseId',
    title: 'Case | TerraVision',
    loadComponent: () => import('./pages/cases/cases').then((m) => m.Cases),
  },
  {
    path: 'calibration',
    title: 'Accuracy check | TerraVision',
    loadComponent: () => import('./pages/calibration/calibration').then((m) => m.Calibration),
  },
  {
    path: 'integrations',
    title: 'Truck data sources | TerraVision',
    loadComponent: () => import('./pages/integrations/integrations').then((m) => m.Integrations),
  },
  {
    path: 'map',
    title: 'Map | TerraVision',
    loadComponent: () => import('./pages/events-map/events-map').then((m) => m.EventsMap),
  },
  {
    path: 'scenarios',
    title: 'Crash simulator | TerraVision',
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
