import { useCallback, useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import type { PreviewHostLease } from '@/preview/preview-host-pool';

let nextRequest = 0;
const maxTime = 86_400_000;
type Action = 'sample' | 'advance' | 'click' | 'replay';

/** The browser only owns the requested clock. All pacing, page and reveal
 * decisions are native, and every command is fenced by the applied document. */
export function TypographyPreviewControls({
  lease,
  generation,
  onError,
}: {
  lease: PreviewHostLease | null;
  generation: number | undefined;
  onError: (message: string) => void;
}) {
  const { t } = useTranslation('workspace');
  const [time, setTime] = useState(0);
  const position = useRef(0);
  const [playing, setPlaying] = useState(true);
  const [epoch, setEpoch] = useState(0);
  const enabled = !!lease && !!generation;
  const identity = useRef({ lease, generation });
  identity.current = { lease, generation };
  const send = useCallback(
    async (action: Action, sample: number) => {
      if (!lease || !generation) return false;
      try {
        await lease.send((controller) =>
          controller.setFocusedPreviewSampleTime(generation, ++nextRequest, sample, action),
        );
        return true;
      } catch (reason) {
        if (identity.current.lease === lease && identity.current.generation === generation) {
          onError(reason instanceof Error ? reason.message : String(reason));
          setPlaying(false);
        }
        return false;
      }
    },
    [lease, generation, onError],
  );
  function sample(value: number, action: Action) {
    if (!enabled || !Number.isSafeInteger(value) || value < 0 || value > maxTime) return;
    position.current = value;
    setTime(value);
    void send(action, value);
  }
  useEffect(() => {
    if (!enabled || !playing) return;
    let cancelled = false;
    let frame = 0;
    const start = performance.now();
    const offset = position.current;
    const tick = (now: number) => {
      if (cancelled) return;
      const next = Math.min(maxTime, Math.max(position.current, Math.round(offset + now - start)));
      position.current = next;
      setTime(next);
      void send('advance', next).then((ok) => {
        if (!ok || cancelled) return;
        if (next === maxTime) setPlaying(false);
        else frame = requestAnimationFrame(tick);
      });
    };
    frame = requestAnimationFrame(tick);
    return () => {
      cancelled = true;
      cancelAnimationFrame(frame);
    };
  }, [enabled, playing, send, epoch]);
  return (
    <div className="flex flex-wrap items-center gap-2 border-b px-3 py-2 text-xs">
      <Button
        size="sm"
        variant="outline"
        disabled={!enabled || playing}
        onClick={() => setPlaying(true)}
      >
        {t('typographyEditor.play')}
      </Button>
      <Button
        size="sm"
        variant="outline"
        disabled={!enabled || !playing}
        onClick={() => setPlaying(false)}
      >
        {t('typographyEditor.pause')}
      </Button>
      <Button
        size="sm"
        variant="outline"
        disabled={!enabled}
        onClick={() => {
          sample(0, 'replay');
          setEpoch((previous) => previous + 1);
          setPlaying(true);
        }}
      >
        {t('typographyEditor.replay')}
      </Button>
      <Button
        size="sm"
        variant="outline"
        disabled={!enabled}
        onClick={() => {
          void send('click', position.current);
        }}
      >
        {t('typographyEditor.clickContinue')}
      </Button>
      <label className="flex items-center gap-1">
        {t('typographyEditor.scrub')}
        <Input
          className="w-24"
          type="number"
          min={0}
          max={maxTime}
          step={1}
          disabled={!enabled}
          value={time}
          onChange={(event) => {
            setPlaying(false);
            sample(event.currentTarget.valueAsNumber, 'sample');
          }}
        />
        {t('typographyEditor.milliseconds')}
      </label>
      <input
        type="range"
        aria-label={t('typographyEditor.scrubAria')}
        className="min-w-24 flex-1"
        min={0}
        max={Math.min(maxTime, Math.max(30_000, Math.ceil(time / 30_000) * 30_000))}
        value={time}
        disabled={!enabled}
        onChange={(event) => {
          setPlaying(false);
          sample(event.currentTarget.valueAsNumber, 'sample');
        }}
      />
    </div>
  );
}
