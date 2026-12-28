import { useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Plus, Trash2 } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { ColorField } from '@/components/ui/color-field';
import { Input } from '@/components/ui/input';
import {
  sampleMaterialCurve,
  sampleMaterialGradient,
} from '../../../shared/material-parameter-lut';
import {
  MATERIAL_CURVE_MAX_MAGNITUDE,
  MATERIAL_LUT_MAX_STOPS,
  materialCurveModeValues,
  type MaterialCurveStop,
  type MaterialGradientStop,
} from '../../../shared/project-schema/authoring-shaders';

type Rgba = MaterialGradientStop['rgba'];

const round = (value: number) => Math.round(value * 1000) / 1000;
const clamp = (value: number, min: number, max: number) => Math.min(max, Math.max(min, value));

function rgbaToHex(rgba: Rgba): string {
  return `#${rgba
    .map((channel) =>
      Math.round(clamp(channel, 0, 1) * 255)
        .toString(16)
        .padStart(2, '0'),
    )
    .join('')}`;
}

function hexToRgba(hex: string): Rgba | null {
  const digits = /^#([0-9a-f]{6}(?:[0-9a-f]{2})?)$/iu.exec(hex.trim())?.[1];
  if (!digits) return null;
  const channel = (index: number) =>
    index * 2 < digits.length
      ? round(Number.parseInt(digits.slice(index * 2, index * 2 + 2), 16) / 255)
      : 1;
  return [channel(0), channel(1), channel(2), channel(3)];
}

/** Commits while typing whenever the text is in range, and clamps it on blur. */
function StopNumber({
  value,
  min,
  max,
  label,
  onChange,
}: {
  value: number;
  min: number;
  max: number;
  label: string;
  onChange: (value: number) => void;
}) {
  const [draft, setDraft] = useState<string | null>(null);
  const parsed = draft === null || draft.trim() === '' ? Number.NaN : Number(draft);
  const inRange = Number.isFinite(parsed) && parsed >= min && parsed <= max;
  return (
    <Input
      type="number"
      step="any"
      min={min}
      max={max}
      aria-label={label}
      aria-invalid={draft !== null && !inRange}
      className="h-6"
      value={draft ?? String(value)}
      onChange={(event) => {
        const text = event.currentTarget.value;
        setDraft(text);
        const next = Number(text);
        if (text.trim() !== '' && next >= min && next <= max) onChange(next);
      }}
      onBlur={() => {
        if (Number.isFinite(parsed) && !inRange) onChange(clamp(parsed, min, max));
        setDraft(null);
      }}
    />
  );
}

export type ParameterLutEditorProps = { label: string } & (
  | {
      type: 'curve';
      stops: MaterialCurveStop[];
      onChange: (stops: MaterialCurveStop[]) => void;
    }
  | {
      type: 'gradient';
      stops: MaterialGradientStop[];
      onChange: (stops: MaterialGradientStop[]) => void;
    }
);

