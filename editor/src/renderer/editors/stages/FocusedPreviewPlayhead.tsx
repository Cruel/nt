import { useEffect, useState, useRef, type ReactNode } from 'react';
import { useTranslation } from 'react-i18next';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { useFocusedPreviewSampleTime } from '@/preview/use-focused-preview-sample-time';

export type TimelineView = { start: number; end: number; sample: number | null; position: number };

export function FocusedPreviewPlayhead({
  lease,
  generation,
  onError,
  durationMs = 1000,
  onViewChange,
  onPlayingChange,
  autoPlay = false,
  neutralLabel = false,
  initialSampleTimeMs,
  holdReplay = false,
  liveRequest = 0,
  holdRequest = 0,
  onRelease,
  children,
}: {
  lease: PreviewHostLease | null;
  generation: number | undefined;
  onError: (message: string) => void;
  durationMs?: number;
  onViewChange?: (view: TimelineView) => void;
  onPlayingChange?: (playing: boolean) => void;
  autoPlay?: boolean;
  neutralLabel?: boolean;
  initialSampleTimeMs?: number | null;
  holdReplay?: boolean;
  /** Each new value returns the preview to its live clock. */
  liveRequest?: number;
  /** Each new value stops the preview at the playhead. */
  holdRequest?: number;
  /** The preview starts to play or returns to its live clock. */
  onRelease?: () => void;
  children?: ReactNode;
}) {
  const { t } = useTranslation('workspace');
  const [sampleTimeMs, setSampleTimeMs] = useState<number | null>(
    initialSampleTimeMs !== undefined ? initialSampleTimeMs : autoPlay ? 0 : null,
  );
  const [position, setPosition] = useState(0);
  const [playing, setPlaying] = useState(autoPlay);
  const [loop, setLoop] = useState(false);
  const [zoom, setZoom] = useState(1);
  useEffect(() => {
    onPlayingChange?.(playing);
    return () => onPlayingChange?.(false);
  }, [playing, onPlayingChange]);
  const positionRef = useRef(position);
  positionRef.current = position;
  const releaseRef = useRef(onRelease);
  releaseRef.current = onRelease;
  useEffect(() => {
    if (!liveRequest) return;
    setPlaying(false);
    setSampleTimeMs(null);
    releaseRef.current?.();
  }, [liveRequest]);
  useEffect(() => {
    if (!holdRequest) return;
    setPlaying(false);
    setSampleTimeMs(positionRef.current);
  }, [holdRequest]);
  const total = Math.max(1, durationMs, position);
  const width = Math.max(1, Math.ceil(total / zoom));
  const start = Math.max(0, Math.min(total - width, Math.floor(position / width) * width));
  const end = start + width;
  useEffect(() => {
    onViewChange?.({ start, end, sample: sampleTimeMs, position });
  }, [start, end, sampleTimeMs, position, onViewChange]);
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
  useFocusedPreviewSampleTime(
    lease,
    generation,
    sampleTimeMs,
    onError,
    undefined,
    initialSampleTimeMs ?? null,
    holdReplay,
  );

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
          onRelease?.();
        }}
      >
        {neutralLabel ? t('stageModel.neutral') : t('preview.playhead.live')}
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
          if (!playing) onRelease?.();
          setPlaying(!playing);
        }}
      >
        {playing ? 'Pause' : 'Play'}
      </button>
      <button type="button" aria-pressed={loop} onClick={() => setLoop(!loop)}>
        Loop
      </button>
      {children}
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
