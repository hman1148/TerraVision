import { DatePipe, DecimalPipe } from '@angular/common';
import { ChangeDetectionStrategy, Component, computed, inject, input, signal } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { TagModule } from 'primeng/tag';
import { ToggleSwitchModule } from 'primeng/toggleswitch';

import { ApiService } from '../core/api.service';
import { EVENT_META, eventMagnitude, mph } from '../core/format';
import { DetectedObject, StoredFrame } from '../core/models';

const VEHICLES = new Set(['car', 'truck', 'bus', 'motorcycle']);
const VRU = new Set(['person', 'bicycle', 'motorcycle']);

/**
 * One analysed dashcam frame. Boxes are drawn in an SVG whose viewBox is the image's native size,
 * so they stay aligned at any display size. The lead vehicle is the closest in-lane vehicle,
 * the same rule the vision service uses.
 */
@Component({
  selector: 'tv-frame-viewer',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [DatePipe, DecimalPipe, FormsModule, TagModule, ToggleSwitchModule],
  template: `
    @let f = frame();
    @let o = f.observation;
    <div class="viewer">
      <figure class="stage">
        <div class="box">
        <img [src]="imageUrl()" [alt]="'Road-facing camera, ' + f.vehicleId" (load)="onLoad($event)" />
        @if (size(); as s) {
          <svg [attr.viewBox]="'0 0 ' + s.w + ' ' + s.h" preserveAspectRatio="none" aria-hidden="true">
            @for (d of shown(); track $index) {
              <g [class]="kind(d)">
                <rect [attr.x]="d.x1" [attr.y]="d.y1" [attr.width]="d.x2 - d.x1" [attr.height]="d.y2 - d.y1" rx="3" />
                <!-- Label above the box, or just inside it when the box touches the top edge. -->
                <text [attr.x]="d.x1 + 4" [attr.y]="d.y1 > s.f * 1.3 ? d.y1 - s.f * 0.35 : d.y1 + s.f * 1.1" [attr.font-size]="s.f">
                  {{ d === lead() ? 'Lead ' : '' }}{{ d.class }} {{ d.confidence * 100 | number: '1.0-0' }}%
                </text>
              </g>
            }
          </svg>
        }
        </div>
        <figcaption class="muted">
          {{ f.vehicleId }}, {{ f.capturedAt | date: 'MMM d, HH:mm:ss' }}, {{ f.detections.length }} objects
          <label class="toggle">
            <p-toggleswitch [ngModel]="laneOnly()" (ngModelChange)="laneOnly.set($event)" inputId="laneOnly" />
            <span>Only objects in our lane</span>
          </label>
        </figcaption>
      </figure>

      <dl class="readings">
        <div [class.alarm]="(o.timeToCollisionS ?? 99) < 2.5">
          <dt>Time to collision</dt>
          <dd class="num">{{ o.timeToCollisionS ? (o.timeToCollisionS | number: '1.1-1') + ' s' : 'Not closing' }}</dd>
        </div>
        <div [class.alarm]="(o.headwayS ?? 99) < 1">
          <dt>Following distance</dt>
          <dd class="num">{{ o.headwayS ? (o.headwayS | number: '1.1-1') + ' s' : '—' }}</dd>
        </div>
        <div>
          <dt>Gap to lead vehicle</dt>
          <dd class="num">{{ o.leadDistanceM ? '≈ ' + (o.leadDistanceM | number: '1.0-0') + ' m' : 'No lead vehicle' }}</dd>
        </div>
        <div>
          <dt>Truck speed</dt>
          <dd class="num">{{ speedMph() | number: '1.0-0' }} mph</dd>
        </div>
        <div [class.alarm]="o.vulnerableRoadUserInPath">
          <dt>Pedestrian or cyclist in lane</dt>
          <dd>{{ o.vulnerableRoadUserInPath ? 'Yes' : 'No' }}</dd>
        </div>
        @if (f.events.length) {
          <div class="events">
            <dt>Events from this frame</dt>
            <dd>
              @for (e of f.events; track $index) {
                <p-tag [value]="meta[e.type].label + ', ' + magnitude(e.type, e.magnitude)" severity="danger" />
              }
            </dd>
          </div>
        }
        <div class="model muted">
          <dt>Model</dt>
          <dd>{{ o.modelVersion }}, {{ f.inferenceMs | number: '1.0-1' }} ms</dd>
        </div>
      </dl>
    </div>
  `,
  styles: `
    .viewer {
      display: grid;
      grid-template-columns: minmax(0, 1fr) 15rem;
      gap: 1.25rem;
    }
    @media (max-width: 900px) {
      .viewer {
        grid-template-columns: 1fr;
      }
    }
    .stage {
      margin: 0;
    }
    /* The box shrink-wraps the image so the SVG overlay always matches it, at any aspect ratio. */
    .box {
      position: relative;
      display: inline-block;
      max-width: 100%;
      line-height: 0;
    }
    .stage {
      text-align: center;
      background: #000;
      border-radius: 6px;
    }
    img {
      display: block;
      max-width: 100%;
      max-height: min(62vh, 640px);
      width: auto;
      height: auto;
      border-radius: 6px;
    }
    svg {
      position: absolute;
      inset: 0;
      width: 100%;
      height: 100%;
      pointer-events: none;
    }
    rect {
      fill: none;
      stroke-width: 3;
      vector-effect: non-scaling-stroke;
    }
    text {
      font-family: var(--tv-font);
      font-weight: 700;
      paint-order: stroke;
      stroke: rgba(0, 0, 0, 0.7);
      stroke-width: 3px;
    }
    .other rect {
      stroke: rgba(255, 255, 255, 0.55);
      stroke-dasharray: 6 4;
    }
    .other text {
      fill: rgba(255, 255, 255, 0.8);
    }
    .lane rect {
      stroke: var(--tv-moderate);
    }
    .lane text {
      fill: var(--tv-moderate);
    }
    .lead rect {
      stroke: var(--tv-high);
      stroke-width: 4;
    }
    .lead text {
      fill: var(--tv-high);
    }
    .vru rect {
      stroke: var(--tv-critical);
      stroke-width: 4;
    }
    .vru text {
      fill: var(--tv-critical);
    }
    figcaption {
      text-align: left;
      background: var(--tv-panel);
      display: flex;
      flex-wrap: wrap;
      justify-content: space-between;
      gap: 0.5rem;
      align-items: center;
      padding-top: 0.6rem;
      font-size: var(--tv-step--1);
    }
    .toggle {
      display: inline-flex;
      gap: 0.5rem;
      align-items: center;
      color: var(--tv-text);
    }
    dl {
      margin: 0;
      display: grid;
      gap: 0.9rem;
      align-content: start;
    }
    dt {
      font-size: var(--tv-step--1);
      color: var(--tv-muted);
    }
    dd {
      margin: 0.15rem 0 0;
      font-size: var(--tv-step-1);
      font-weight: 700;
    }
    .alarm dd {
      color: var(--tv-critical);
    }
    .events dd {
      display: flex;
      flex-wrap: wrap;
      gap: 0.35rem;
      font-size: var(--tv-step--1);
    }
    .model dd {
      font-size: var(--tv-step--1);
      font-weight: 400;
    }
  `,
})
export class FrameViewer {
  readonly frame = input.required<StoredFrame>();

