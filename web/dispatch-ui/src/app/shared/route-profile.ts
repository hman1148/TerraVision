import { ChangeDetectionStrategy, Component, computed, input } from '@angular/core';

import { likelihoodColor } from '../core/format';
import { RouteDetail, SegmentRisk } from '../core/models';

export interface ProfileMarker {
  stationM: number;
  label: string;
  tone: 'truck' | 'hazard';
}

/**
 * Elevation profile of a mountain route. The road line is coloured by the risk on each segment (from
 * the road-ahead assessment), with tunnels, escape ramps, the snow line and trucks marked on it.
 */
@Component({
  selector: 'tv-route-profile',
  changeDetection: ChangeDetectionStrategy.OnPush,
  template: `
    @if (geom(); as g) {
      <svg [attr.viewBox]="'0 0 ' + W + ' ' + H" role="img" [attr.aria-label]="ariaLabel()" preserveAspectRatio="none">
        <defs>
          <linearGradient id="tvGround" x1="0" x2="0" y1="0" y2="1">
            <stop offset="0" stop-color="var(--p-primary-200)" stop-opacity="0.55" />
            <stop offset="1" stop-color="var(--p-primary-100)" stop-opacity="0.05" />
          </linearGradient>
        </defs>
        @for (t of g.yTicks; track t.v) {
          <line class="grid" [attr.x1]="PAD_L" [attr.x2]="W - PAD_R" [attr.y1]="t.y" [attr.y2]="t.y" />
          <text class="tick" [attr.x]="PAD_L - 6" [attr.y]="t.y + 4" text-anchor="end">{{ t.label }}</text>
        }
        @if (g.snowY !== null) {
          <line class="snow" [attr.x1]="PAD_L" [attr.x2]="W - PAD_R" [attr.y1]="g.snowY" [attr.y2]="g.snowY" />
          <text class="snow-label" [attr.x]="W - PAD_R" [attr.y]="g.snowY - 5" text-anchor="end">snow line {{ snowLineFt()?.toLocaleString() }} ft</text>
        }
        <path class="ground" [attr.d]="g.area" fill="url(#tvGround)" />
        @for (t of g.tunnels; track t.x0) {
          <rect class="tunnel" [attr.x]="t.x0" [attr.width]="t.x1 - t.x0" [attr.y]="PAD_T" [attr.height]="H - PAD_T - PAD_B" />
          <text class="tick" [attr.x]="(t.x0 + t.x1) / 2" [attr.y]="PAD_T + 12" text-anchor="middle">tunnel</text>
        }
        @for (s of g.lines; track $index) {
          <path [attr.d]="s.d" [attr.stroke]="s.color" [attr.stroke-width]="s.risky ? 5 : 3" class="road" />
        }
        @for (r of g.ramps; track r.x) {
          <g class="ramp" [attr.transform]="'translate(' + r.x + ',' + r.y + ')'">
            <path d="M0 0 L-5 -12 L5 -12 Z" />
            <title>Escape ramp, {{ r.label }}</title>
          </g>
        }
        @for (m of g.markers; track m.label) {
          <g [attr.transform]="'translate(' + m.x + ',' + m.y + ')'" [class]="'marker ' + m.tone">
            @if (m.tone === 'truck') {
              <circle r="7" />
              <text y="-12" text-anchor="middle">{{ m.label }}</text>
            } @else {
              <path d="M0 -14 L8 0 L-8 0 Z" transform="translate(0,-4)" />
              <text y="-22" text-anchor="middle">{{ m.label }}</text>
            }
          </g>
        }
        @for (t of g.xTicks; track t.x) {
          <text class="tick" [attr.x]="t.x" [attr.y]="H - PAD_B + 16" text-anchor="middle">{{ t.label }}</text>
        }
      </svg>
      <ul class="legend muted">
        <li><span class="sw" style="background: #7c8794"></span>Low</li>
        <li><span class="sw" style="background: #7a9cc6"></span>15%+</li>
        <li><span class="sw" style="background: #f2b705"></span>30%+</li>
        <li><span class="sw" style="background: #e5484d"></span>60%+</li>
        <li><span class="ramp-sw"></span>Escape ramp</li>
      </ul>
    }
  `,
  styles: `
    :host {
      display: block;
    }
    svg {
      width: 100%;
      height: 240px;
      display: block;
      overflow: visible;
    }
    .grid {
      stroke: var(--tv-line);
      stroke-width: 1;
    }
    .tick {
      fill: var(--tv-muted);
      font-size: 11px;
      font-variant-numeric: tabular-nums;
    }
    .road {
      fill: none;
      stroke-linecap: round;
      stroke-linejoin: round;
    }
    .tunnel {
      fill: var(--tv-text);
      opacity: 0.06;
    }
    .snow {
      stroke: var(--p-primary-400);
      stroke-dasharray: 5 4;
    }
    .snow-label {
      fill: var(--p-primary-600);
      font-size: 11px;
    }
    .ramp path {
      fill: #2f9e6e;
    }
    .marker text {
      font-size: 11px;
      font-weight: 700;
      fill: var(--tv-text);
      paint-order: stroke;
      stroke: var(--tv-panel);
      stroke-width: 3px;
    }
    .marker.truck circle {
      fill: var(--p-primary-color);
      stroke: var(--tv-panel);
      stroke-width: 2.5;
    }
    .marker.hazard path {
      fill: var(--tv-critical);
    }
    .legend {
      display: flex;
      flex-wrap: wrap;
      gap: 0.9rem;
      list-style: none;
      padding: 0;
      margin: 0.4rem 0 0;
      font-size: var(--tv-step--1);
    }
    .legend li {
      display: flex;
      align-items: center;
      gap: 0.35rem;
    }
    .sw {
      width: 14px;
      height: 4px;
      border-radius: 2px;
    }
    .ramp-sw {
      width: 0;
      height: 0;
      border-left: 5px solid transparent;
      border-right: 5px solid transparent;
      border-top: 9px solid #2f9e6e;
    }
  `,
})
export class RouteProfile {
  readonly route = input.required<RouteDetail>();
  readonly segments = input<SegmentRisk[]>([]);
  readonly markers = input<ProfileMarker[]>([]);
  readonly snowLineFt = input<number | null>(null);
  /** Station window to show (defaults to the whole route). */
  readonly window = input<[number, number] | null>(null);

