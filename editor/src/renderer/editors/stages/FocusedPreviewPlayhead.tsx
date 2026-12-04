import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { PreviewHostLease } from '@/preview/preview-host-pool';

// Host leases may be retained across editor remounts. Do not restart the
// sequence at one while the same native document is still resident.
let nextSampleRequest = 0;

export function FocusedPreviewPlayhead({
  lease,
  generation,
  onError,
}: {
  lease: PreviewHostLease | null;
  generation: number | undefined;
  onError: (message: string) => void;
}) {
  const { t } = useTranslation('workspace');
  const [sampleTimeMs, setSampleTimeMs] = useState<number | null>(null);
  const [position, setPosition] = useState(0);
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

  const disabled = !lease || !generation;
  return (
    <div className="flex items-center gap-2 border-t px-3 py-1 text-xs">
      <button
        type="button"
        disabled={disabled}
        aria-pressed={sampleTimeMs === null}
        className="rounded px-2 py-1 aria-pressed:bg-accent disabled:opacity-50"
        onClick={() => setSampleTimeMs(null)}
      >
        {t('preview.playhead.live')}
      </button>
      <button
        type="button"
        disabled={disabled}
        aria-pressed={sampleTimeMs !== null}
        className="rounded px-2 py-1 aria-pressed:bg-accent disabled:opacity-50"
        onClick={() => setSampleTimeMs(position)}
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
          setPosition(value);
          setSampleTimeMs(value);
        }}
      />
      <span className="text-muted-foreground">ms</span>
    </div>
  );
}