  private readonly api = inject(ApiService);
  protected readonly meta = EVENT_META;
  protected readonly size = signal<{ w: number; h: number; f: number } | null>(null);
  protected readonly laneOnly = signal(false);

  protected readonly imageUrl = computed(() => this.api.frameImageUrl(this.frame().id));
  protected readonly speedMph = computed(() => mph(this.frame().observation.vehicleSpeedMps) ?? 0);
  protected readonly lead = computed<DetectedObject | null>(() => {
    let best: DetectedObject | null = null;
    for (const d of this.frame().detections)
      if (d.inEgoLane && VEHICLES.has(d.class) && (!best || d.y2 > best.y2)) best = d;
    return this.frame().observation.leadVehiclePresent ? best : null;
  });

  protected readonly shown = computed(() =>
    this.laneOnly() ? this.frame().detections.filter((d) => d.inEgoLane) : this.frame().detections,
  );

  protected kind(d: DetectedObject): string {
    if (d === this.lead()) return 'lead';
    if (d.inEgoLane && VRU.has(d.class)) return 'vru';
    return d.inEgoLane ? 'lane' : 'other';
  }

  protected magnitude = eventMagnitude;

  protected onLoad(ev: Event): void {
    const img = ev.target as HTMLImageElement;
    // Label size in image pixels, scaled to the longer side so it reads at ~12px on screen.
    this.size.set({ w: img.naturalWidth, h: img.naturalHeight, f: Math.max(img.naturalWidth, img.naturalHeight) / 42 });
  }
}
