import { useEffect, useRef } from 'react';
import type { PreviewHostLease } from './preview-host-pool';

// Leases may be retained across editor remounts. Keep one sequence authority
// across the Stage playhead and the Hotspot Focus playhead.
let nextSampleRequest = 0;

export function useFocusedPreviewSampleTime(
  lease: PreviewHostLease | null,
  generation: number | undefined,
  sampleTimeMs: number | null,
  onError: (message: string) => void,
) {
  const latestSample = useRef(sampleTimeMs);
  latestSample.current = sampleTimeMs;
  const latestError = useRef(onError);
  latestError.current = onError;
  const scheduleSample = useRef<(() => void) | null>(null);
  useEffect(() => {
    if (!lease || !generation) return;
    let current = true;
    let frame: number | null = null;
    let lastSent: number | null | undefined;
    let lastSequence = 0;
    // A pending frame reads the latest sample, not a stale render closure.
    const schedule = () => {
      if (frame !== null || !current) return;
      frame = requestAnimationFrame(() => {
        frame = null;
        const sample = latestSample.current;
        if (sample === lastSent) return;
        lastSent = sample;
        const sequence = ++nextSampleRequest;
        lastSequence = sequence;
        void lease
          .send((controller) =>
            controller.setFocusedPreviewSampleTime(generation, sequence, sample),
          )
          .catch((error: unknown) => {
            if (current && sequence === lastSequence && sample === latestSample.current)
              latestError.current(error instanceof Error ? error.message : String(error));
          });
      });
    };
    scheduleSample.current = schedule;
    schedule();
    return () => {
      current = false;
      scheduleSample.current = null;
      if (frame !== null) cancelAnimationFrame(frame);
      const sequence = ++nextSampleRequest;
      void lease
        .send((controller) => controller.setFocusedPreviewSampleTime(generation, sequence, null))
        .catch(() => undefined);
    };
  }, [lease, generation]);
  useEffect(() => {
    scheduleSample.current?.();
  }, [sampleTimeMs]);
}
