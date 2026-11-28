import { ChangeDetectionStrategy, Component, inject, input } from '@angular/core';
import { rxResource } from '@angular/core/rxjs-interop';
import { RouterLink } from '@angular/router';
import { MessageModule } from 'primeng/message';
import { SkeletonModule } from 'primeng/skeleton';

import { ApiService } from '../../core/api.service';
import { FrameViewer } from '../../shared/frame-viewer';

/** A single frame on its own URL, so it can be linked from an alert or a coaching note. */
@Component({
  selector: 'tv-frame-page',
  changeDetection: ChangeDetectionStrategy.OnPush,
  imports: [RouterLink, MessageModule, SkeletonModule, FrameViewer],
  template: `
    <section class="page">
      @if (frame.value(); as f) {
        <a [routerLink]="['/vehicles', f.vehicleId]" class="back"><i class="pi pi-arrow-left" aria-hidden="true"></i> {{ f.vehicleId }}</a>
        <tv-frame-viewer [frame]="f" />
      } @else if (frame.error()) {
        <p-message severity="warn">This frame is no longer stored. The service keeps the latest 25 frames per truck.</p-message>
      } @else {
        <p-skeleton height="28rem" />
      }
    </section>
  `,
  styles: `
    .back {
      display: inline-flex;
      gap: 0.4rem;
      align-items: center;
      margin-bottom: 1rem;
      text-decoration: none;
      font-weight: 600;
    }
  `,
})
export class FramePage {
  readonly frameId = input.required<string>();
  private readonly api = inject(ApiService);

  protected readonly frame = rxResource({
    params: () => this.frameId(),
    stream: ({ params }) => this.api.frame(params),
  });
}
