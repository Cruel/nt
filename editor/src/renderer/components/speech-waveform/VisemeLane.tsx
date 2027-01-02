import { forwardRef, useImperativeHandle, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { cn } from '@/lib/utils';
import {
  visemeNames,
  visemeTrackMaxKeyframes,
  type SpeechRecording,
  type SpeechSidecar,
  type Viseme,
  type VisemeKeyframe,
  type VisemeTrack,
} from '../../../shared/project-schema/authoring-speech';
import {
  exportSpeechSidecarJson,
  importSpeechSidecarJson,
  withVisemeTrack,
} from './speech-waveform-model';
import type { SpeechWaveformPosition } from './SpeechWaveformEditor';

const EMPTY_FRAMES: readonly VisemeKeyframe[] = [];

export interface VisemeLaneActions {
  commit: (
    track: VisemeTrack | undefined,
    recording: SpeechRecording,
    trackRecording?: SpeechRecording,
  ) => Promise<boolean>;
  generate: (contentHash: string) => Promise<boolean>;
}

export interface VisemeLaneTabState {
  selectedTime: number | null;
  viseme: Viseme;
}

export interface VisemeLaneHandle {
  captureTabState(): VisemeLaneTabState;
  restoreTabState(state: unknown): void;
}

export interface VisemeLaneProps {
  position: SpeechWaveformPosition;
  sidecar: SpeechSidecar | undefined;
  actions: VisemeLaneActions;
}

export const VisemeLane = forwardRef<VisemeLaneHandle, VisemeLaneProps>(function VisemeLane(
  { position, sidecar, actions },
  ref,
) {
  const { t } = useTranslation('workspace', { keyPrefix: 'speechWaveform.visemes' });
  const { timeMs, viewStartMs, viewEndMs, recording, contentHash, seek } = position;
  const track = sidecar?.visemeTrack;
  const frames = track?.keyframes ?? EMPTY_FRAMES;
  const source = track?.recording ?? sidecar?.recording;
  const current = recording ?? sidecar?.recording;
  const owner = track ? source : current;
  const stale = Boolean(
    track && source && (track.recording || source.fingerprint !== current?.fingerprint),
  );
  const [selectedTime, setSelectedTime] = useState<number | null>(null);
  const [viseme, setViseme] = useState<Viseme>('aa');
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState(false);
  const pending = useRef(false);
  const input = useRef<HTMLInputElement>(null);

  useImperativeHandle(
    ref,
    () => ({
      captureTabState: () => ({
        selectedTime,
        viseme,
      }),
      restoreTabState: (value) => {
        if (!value || typeof value !== 'object' || Array.isArray(value)) return;
        const candidate = value as Record<string, unknown>;
        if (
          typeof candidate.selectedTime === 'number' &&
          Number.isFinite(candidate.selectedTime) &&
          candidate.selectedTime >= 0 &&
          candidate.selectedTime <= 86_400_000
        ) {
          const rounded = Math.round(candidate.selectedTime);
          setSelectedTime(frames.some((frame) => frame.timeMs === rounded) ? rounded : null);
        } else {
          setSelectedTime(null);
        }
        if (
          typeof candidate.viseme === 'string' &&
          (visemeNames as readonly string[]).includes(candidate.viseme)
        ) {
          setViseme(candidate.viseme as Viseme);
        } else {
          setViseme('aa');
        }
      },
    }),
    [frames, selectedTime, viseme],
  );
  const selectedIndex = useMemo(
    () => frames.findIndex((frame) => frame.timeMs === selectedTime),
    [frames, selectedTime],
  );
  const selected = frames[selectedIndex];
  const previous = selectedIndex > 0 ? frames[selectedIndex - 1] : undefined;
  const next = frames[selectedIndex + 1];
  const visible = useMemo(() => {
    // Markers that overlap at this zoom share one marker. Step controls still reach every frame.
    const columns = new Map<number, VisemeKeyframe>();
    for (const frame of frames) {
      if (frame.timeMs < viewStartMs || frame.timeMs > viewEndMs) continue;
      const column = Math.round(((frame.timeMs - viewStartMs) * 384) / (viewEndMs - viewStartMs));
      if (!columns.has(column) || frame === selected) columns.set(column, frame);
    }
    return [...columns.values()];
  }, [frames, selected, viewStartMs, viewEndMs]);
  const frameTimes = useMemo(() => new Set(frames.map((frame) => frame.timeMs)), [frames]);
  function select(frame: VisemeKeyframe) {
    setSelectedTime(frame.timeMs);
    setViseme(visemeNames.find((name) => frame.weights[name] !== undefined) ?? 'aa');
    seek(frame.timeMs);
  }
  const canInsert = Boolean(
    owner &&
    frames.length < visemeTrackMaxKeyframes &&
    timeMs <= owner.durationMs &&
    !frameTimes.has(timeMs),
  );

  async function run(operation: () => Promise<boolean>) {
    if (pending.current) return;
    pending.current = true;
    setBusy(true);
    setError(false);
    try {
      if (!(await operation())) setError(true);
    } catch {
      setError(true);
    } finally {
      pending.current = false;
      setBusy(false);
    }
  }

  function update(next: VisemeKeyframe[], selection: number | null) {
    if (!current || !owner) return;
    const keyframes = next.sort((a, b) => a.timeMs - b.timeMs);
    void run(async () => {
      const ok = await actions.commit(
        keyframes.length ? { generator: track?.generator ?? 'manual', keyframes } : undefined,
        current,
        owner,
      );
      if (ok) setSelectedTime(selection);
      return ok;
    });
  }

  function changeSelected(next: VisemeKeyframe) {
    if (!selected) return;
    update(
      frames.map((frame) => (frame === selected ? next : frame)),
      next.timeMs,
    );
  }

  function exportTrack() {
    if (!sidecar || !track || !source) return;
    const payload = withVisemeTrack(undefined, sidecar.recording, track, source);
    const url = URL.createObjectURL(
      new Blob([exportSpeechSidecarJson(payload)], { type: 'application/json' }),
    );
    const anchor = document.createElement('a');
    anchor.href = url;
    anchor.download = 'visemes.speech.json';
    anchor.click();
    URL.revokeObjectURL(url);
  }

  return (
    <section className="space-y-2 rounded border p-2 text-xs" aria-label={t('title')}>
      <div className="flex flex-wrap items-center gap-2">
        <h4 className="mr-auto font-medium">{t('title')}</h4>
        <Button
          size="sm"
          variant="outline"
          disabled={busy || !contentHash}
          onClick={() => {
            if (contentHash) void run(() => actions.generate(contentHash));
          }}
        >
          {t('generate')}
        </Button>
        <Button
          size="sm"
          variant="outline"
          disabled={busy || !current}
          onClick={() => input.current?.click()}
        >
          {t('import')}
        </Button>
        <Button size="sm" variant="outline" disabled={!track} onClick={exportTrack}>
          {t('export')}
        </Button>
        <input
          type="file"
          accept=".json,application/json"
          hidden
          ref={input}
          onChange={(event) => {
            const file = event.currentTarget.files?.[0];
            event.currentTarget.value = '';
            if (!file || !current) return;
            void run(async () => {
              if (file.size > 16 * 1024 * 1024) return false;
              const imported = importSpeechSidecarJson(await file.text());
              if (!imported.ok || !imported.sidecar.visemeTrack) return false;
              const importedTrack = imported.sidecar.visemeTrack;
              return actions.commit(
                importedTrack,
                current,
                importedTrack.recording ?? imported.sidecar.recording,
              );
            });
          }}
        />
      </div>
      {stale && (
        <div className="flex flex-wrap items-center gap-2">
          <span role="status">{t('stale')}</span>
          <Button
            size="sm"
            variant="outline"
            disabled={busy || !recording || !track || frames.at(-1)!.timeMs > recording.durationMs}
            onClick={() => {
              if (recording && track) void run(() => actions.commit(track, recording));
            }}
          >
            {t('accept')}
          </Button>
          <Button
            size="sm"
            variant="outline"
            disabled={busy || !current}
            onClick={() => {
              if (current) void run(() => actions.commit(undefined, current));
            }}
          >
            {t('discard')}
          </Button>
        </div>
      )}
      <div
        className="relative h-8 overflow-hidden rounded bg-muted"
        onPointerDown={(event) => {
          const rect = event.currentTarget.getBoundingClientRect();
          if (rect.width > 0)
            seek(
              viewStartMs + ((event.clientX - rect.left) / rect.width) * (viewEndMs - viewStartMs),
            );
        }}
      >
        {timeMs >= viewStartMs && timeMs <= viewEndMs && (
          <span
            className="pointer-events-none absolute inset-y-0 w-px bg-primary"
            style={{ left: `${((timeMs - viewStartMs) / (viewEndMs - viewStartMs)) * 100}%` }}
          />
        )}
        {visible.map((frame) => (
          <button
            type="button"
            key={frame.timeMs}
            aria-label={t(frame.locked ? 'lockedKeyframe' : 'keyframe', { time: frame.timeMs })}
            aria-pressed={selectedTime === frame.timeMs}
            className={cn(
              'absolute top-1/2 -translate-x-1/2 -translate-y-1/2 rounded border px-1 py-0.5 leading-tight',
              selectedTime === frame.timeMs
                ? 'bg-primary text-primary-foreground'
                : 'bg-background',
            )}
            style={{
              left: `${((frame.timeMs - viewStartMs) / (viewEndMs - viewStartMs)) * 100}%`,
            }}
            onPointerDown={(event) => event.stopPropagation()}
            onClick={() => select(frame)}
          >
            {frame.locked ? '◆' : '◇'}
          </button>
        ))}
      </div>
      <div className="flex flex-wrap items-end gap-2">
        <Button
          size="sm"
          variant="outline"
          disabled={!previous}
          onClick={() => {
            if (previous) select(previous);
          }}
        >
          {t('previous')}
        </Button>
        <Button
          size="sm"
          variant="outline"
          disabled={!next}
          onClick={() => {
            if (next) select(next);
          }}
        >
          {t('next')}
        </Button>
        <Label>
          {t('shape')}
          <Select value={viseme} onValueChange={(value) => setViseme(value as Viseme)}>
            {visemeNames.map((name) => (
              <SelectItem key={name} value={name}>
                {name}
              </SelectItem>
            ))}
          </Select>
        </Label>
        <Button
          size="sm"
          variant="outline"
          disabled={busy || !canInsert}
          onClick={() => {
            update([...frames, { timeMs, weights: { [viseme]: 1 } }], timeMs);
          }}
        >
          {t('add')}
        </Button>
        {selected && (
          <>
            <Label>
              {t('time')}
              <Input
                key={selected.timeMs}
                className="w-24"
                type="number"
                min={0}
                max={owner?.durationMs}
                step={1}
                defaultValue={selected.timeMs}
                disabled={busy || selected.locked}
                onKeyDown={(event) => {
                  if (event.key === 'Enter') event.currentTarget.blur();
                }}
                onBlur={(event) => {
                  const next = event.currentTarget.valueAsNumber;
                  if (next === selected.timeMs) return;
                  if (
                    Number.isInteger(next) &&
                    next >= 0 &&
                    next <= (owner?.durationMs ?? 0) &&
                    !frameTimes.has(next)
                  ) {
                    changeSelected({ ...selected, timeMs: next });
                  } else {
                    event.currentTarget.value = String(selected.timeMs);
                    setError(true);
                  }
                }}
              />
            </Label>
            <Label>
              {t('weight')}
              <Input
                key={`${selected.timeMs}:${viseme}:${selected.weights[viseme] ?? 0}`}
                className="w-20"
                type="number"
                min={0}
                max={1}
                step={0.01}
                defaultValue={selected.weights[viseme] ?? 0}
                disabled={busy || selected.locked}
                onKeyDown={(event) => {
                  if (event.key === 'Enter') event.currentTarget.blur();
                }}
                onBlur={(event) => {
                  const weight = event.currentTarget.valueAsNumber;
                  const oldWeight = selected.weights[viseme] ?? 0;
                  if (weight === oldWeight) return;
                  if (!Number.isFinite(weight) || weight < 0 || weight > 1) {
                    event.currentTarget.value = String(oldWeight);
                    setError(true);
                    return;
                  }
                  const weights = { ...selected.weights };
                  if (weight === 0) delete weights[viseme];
                  else weights[viseme] = weight;
                  changeSelected({ ...selected, weights });
                }}
              />
            </Label>
            <Button
              size="sm"
              variant="outline"
              disabled={
                busy ||
                !canInsert ||
                timeMs <= selected.timeMs ||
                Boolean(next && next.timeMs < timeMs)
              }
              onClick={() => update([...frames, { timeMs, weights: selected.weights }], timeMs)}
            >
              {t('hold')}
            </Button>
            <Button
              size="sm"
              variant="outline"
              disabled={busy}
              onClick={() =>
                changeSelected({
                  timeMs: selected.timeMs,
                  weights: selected.weights,
                  ...(selected.locked ? {} : { locked: true }),
                })
              }
            >
              {t(selected.locked ? 'unlock' : 'lock')}
            </Button>
            <Button
              size="sm"
              variant="outline"
              disabled={busy || selected.locked}
              onClick={() =>
                update(
                  frames.filter((frame) => frame !== selected),
                  null,
                )
              }
            >
              {t('delete')}
            </Button>
          </>
        )}
      </div>
      {busy && <p role="status">{t('working')}</p>}
      {error && (
        <p className="text-destructive" role="alert">
          {t('failed')}
        </p>
      )}
    </section>
  );
});
