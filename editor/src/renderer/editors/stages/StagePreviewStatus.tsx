import { LoaderCircle } from 'lucide-react';
import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';

export function StagePreviewStatus({
  showVideoHint,
  compact = false,
}: {
  showVideoHint: boolean;
  compact?: boolean;
}) {
  const { t } = useTranslation('workspace');
  const [seconds, setSeconds] = useState<number | null>(null);

  useEffect(() => {
    const start = performance.now();
    const update = () => {
      const elapsed = performance.now() - start;
      setSeconds(Math.floor(elapsed / 1000));
      // A timer can wake just before the next whole second. Reschedule from
      // elapsed time so the first tick cannot be lost for another second.
      timer = window.setTimeout(update, Math.ceil(1000 - (elapsed % 1000)));
    };
    // Fast edits and cache hits should never shift the viewport or flash a spinner.
    let timer = window.setTimeout(update, 400);
    return () => window.clearTimeout(timer);
  }, []);

  if (seconds === null) return null;
  if (compact) {
    return (
      <div
        role="status"
        title={showVideoHint ? t('stageShell.videoPreparationHint') : undefined}
        className="pointer-events-none inline-flex h-6 shrink-0 items-center gap-1.5 whitespace-nowrap rounded border border-border/60 bg-background/90 px-2 text-xs text-muted-foreground shadow-sm"
      >
        <LoaderCircle className="size-3.5 shrink-0 motion-safe:animate-spin" aria-hidden="true" />
        <span className="font-medium">{t('stageShell.preparingPreview')}</span>
        {seconds > 0 && (
          <span aria-hidden="true" className="tabular-nums">
            {Math.floor(seconds / 60)}:{String(seconds % 60).padStart(2, '0')}
          </span>
        )}
      </div>
    );
  }
  return (
    <div
      role="status"
      className="pointer-events-none absolute inset-0 z-10 flex items-center justify-center gap-2 overflow-hidden px-3 py-2 text-xs text-zinc-100"
    >
      <LoaderCircle className="size-4 shrink-0 motion-safe:animate-spin" aria-hidden="true" />
      <div>
        <span className="font-medium">{t('stageShell.preparingPreview')}</span>
        {seconds > 0 && (
          <span aria-hidden="true" className="ml-2 tabular-nums">
            {Math.floor(seconds / 60)}:{String(seconds % 60).padStart(2, '0')}
          </span>
        )}
        {showVideoHint && (
          <p className="mt-0.5 opacity-80">{t('stageShell.videoPreparationHint')}</p>
        )}
      </div>
    </div>
  );
}
