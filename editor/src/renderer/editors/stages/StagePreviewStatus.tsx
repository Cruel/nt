import { LoaderCircle } from 'lucide-react';
import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';

export function StagePreviewStatus({
  hasVideo,
  refreshing,
}: {
  hasVideo: boolean;
  refreshing: boolean;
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
  // A resident iframe sits above the editor layer. Keep its update notice outside its measured rect.
  return (
    <div
      role="status"
      className={`pointer-events-none flex items-center justify-center gap-2 overflow-hidden px-3 py-2 text-xs ${
        refreshing ? 'bg-muted text-foreground' : 'absolute inset-0 z-10 text-zinc-100'
      }`}
    >
      <LoaderCircle className="size-4 shrink-0 motion-safe:animate-spin" aria-hidden="true" />
      <div>
        <span className="font-medium">{t('stageShell.preparingPreview')}</span>
        {seconds > 0 && (
          <span aria-hidden="true" className="ml-2 tabular-nums">
            {Math.floor(seconds / 60)}:{String(seconds % 60).padStart(2, '0')}
          </span>
        )}
        {hasVideo && <p className="mt-0.5 opacity-80">{t('stageShell.videoPreparationHint')}</p>}
      </div>
    </div>
  );
}