/** Edits the inline stops of a Curve or Gradient Material parameter. */
export function ParameterLutEditor(props: ParameterLutEditorProps) {
  const { t } = useTranslation('workspace');
  const { label } = props;
  const track = useRef<HTMLDivElement>(null);
  const [drag, setDrag] = useState<{ index: number; t: number } | null>(null);

  // Every edit below keeps the stops of its own type, so one untyped commit serves both.
  const commit = (stops: (MaterialCurveStop | MaterialGradientStop)[]) =>
    props.type === 'curve'
      ? props.onChange(stops as MaterialCurveStop[])
      : props.onChange(stops as MaterialGradientStop[]);
  const stops: (MaterialCurveStop | MaterialGradientStop)[] = props.stops;
  const full = stops.length >= MATERIAL_LUT_MAX_STOPS;
  // A stop moves only between its neighbours, which keeps the order and the edited row in place.
  const range = (index: number) => ({
    min: stops[index - 1]?.t ?? 0,
    max: stops[index + 1]?.t ?? 1,
  });
  const patch = (index: number, change: Partial<MaterialCurveStop & MaterialGradientStop>) =>
    commit(stops.map((stop, at) => (at === index ? { ...stop, ...change } : stop)));
  const move = (index: number, position: number) => {
    const { min, max } = range(index);
    const next = round(clamp(position, min, max));
    if (next !== stops[index].t && next >= min && next <= max) patch(index, { t: next });
  };
  const positionAt = (clientX: number) => {
    const bounds = track.current?.getBoundingClientRect();
    return bounds && bounds.width > 0 ? clamp((clientX - bounds.left) / bounds.width, 0, 1) : 0;
  };
  const insert = (position: number) => {
    if (full) return;
    const at = round(position);
    const next = stops.findIndex((stop) => stop.t > at);
    const index = next < 0 ? stops.length : next;
    const added =
      props.type === 'curve'
        ? {
            t: at,
            value: round(sampleMaterialCurve(props.stops, at)),
            mode: props.stops[Math.max(0, index - 1)].mode,
          }
        : { t: at, rgba: sampleMaterialGradient(props.stops, at).map(round) as Rgba };
    commit([...stops.slice(0, index), added, ...stops.slice(index)]);
  };
  const insertInWidestGap = () => {
    const edges = [0, ...stops.map((stop) => stop.t), 1];
    let widest = 0;
    for (let index = 1; index < edges.length - 1; index += 1)
      if (edges[index + 1] - edges[index] > edges[widest + 1] - edges[widest]) widest = index;
    insert((edges[widest] + edges[widest + 1]) / 2);
  };

  const shown = drag
    ? stops.map((stop, index) => (index === drag.index ? { ...stop, t: drag.t } : stop))
    : stops;
  const columns = Array.from({ length: 33 }, (_, index) => index / 32);
  let background: string | undefined;
  let curvePath: string | null = null;
  if (props.type === 'gradient') {
    background = `linear-gradient(to right, ${columns
      .map((t) => rgbaToHex(sampleMaterialGradient(shown as MaterialGradientStop[], t)))
      .join(', ')})`;
  } else {
    const values = (shown as MaterialCurveStop[]).map((stop) => stop.value);
    const low = Math.min(...values);
    const span = Math.max(...values) - low;
    curvePath = columns
      .map((t) => {
        const value = sampleMaterialCurve(shown as MaterialCurveStop[], t);
        return `${t * 100},${span > 0 ? 38 - ((value - low) / span) * 36 : 20}`;
      })
      .join(' ');
  }

  return (
    <div className="min-w-0 space-y-1.5" role="group" aria-label={label}>
      <div
        ref={track}
        className="relative mb-3 h-10 cursor-copy rounded border bg-muted/30"
        style={{ background }}
        title={full ? t('parameterLut.full') : t('parameterLut.addHint')}
        onClick={(event) => {
          if (event.target === event.currentTarget) insert(positionAt(event.clientX));
        }}
      >
        {curvePath ? (
          <svg
            className="pointer-events-none absolute inset-0 size-full"
            viewBox="0 0 100 40"
            preserveAspectRatio="none"
            aria-hidden="true"
          >
            <polyline
              points={curvePath}
              fill="none"
              stroke="currentColor"
              strokeWidth={1.5}
              vectorEffect="non-scaling-stroke"
            />
          </svg>
        ) : null}
        {shown.map((stop, index) => (
          <button
            key={index}
            type="button"
            role="slider"
            aria-label={t('parameterLut.moveStop', { index: index + 1 })}
            aria-valuemin={range(index).min}
            aria-valuemax={range(index).max}
            aria-valuenow={stop.t}
            className="absolute -bottom-2 size-3 -translate-x-1/2 cursor-ew-resize touch-none rounded-full border-2 border-background bg-foreground outline-none focus-visible:ring-2 focus-visible:ring-ring"
            style={{ left: `${stop.t * 100}%` }}
            onPointerDown={(event) => {
              if (event.button !== 0) return;
              event.currentTarget.setPointerCapture?.(event.pointerId);
              setDrag({ index, t: stop.t });
            }}
            onPointerMove={(event) => {
              if (drag?.index !== index) return;
              const { min, max } = range(index);
              setDrag({ index, t: clamp(positionAt(event.clientX), min, max) });
            }}
            onPointerUp={() => {
              if (drag?.index !== index) return;
              setDrag(null);
              move(index, drag.t);
            }}
            onPointerCancel={() => setDrag(null)}
            onKeyDown={(event) => {
              if (event.key === 'Escape' && drag) setDrag(null);
              const step = event.shiftKey ? 0.1 : 0.01;
              if (event.key === 'ArrowLeft') move(index, stop.t - step);
              else if (event.key === 'ArrowRight') move(index, stop.t + step);
              else if (event.key === 'Delete' && stops.length > 1)
                commit(stops.filter((_, at) => at !== index));
              else return;
              event.preventDefault();
            }}
          />
        ))}
      </div>
      {shown.map((stop, index) => (
        <div
          key={index}
          className="grid grid-cols-[4.5rem_minmax(5rem,1fr)_auto_auto] items-center gap-1.5"
        >
          <StopNumber
            label={t('parameterLut.position', { index: index + 1 })}
            value={round(stop.t)}
            {...range(index)}
            onChange={(next) => patch(index, { t: next })}
          />
          {'rgba' in stop ? (
            <ColorField
              compact
              clearable={false}
              ariaLabel={t('parameterLut.color', { index: index + 1 })}
              value={rgbaToHex(stop.rgba)}
              onValueChange={(next) => {
                const rgba = next === null ? null : hexToRgba(next);
                if (!rgba) return false;
                patch(index, { rgba });
              }}
            />
          ) : (
            <StopNumber
              label={t('parameterLut.value', { index: index + 1 })}
              value={stop.value}
              min={-MATERIAL_CURVE_MAX_MAGNITUDE}
              max={MATERIAL_CURVE_MAX_MAGNITUDE}
              onChange={(next) => patch(index, { value: next })}
            />
          )}
          {'mode' in stop ? (
            <select
              className="h-6 rounded border bg-background px-1 text-xs"
              aria-label={t('parameterLut.mode', { index: index + 1 })}
              value={stop.mode}
              onChange={(event) =>
                patch(index, { mode: event.currentTarget.value as MaterialCurveStop['mode'] })
              }
            >
              {materialCurveModeValues.map((mode) => (
                <option key={mode} value={mode}>
                  {t(`parameterLut.modes.${mode}`)}
                </option>
              ))}
            </select>
          ) : (
            <span className="w-9 text-right font-mono text-[10px] text-muted-foreground">
              {Math.round(stop.rgba[3] * 100)}%
            </span>
          )}
          <Button
            type="button"
            size="sm"
            variant="ghost"
            className="size-6 p-0"
            aria-label={t('parameterLut.deleteStop', { index: index + 1 })}
            disabled={stops.length <= 1}
            onClick={() => commit(stops.filter((_, at) => at !== index))}
          >
            <Trash2 className="size-3" />
          </Button>
        </div>
      ))}
      <Button
        type="button"
        size="sm"
        variant="outline"
        className="h-6 px-2 text-xs"
        disabled={full}
        onClick={insertInWidestGap}
      >
        <Plus className="size-3" />
        {t('parameterLut.addStop')}
      </Button>
    </div>
  );
}