  readonly W = 1000;
  readonly H = 240;
  readonly PAD_L = 52;
  readonly PAD_R = 16;
  readonly PAD_T = 28;
  readonly PAD_B = 26;

  readonly ariaLabel = computed(() => {
    const r = this.route();
    return `Elevation profile of ${r.name}, coloured by crash risk per segment.`;
  });

  readonly geom = computed(() => {
    const r = this.route();
    const prof = r.profile;
    if (prof.length < 2) return null;
    const [s0, s1] = this.window() ?? [prof[0].stationM, prof[prof.length - 1].stationM];
    const pts = prof.filter((p) => p.stationM >= s0 - 1 && p.stationM <= s1 + 1);
    if (pts.length < 2) return null;
    const zMin = Math.min(...pts.map((p) => p.elevationFt));
    const zMax = Math.max(...pts.map((p) => p.elevationFt));
    const pad = Math.max(200, (zMax - zMin) * 0.12);
    const lo = Math.floor((zMin - pad) / 500) * 500;
    const hi = Math.ceil((zMax + pad) / 500) * 500;
    const x = (s: number) => this.PAD_L + ((s - s0) / Math.max(1, s1 - s0)) * (this.W - this.PAD_L - this.PAD_R);
    const y = (z: number) => this.PAD_T + (1 - (z - lo) / Math.max(1, hi - lo)) * (this.H - this.PAD_T - this.PAD_B);
    const zAt = (s: number) => {
      for (let i = 0; i + 1 < prof.length; i++)
        if (prof[i + 1].stationM >= s) {
          const u = (s - prof[i].stationM) / Math.max(1, prof[i + 1].stationM - prof[i].stationM);
          return prof[i].elevationFt + u * (prof[i + 1].elevationFt - prof[i].elevationFt);
        }
      return prof[prof.length - 1].elevationFt;
    };
    const mpAt = (s: number) => {
      for (let i = 0; i + 1 < prof.length; i++)
        if (prof[i + 1].stationM >= s) {
          const u = (s - prof[i].stationM) / Math.max(1, prof[i + 1].stationM - prof[i].stationM);
          return prof[i].mp + u * (prof[i + 1].mp - prof[i].mp);
        }
      return prof[prof.length - 1].mp;
    };

    const line = (from: number, to: number) => {
      const seg = pts.filter((p) => p.stationM >= from && p.stationM <= to);
      const all = [{ stationM: from, elevationFt: zAt(from) }, ...seg, { stationM: to, elevationFt: zAt(to) }];
      return all.map((p, i) => `${i ? 'L' : 'M'}${x(p.stationM).toFixed(1)} ${y(p.elevationFt).toFixed(1)}`).join(' ');
    };

    // Risk colouring: assessed segments get their colour, the rest of the road is neutral.
    const risks = this.segments();
    const lines: { d: string; color: string; risky: boolean }[] = [];
    if (risks.length === 0) lines.push({ d: line(s0, s1), color: 'var(--p-primary-500)', risky: false });
    else {
      let cursor = s0;
      for (const sr of [...risks].sort((a, b) => a.startStationM - b.startStationM)) {
        const a = Math.max(s0, sr.startStationM), b = Math.min(s1, sr.endStationM);
        if (b <= a) continue;
        if (a > cursor + 1) lines.push({ d: line(cursor, a), color: 'var(--tv-line)', risky: false });
        const p = sr.top.calibrated ?? sr.top.likelihood;
        lines.push({ d: line(a, b), color: likelihoodColor(p), risky: p >= 0.3 });
        cursor = b;
      }
      if (cursor < s1 - 1) lines.push({ d: line(cursor, s1), color: 'var(--tv-line)', risky: false });
    }

    const area = `${line(s0, s1)} L${x(s1)} ${this.H - this.PAD_B} L${x(s0)} ${this.H - this.PAD_B} Z`;
    const yTicks = [];
    const step = hi - lo > 3000 ? 1000 : 500;
    for (let v = lo; v <= hi; v += step) yTicks.push({ v, y: y(v), label: `${v.toLocaleString()} ft` });
    const xTicks = [];
    for (let k = 0; k <= 6; k++) {
      const s = s0 + ((s1 - s0) * k) / 6;
      xTicks.push({ x: x(s), label: `${r.milepostLabel} ${mpAt(s).toFixed(1)}` });
    }
    const tunnels = r.segmentList
      .filter((sg) => sg.tunnel)
      .map((sg) => ({ x0: x(Math.max(s0, sg.startStationM)), x1: x(Math.min(s1, sg.startStationM + sg.lengthM)) }))
      .filter((t) => t.x1 > t.x0);
    const ramps: { x: number; y: number; label: string }[] = [];
    for (const sg of r.segmentList)
      for (const mp of sg.escapeRampsMp) {
        const u = (mp - sg.mpStart) / (sg.mpEnd - sg.mpStart || 1);
        const s = sg.startStationM + u * sg.lengthM;
        if (s >= s0 && s <= s1) ramps.push({ x: x(s), y: y(zAt(s)) - 4, label: `${r.milepostLabel} ${mp}` });
      }
    const sl = this.snowLineFt();
    const snowY = sl != null && sl > lo && sl < hi ? y(sl) : null;
    const markers = this.markers()
      .filter((m) => m.stationM >= s0 && m.stationM <= s1)
      .map((m) => ({ ...m, x: x(m.stationM), y: y(zAt(m.stationM)) }));
    return { lines, area, yTicks, xTicks, tunnels, ramps, snowY, markers };
  });
}
