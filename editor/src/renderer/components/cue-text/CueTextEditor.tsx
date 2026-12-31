import {
  Aperture,
  AudioLines,
  Camera,
  Clapperboard,
  Drama,
  Hand,
  Image,
  type LucideIcon,
  Mic,
  Move3d,
  SlidersHorizontal,
  Smile,
  Video,
} from 'lucide-react';
import {
  Fragment,
  useLayoutEffect,
  useMemo,
  useRef,
  useState,
  type KeyboardEvent,
  type PointerEvent,
  type ReactNode,
} from 'react';
import { useTranslation } from 'react-i18next';

import { Button } from '@/components/ui/button';
import { cn } from '@/lib/utils';
import type { CuePosition } from '../../../shared/project-schema/displayed-text';
import {
  layoutCues,
  moveCueEdge,
  nextWordBoundary,
  selectionRange,
  wordAt,
  type CueEdge,
  type CueTextSelection,
  type PlacedCue,
} from './cue-text-model';

const cueStyles: Record<string, { icon: LucideIcon; color: string }> = {
  'speaker-expression': { icon: Smile, color: '#d97706' },
  voice: { icon: Mic, color: '#2563eb' },
  'sound-effect': { icon: AudioLines, color: '#0891b2' },
  stage: { icon: Drama, color: '#7c3aed' },
  media: { icon: Image, color: '#c026d3' },
  gesture: { icon: Hand, color: '#16a34a' },
  camera: { icon: Camera, color: '#dc2626' },
  'audio-filter': { icon: SlidersHorizontal, color: '#0d9488' },
  'model-playback': { icon: Clapperboard, color: '#4f46e5' },
  'set-stage-camera': { icon: Video, color: '#be123c' },
  'set-stage-transform': { icon: Move3d, color: '#4d7c0f' },
  'set-camera-lens': { icon: Aperture, color: '#a16207' },
};
const fallbackStyle = { icon: Clapperboard, color: '#64748b' };

const iconRowHeight = 18;
const spanRowHeight = 6;
const textHeight = 22;

export interface CueTextIssue {
  cueId: string | null;
  message: string;
}

interface Drag {
  cue: PlacedCue;
  edge: CueEdge;
  origin: number;
  position: CuePosition;
}

/** Maps a pointer to the nearest displayed boundary through the rendered text itself. */
function boundaryAtPoint(root: HTMLElement, units: readonly string[], x: number, y: number) {
  const owner = root.ownerDocument;
  const caret = owner.caretPositionFromPoint?.(x, y);
  const segment = (
    caret?.offsetNode instanceof Element ? caret.offsetNode : caret?.offsetNode.parentElement
  )?.closest<HTMLElement>('[data-cue-text-start]');
  if (!caret || !segment || !root.contains(segment)) return null;
  let unit = Number(segment.dataset.cueTextStart);
  let offset = caret.offset;
  while (offset > 0 && unit < units.length) {
    const size = units[unit]!.length;
    if (offset * 2 < size) break;
    offset -= size;
    ++unit;
  }
  return unit;
}

/**
 * Shows displayed text with its cues: icons above, one highlight row per overlapping span below.
 * The prose is never editable here and never contains cue markup.
 */
