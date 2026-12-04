import { useEffect, useState, useRef } from 'react';
import { useTranslation } from 'react-i18next';
import type { PreviewHostLease } from '@/preview/preview-host-pool';

// Host leases may be retained across editor remounts. Do not restart the
// sequence at one while the same native document is still resident.
let nextSampleRequest = 0;

export type TimelineView = { start: number; end: number; sample: number | null };

export function FocusedPreviewPlayhead({
  lease,
  generation,
  onError,
  durationMs = 1000,
  onViewChange,
}: {
  lease: PreviewHostLease | null;
  generation: number | undefined;
  onError: (message: string) => void;
  durationMs?: number;
  onViewChange?: (view: TimelineView) => void;
}) {
  const { t } = useTranslation('workspace');
  const [sampleTimeMs, setSampleTimeMs] = useState<number | null>(null);
  const [position, setPosition] = useState(0);
  const [playing, setPlaying] = useState(false);
  const [loop, setLoop] = useState(false);
  const [zoom, setZoom] = useState(1);
  const positionRef = useRef(position);
  positionRef.current = position;
  const total = Math.max(1, durationMs, position);
  const width = Math.max(1, Math.ceil(total / zoom));
  const start = Math.max(0, Math.min(total - width, Math.floor(position / width) * width));
  const end = start + width;
  useEffect(() => {
    onViewChange?.({ start, end, sample: sampleTimeMs });
  }, [start, end, sampleTimeMs, onViewChange]);
  useEffect(() => {
    if (!playing || !lease || !generation) return;
    let frame = 0;
    const started = performance.now();
    const offset = positionRef.current;
    const tick = (now: number) => {
      const elapsed = Math.max(0, Math.round(now - started + offset));
      const time = loop && durationMs > 0 ? elapsed % durationMs : Math.min(durationMs, elapsed);
      setPosition(time);
      setSampleTimeMs(time);
      if ((!loop && elapsed >= durationMs) || durationMs === 0) setPlaying(false);
      else frame = requestAnimationFrame(tick);
    };
    frame = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(frame);
  }, [playing, lease, generation, durationMs, loop]);
  useEffect(() => {
    if (!lease || !generation) return;
    let current = true;
    const sequence = ++nextSampleRequest;
    // Coalesce rapid input to one command per animation frame. Changing the
    // playhead never changes the focused document's structural input hash.
    const frame = requestAnimationFrame(() => {
      void lease
        .send((controller) =>
          controller.setFocusedPreviewSampleTime(generation, sequence, sampleTimeMs),
        )
        .catch((error: unknown) => {
          if (current) onError(error instanceof Error ? error.message : String(error));
        });
    });
    return () => {
      current = false;
      cancelAnimationFrame(frame);
    };
  }, [lease, generation, sampleTimeMs, onError]);

  useEffect(() => {
    if (!lease || !generation) return;
    return () => {
      const sequence = ++nextSampleRequest;
      void lease
        .send((controller) => controller.setFocusedPreviewSampleTime(generation, sequence, null))
        .catch(() => undefined);
    };
  }, [lease, generation]);

  const disabled = !lease || !generation;
  return (
    <div className="sticky top-0 z-10 flex flex-wrap items-center gap-2 border-b bg-background px-3 py-1 text-xs">
      <button
        type="button"
        disabled={disabled}
        aria-pressed={sampleTimeMs === null}
        className="rounded px-2 py-1 aria-pressed:bg-accent disabled:opacity-50"
        onClick={() => {
          setPlaying(false);
          setSampleTimeMs(null);
        }}
      >
        {t('preview.playhead.live')}
      </button>
      <button
        type="button"
        disabled={disabled}
        aria-pressed={sampleTimeMs !== null}
        className="rounded px-2 py-1 aria-pressed:bg-accent disabled:opacity-50"
        onClick={() => {
          setPlaying(false);
          setSampleTimeMs(position);
        }}
      >
        {t('preview.playhead.scrub')}
      </button>
      <input
        aria-label={t('preview.playhead.time')}
        type="number"
        min={0}
        max={86400000}
        step={1}
        disabled={disabled}
        value={position}
        className="w-28 rounded border bg-background px-2 py-1 tabular-nums"
        onChange={(event) => {
          const value = event.currentTarget.valueAsNumber;
          if (!Number.isSafeInteger(value) || value < 0 || value > 86400000) return;
          setPlaying(false);
          setPosition(value);
          setSampleTimeMs(value);
        }}
      />
      <span className="text-muted-foreground">ms</span>
      <button
        type="button"
        disabled={disabled}
        onClick={() => {
          if (!playing && position >= durationMs) {
            positionRef.current = 0;
            setPosition(0);
            setSampleTimeMs(0);
          }
          setPlaying(!playing);
        }}
      >
        {playing ? 'Pause' : 'Play'}
      </button>
      <button type="button" aria-pressed={loop} onClick={() => setLoop(!loop)}>
        Loop
      </button>
      <input
        aria-label="Timeline zoom"
        type="range"
        min={1}
        max={8}
        value={zoom}
        onChange={(event) => setZoom(event.currentTarget.valueAsNumber)}
      />
      <span className="tabular-nums text-muted-foreground">
        {start}–{end} ms
      </span>
      <input
        aria-label="Scrub playhead"
        className="min-w-0 flex-1"
        type="range"
        min={start}
        max={end}
        value={position}
        disabled={disabled}
        onChange={(event) => {
          const time = event.currentTarget.valueAsNumber;
          setPlaying(false);
          setPosition(time);
          setSampleTimeMs(time);
        }}
      />
    </div>
  );
}
