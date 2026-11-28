import {
  ChangeDetectionStrategy,
  Component,
  DestroyRef,
  ElementRef,
  afterNextRender,
  effect,
  inject,
  input,
  output,
  untracked,
  viewChild,
} from '@angular/core';
import * as L from 'leaflet';

import { BAND_COLOR, EVENT_META, ago, eventMagnitude, mph } from '../core/format';
import { FleetVehicleSummary, SafetyEvent, TrackPoint } from '../core/models';

/**
 * Leaflet map shared by the event map and the truck page. Trucks are band-coloured squares (the
 * plate shape), events are small circles in their type colour, a track is a single polyline.
 * Uses vector markers only, so no marker image assets are needed.
 */
@Component({
  selector: 'tv-fleet-map',
  changeDetection: ChangeDetectionStrategy.OnPush,
  template: `<div #host class="map" role="application" aria-label="Map of trucks and safety events"></div>`,
  styles: `
    :host {
      display: block;
      height: 100%;
      min-height: 280px;
    }
    .map {
      height: 100%;
      min-height: inherit;
      border-radius: 6px;
    }
  `,
})
export class FleetMap {
  readonly vehicles = input<FleetVehicleSummary[]>([]);
  readonly events = input<SafetyEvent[]>([]);
  readonly track = input<TrackPoint[]>([]);
  /** Fit the view to the data whenever this value changes (e.g. the selected truck). */
  readonly fitKey = input<string>('');
  /** Predicted incident from the scenario engine: drawn as a dashed path ending in a warning marker. */
  readonly prediction = input<{ lat: number; lon: number; label: string; path: { lat: number; lon: number }[] } | null>(null);
  readonly vehicleSelected = output<string>();

  private readonly host = viewChild.required<ElementRef<HTMLDivElement>>('host');
  private map?: L.Map;
  private readonly vehicleLayer = L.layerGroup();
  private readonly eventLayer = L.layerGroup();
  private readonly trackLayer = L.layerGroup();
  private readonly predictionLayer = L.layerGroup();
  private fittedFor: string | null = null;
  private readonly destroyRef = inject(DestroyRef);

  constructor() {
    afterNextRender(() => {
      this.map = L.map(this.host().nativeElement, { zoomControl: true, preferCanvas: true }).setView([41.2, -111.9], 6);
      L.tileLayer('https://tile.openstreetmap.org/{z}/{x}/{y}.png', {
        maxZoom: 18,
        attribution: '&copy; OpenStreetMap contributors',
      }).addTo(this.map);
      this.trackLayer.addTo(this.map);
      this.predictionLayer.addTo(this.map);
      this.eventLayer.addTo(this.map);
      this.vehicleLayer.addTo(this.map);
      const ro = new ResizeObserver(() => this.map?.invalidateSize());
      ro.observe(this.host().nativeElement);
      this.destroyRef.onDestroy(() => {
        ro.disconnect();
        this.map?.remove();
      });
      this.redraw();
    });

    effect(() => {
      this.vehicles();
      this.events();
      this.track();
      this.fitKey();
      this.prediction();
      untracked(() => this.redraw());
    });
  }

  private redraw(): void {
    if (!this.map) return;
    const bounds = L.latLngBounds([]);

    this.trackLayer.clearLayers();
    const track = this.track().map((p) => L.latLng(p.latitude, p.longitude));
    if (track.length > 1) {
      L.polyline(track, { color: getComputedStyle(document.documentElement).getPropertyValue('--p-primary-color') || '#1e8a5a', weight: 4, opacity: 0.85 }).addTo(this.trackLayer);
      track.forEach((p) => bounds.extend(p));
    }

    this.predictionLayer.clearLayers();
    const pred = this.prediction();
    if (pred) {
      if (pred.path.length > 1)
        L.polyline(pred.path.map((p) => L.latLng(p.lat, p.lon)), { color: '#e5484d', weight: 4, dashArray: '8 8', opacity: 0.9 })
          .addTo(this.predictionLayer);
      L.marker(L.latLng(pred.lat, pred.lon), {
        icon: L.divIcon({
          className: '',
          iconSize: [28, 28],
          iconAnchor: [14, 14],
          html: '<div style="width:28px;height:28px;border-radius:50%;background:rgba(229,72,77,.25);display:grid;place-items:center"><div style="width:12px;height:12px;border-radius:50%;background:#e5484d;border:2px solid #fff"></div></div>',
        }),
        title: 'Predicted ' + pred.label,
      })
        .bindTooltip('Predicted: ' + escape(pred.label))
        .addTo(this.predictionLayer);
    }

    this.eventLayer.clearLayers();
    for (const e of this.events()) {
      if (e.latitude == null || e.longitude == null) continue;
      const meta = EVENT_META[e.type];
      const ll = L.latLng(e.latitude, e.longitude);
      L.circleMarker(ll, {
        radius: 4 + 4 * e.severity,
        color: meta.color,
        weight: 1.5,
        fillColor: meta.color,
        fillOpacity: 0.55,
      })
        .bindPopup(
          `<strong>${meta.label}</strong><br>${escape(e.vehicleId)}, ${eventMagnitude(e.type, e.magnitude)}<br>` +
            `<span class="muted">${new Date(e.timestamp).toLocaleString()}</span>`,
        )
        .addTo(this.eventLayer);
      bounds.extend(ll);
    }

    this.vehicleLayer.clearLayers();
    for (const v of this.vehicles()) {
      if (v.latitude == null || v.longitude == null) continue;
      const ll = L.latLng(v.latitude, v.longitude);
      const color = BAND_COLOR[v.band];
      const icon = L.divIcon({
        className: '',
        iconSize: [34, 22],
        iconAnchor: [17, 11],
        html: `<div style="background:${v.band === 'Low' ? 'var(--tv-panel)' : color};color:${v.band === 'High' || v.band === 'Moderate' ? '#1b2026' : v.band === 'Low' ? 'var(--tv-muted)' : '#fff'};border:1.5px solid ${v.band === 'Low' ? color : '#fff'};border-radius:5px;font:800 12px/19px var(--tv-font);text-align:center;box-shadow:0 1px 3px rgba(0,0,0,.35)">${v.insufficientData ? '–' : v.score}</div>`,
      });
      L.marker(ll, { icon, title: v.vehicleId, keyboard: true })
        .bindTooltip(
          `<strong>${escape(v.vehicleId)}</strong>, ${v.band}<br>${mph(v.speedMps)?.toFixed(0) ?? '–'} mph, seen ${ago(v.lastSeen)}`,
        )
        .on('click', () => this.vehicleSelected.emit(v.vehicleId))
        .addTo(this.vehicleLayer);
      bounds.extend(ll);
    }

    const key = this.fitKey();
    if (bounds.isValid() && this.fittedFor !== key) {
      this.map.fitBounds(bounds.pad(0.15), { maxZoom: 13 });
      this.fittedFor = key;
    }
  }
}

function escape(s: string): string {
  return s.replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]!);
}