export function CueTextEditor({
  label,
  units,
  cues,
  issues = [],
  selection,
  selectedCueId,
  disabled = false,
  onSelectionChange,
  onSelectCue,
  onPlace,
  onRemove,
  children,
}: {
  label: string;
  /** One label per displayed character, icon or Message argument. */
  units: readonly string[];
  cues: readonly PlacedCue[];
  issues?: readonly CueTextIssue[];
  selection: CueTextSelection;
  selectedCueId: string | null;
  disabled?: boolean;
  onSelectionChange: (selection: CueTextSelection) => void;
  onSelectCue: (cueId: string) => void;
  onPlace: (cueId: string, position: CuePosition) => void;
  onRemove?: (cueId: string) => void;
  children?: ReactNode;
}) {
  const { t } = useTranslation('workspace');
  const root = useRef<HTMLDivElement>(null);
  const selecting = useRef(false);
  /** The mark that keeps keyboard focus when moving it mounts it at another boundary. */
  const refocus = useRef<string | null>(null);
  const [drag, setDrag] = useState<Drag | null>(null);
  const length = units.length;
  const clamp = (value: number) => Math.min(Math.max(value, 0), length);
  const range = selectionRange({
    anchor: clamp(selection.anchor),
    focus: clamp(selection.focus),
  });
  const shown = useMemo(
    () => cues.map((cue) => (drag?.cue.id === cue.id ? { ...cue, position: drag.position } : cue)),
    [cues, drag],
  );
  const layout = layoutCues(shown, length, [range.start, range.end]);
  const lineHeight =
    textHeight + layout.iconRowCount * iconRowHeight + layout.spanRowCount * spanRowHeight + 6;

  const boundaryAt = (event: PointerEvent) =>
    root.current ? boundaryAtPoint(root.current, units, event.clientX, event.clientY) : null;
  const place = (cue: PlacedCue, position: CuePosition) => {
    if (position.start !== cue.position.start || position.end !== cue.position.end)
      onPlace(cue.id, position);
  };

  const dragProps = (cue: PlacedCue, edge: CueEdge) => ({
    'data-cue-mark': `${edge}:${cue.id}`,
    onPointerDown: (event: PointerEvent<HTMLButtonElement>) => {
      event.stopPropagation();
      onSelectCue(cue.id);
      if (disabled || event.button !== 0) return;
      // A moved mark is mounted at another boundary, so the text itself tracks the drag.
      root.current?.setPointerCapture?.(event.pointerId);
      refocus.current = `${edge}:${cue.id}`;
      const origin = edge === 'end' ? (cue.position.end ?? 0) : cue.position.start;
      setDrag({ cue, edge, origin, position: cue.position });
    },
    onKeyDown: (event: KeyboardEvent<HTMLButtonElement>) => {
      event.stopPropagation();
      if (event.key === 'Escape') setDrag(null);
      if (disabled) return;
      if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') {
        event.preventDefault();
        refocus.current = `${edge}:${cue.id}`;
        place(cue, moveCueEdge(cue, edge, event.key === 'ArrowRight' ? 1 : -1, cues, length));
      } else if ((event.key === 'Delete' || event.key === 'Backspace') && onRemove) {
        event.preventDefault();
        onRemove(cue.id);
      }
    },
  });

  useLayoutEffect(() => {
    const owner = root.current?.ownerDocument;
    if (!refocus.current || !owner || owner.activeElement !== owner.body) return;
    root.current?.querySelector<HTMLElement>(`[data-cue-mark="${refocus.current}"]`)?.focus();
  });

  const kindName = (kind: string) => t(`cueText.kinds.${kind}`, { defaultValue: kind });
  const marksAt = (boundary: number) =>
    shown.map((cue) => {
      const style = cueStyles[cue.kind] ?? fallbackStyle;
      const Icon = style.icon;
      const name = { kind: kindName(cue.kind), id: cue.id };
      const row = layout.spanRows.get(cue.id);
      const handle = (edge: 'start' | 'end') => (
        <button
          key={edge}
          type="button"
          role="slider"
          aria-label={t(`cueText.${edge}Handle`, name)}
          aria-valuemin={0}
          aria-valuemax={length}
          aria-valuenow={cue.position[edge] ?? 0}
          aria-disabled={disabled}
          className="absolute z-10 h-3 w-1.5 -translate-x-1/2 cursor-ew-resize touch-none rounded-sm focus-visible:ring-2"
          style={{
            top: `calc(100% + ${(row ?? 0) * spanRowHeight - 4}px)`,
            background: style.color,
          }}
          {...dragProps(cue, edge)}
        />
      );
      return (
        <Fragment key={cue.id}>
          {clamp(cue.position.start) === boundary && (
            <button
              type="button"
              aria-label={t('cueText.cue', name)}
              aria-pressed={selectedCueId === cue.id}
              title={t('cueText.cue', name)}
              className={cn(
                'absolute z-10 flex size-4 -translate-x-1/2 touch-none items-center justify-center rounded-full text-white focus-visible:ring-2',
                selectedCueId === cue.id && 'ring-2 ring-ring',
              )}
              style={{
                bottom: `calc(100% + ${(layout.iconRows.get(cue.id) ?? 0) * iconRowHeight}px)`,
                background: style.color,
              }}
              {...dragProps(cue, 'move')}
            >
              <Icon className="size-2.5" aria-hidden />
            </button>
          )}
          {row !== undefined && clamp(cue.position.start) === boundary && handle('start')}
          {row !== undefined && clamp(cue.position.end ?? 0) === boundary && handle('end')}
        </Fragment>
      );
    });
  // An empty inline box positions marks without adding width or a line-break opportunity.
  const anchor = (boundary: number) => (
    <span className="relative select-none">
      {marksAt(boundary)}
      {range.start === range.end && range.start === boundary && (
        <span
          aria-hidden
          className="absolute top-0 h-full w-px bg-foreground"
          data-testid="cue-text-caret"
        />
      )}
    </span>
  );
  const highlights = (start: number, end: number) =>
    shown
      .filter(
        (cue) =>
          layout.spanRows.has(cue.id) &&
          cue.position.start <= start &&
          (cue.position.end ?? 0) >= end,
      )
      .map((cue) => ({
        id: cue.id,
        row: layout.spanRows.get(cue.id)!,
        color: (cueStyles[cue.kind] ?? fallbackStyle).color,
      }));

  const moveCaret = (focus: number, extend: boolean) =>
    onSelectionChange({ anchor: extend ? clamp(selection.anchor) : focus, focus });

  return (
    <div className="space-y-2">
      <div
        ref={root}
        role="textbox"
        aria-readonly
        aria-multiline
        aria-label={label}
        tabIndex={0}
        className="cursor-text select-none whitespace-pre-wrap rounded border bg-background px-3 text-sm focus-visible:ring-2"
        style={{ lineHeight: `${lineHeight}px` }}
        onPointerDown={(event) => {
          if (event.button !== 0) return;
          const boundary = boundaryAt(event);
          if (boundary === null) return;
          selecting.current = true;
          event.currentTarget.setPointerCapture?.(event.pointerId);
          moveCaret(boundary, event.shiftKey);
        }}
        onPointerMove={(event) => {
          if (!selecting.current && !drag) return;
          const boundary = boundaryAt(event);
          if (drag) {
            if (boundary !== null)
              setDrag({
                ...drag,
                position: moveCueEdge(drag.cue, drag.edge, boundary - drag.origin, cues, length),
              });
          } else if (boundary !== null && boundary !== selection.focus) moveCaret(boundary, true);
        }}
        // One commit per gesture keeps a drag to a single Undo step.
        onPointerUp={() => {
          selecting.current = false;
          if (drag) place(drag.cue, drag.position);
          setDrag(null);
        }}
        onPointerCancel={() => {
          selecting.current = false;
          setDrag(null);
        }}
        onFocus={(event) => {
          if (
            event.target instanceof HTMLElement &&
            event.target.dataset.cueMark !== refocus.current
          )
            refocus.current = null;
        }}
        onDoubleClick={() => {
          const word = wordAt(units, clamp(selection.focus));
          onSelectionChange({ anchor: word.start, focus: word.end });
        }}
        onKeyDown={(event) => {
          const focus = clamp(selection.focus);
          const word = event.ctrlKey || event.altKey;
          const step = event.key === 'ArrowRight' ? 1 : event.key === 'ArrowLeft' ? -1 : null;
          let next: number;
          if (step) next = word ? nextWordBoundary(units, focus, step) : clamp(focus + step);
          else if (event.key === 'Home') next = 0;
          else if (event.key === 'End') next = length;
          else if (event.key === 'a' && (event.ctrlKey || event.metaKey)) {
            event.preventDefault();
            onSelectionChange({ anchor: 0, focus: length });
            return;
          } else return;
          event.preventDefault();
          moveCaret(next, event.shiftKey);
        }}
      >
        {length === 0 && (
          <span className="text-muted-foreground">
            {anchor(0)}
            {t('cueText.empty')}
          </span>
        )}
        {layout.segments.map(({ start, end }) => {
          const active = highlights(start, end);
          const selected = range.start <= start && end <= range.end;
          return (
            <Fragment key={start}>
              {anchor(start)}
              <span
                data-cue-text-start={start}
                data-cue-spans={active.map((item) => item.id).join(' ') || undefined}
                className={cn(selected && 'bg-accent')}
                style={
                  active.length > 0
                    ? {
                        paddingBottom: layout.spanRowCount * spanRowHeight,
                        backgroundImage: active
                          .flatMap(({ color }) => [
                            `linear-gradient(${color}, ${color})`,
                            `linear-gradient(${color}26, ${color}26)`,
                          ])
                          .join(', '),
                        backgroundRepeat: 'no-repeat',
                        backgroundSize: active
                          .flatMap(() => [
                            '100% 4px',
                            `100% calc(100% - ${layout.spanRowCount * spanRowHeight}px)`,
                          ])
                          .join(', '),
                        backgroundPosition: active
                          .flatMap(({ row }) => [
                            `0 calc(100% - ${(layout.spanRowCount - 1 - row) * spanRowHeight}px)`,
                            '0 0',
                          ])
                          .join(', '),
                      }
                    : undefined
                }
              >
                {units.slice(start, end).join('')}
              </span>
            </Fragment>
          );
        })}
        {length > 0 && anchor(length)}
      </div>
      <div className="flex flex-wrap items-center gap-2 text-xs text-muted-foreground">
        <span aria-live="polite">
          {range.start === range.end
            ? t('cueText.caretAt', { position: range.start })
            : t('cueText.selected', { start: range.start, end: range.end })}
        </span>
        {children}
      </div>
      {issues.map((issue) => {
        const cue = cues.find((candidate) => candidate.id === issue.cueId);
        const span = cue?.position.end !== undefined;
        return (
          <div
            key={`${issue.cueId ?? ''}:${issue.message}`}
            role="alert"
            className="flex flex-wrap items-center gap-2 text-xs text-destructive"
          >
            <span>{issue.message}</span>
            {cue && !disabled && (
              <>
                <Button
                  type="button"
                  size="sm"
                  variant="outline"
                  disabled={span && range.start === range.end}
                  title={span ? t('cueText.repairSpanHint') : undefined}
                  onClick={() =>
                    onPlace(
                      cue.id,
                      span
                        ? { ...cue.position, start: range.start, end: range.end }
                        : { ...cue.position, start: range.start },
                    )
                  }
                >
                  {t(span ? 'cueText.repairSpan' : 'cueText.repairPoint')}
                </Button>
                {onRemove && (
                  <Button
                    type="button"
                    size="sm"
                    variant="outline"
                    onClick={() => onRemove(cue.id)}
                  >
                    {t('cueText.remove')}
                  </Button>
                )}
              </>
            )}
          </div>
        );
      })}
    </div>
  );
}
