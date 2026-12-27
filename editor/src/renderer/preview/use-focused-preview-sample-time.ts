import { useEffect, useRef } from 'react';
import type { PreviewHostLease } from './preview-host-pool';

// Leases may be retained across editor remounts. Keep one sequence authority
// across the Stage playhead and the Hotspot Focus playhead.
let nextSampleRequest = 0;

export function nextFocusedPreviewSampleSeq(): number {
  return ++nextSampleRequest;
}

export function useFocusedPreviewSampleTime(
  lease: PreviewHostLease | null,
  generation: number | undefined,
  sampleTimeMs: number | null,
  onError: (message: string) => void,
  videoTargetNodePath?: readonly string[] | null,
  releaseSampleTimeMs: number | null = null,
  holdReplay = false,
) {
  // While another control owns the clock, a new document must not repeat this playhead's sample.
  const latestHoldReplay = useRef(holdReplay);
  latestHoldReplay.current = holdReplay;
  const targetKey = videoTargetNodePath?.length ? JSON.stringify(videoTargetNodePath) : '';
  const latestSample = useRef(sampleTimeMs);
  latestSample.current = sampleTimeMs;
  const latestReleaseSample = useRef(releaseSampleTimeMs);
  latestReleaseSample.current = releaseSampleTimeMs;
  const latestTarget = useRef<string[] | undefined>(
    videoTargetNodePath?.length ? [...videoTargetNodePath] : undefined,
  );
  latestTarget.current = videoTargetNodePath?.length ? [...videoTargetNodePath] : undefined;
  const latestTargetKey = useRef(targetKey);
  latestTargetKey.current = targetKey;
  const latestError = useRef(onError);
  latestError.current = onError;
  const scheduleSample = useRef<(() => void) | null>(null);
  // A pending document suspends sends. Only leaving this playhead releases its clock.
  const residentGeneration = useRef<number | undefined>(undefined);
  const previousSample = useRef<number | null | undefined>(undefined);
  const previousTargetKey = useRef<string | undefined>(undefined);
  useEffect(() => {
    if (!lease) return;
    return () => {
      const previous = residentGeneration.current;
      residentGeneration.current = undefined;
      previousSample.current = undefined;
      previousTargetKey.current = undefined;
      if (!previous) return;
      const sequence = nextFocusedPreviewSampleSeq();
      const releaseSample = latestReleaseSample.current;
      void lease
        .send((controller) =>
          controller.setFocusedPreviewSampleTime(previous, sequence, releaseSample),
        )
        .catch(() => undefined);
    };
  }, [lease]);
  useEffect(() => {
    if (!lease || !generation) return;
    residentGeneration.current = generation;
    let current = true;
    let frame: number | null = null;
    let lastSent: number | null | undefined;
    let lastSentTargetKey: string | undefined;
    let lastSequence = 0;
    // A pending frame reads the latest sample, not a stale render closure.
    const schedule = () => {
      if (frame !== null || !current) return;
      frame = requestAnimationFrame(() => {
        frame = null;
        const sample = latestSample.current;
        const target = latestTarget.current;
        const currentTargetKey = latestTargetKey.current;
        if (sample === lastSent && currentTargetKey === lastSentTargetKey) return;
        const replay =
          lastSent === undefined &&
          sample === previousSample.current &&
          currentTargetKey === previousTargetKey.current;
        if (replay && latestHoldReplay.current) {
          lastSent = sample;
          lastSentTargetKey = currentTargetKey;
          return;
        }
        previousSample.current = lastSent = sample;
        previousTargetKey.current = lastSentTargetKey = currentTargetKey;
        const sequence = nextFocusedPreviewSampleSeq();
        lastSequence = sequence;
        void lease
          .send(async (controller) => {
            // Even a null sample exits Live and clears the model playback epochs.
            if (replay && controller.isFocusedControllerActive(generation)) return;
            if (target) {
              await controller.setFocusedPreviewSampleTime(
                generation,
                sequence,
                sample,
                undefined,
                target,
              );
            } else {
              await controller.setFocusedPreviewSampleTime(generation, sequence, sample);
            }
          })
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
    };
  }, [lease, generation]);
  useEffect(() => {
    scheduleSample.current?.();
  }, [sampleTimeMs, targetKey]);
}
