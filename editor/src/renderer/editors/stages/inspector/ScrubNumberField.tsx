import { useCallback, useEffect, useRef, useState } from 'react';
import { cn } from '@/lib/utils';

export type ScrubAxis = 'x' | 'y' | 'z' | 'w';

const AXIS_BADGE_STYLES: Record<ScrubAxis, string> = {
  x: 'bg-rose-500/15 text-rose-500 border-rose-500/30 hover:bg-rose-500/25',
  y: 'bg-emerald-500/15 text-emerald-500 border-emerald-500/30 hover:bg-emerald-500/25',
  z: 'bg-sky-500/15 text-sky-500 border-sky-500/30 hover:bg-sky-500/25',
  w: 'bg-amber-500/15 text-amber-500 border-amber-500/30 hover:bg-amber-500/25',
};

const LIVE_COMMIT_DEBOUNCE_MS = 250;

function clampFinite(value: number, min?: number, max?: number): number {
  let next = value;
  if (min !== undefined && next < min) next = min;
  if (max !== undefined && next > max) next = max;
  return next;
}

function roundToPrecision(value: number, precision: number): number {
  if (!Number.isFinite(value)) return 0;
  const rounded = Number(value.toFixed(precision));
  return Object.is(rounded, -0) ? 0 : rounded;
}

function formatNumber(value: number, precision: number): string {
  return String(roundToPrecision(value, precision));
}

function parseEditableNumber(raw: string): number | null {
  const trimmed = raw.trim();
  if (
    !trimmed ||
    trimmed === '-' ||
    trimmed === '+' ||
    trimmed === '.' ||
    trimmed === '-.' ||
    trimmed === '+.' ||
    /[eE][+-]?$/.test(trimmed)
  ) {
    return null;
  }
  const parsed = Number(trimmed);
  return Number.isFinite(parsed) ? parsed : null;
}

export function suppressNextContextMenu(): void {
  if (typeof window === 'undefined') return;
  let timer: number | undefined;
  const cleanup = () => {
    window.clearTimeout(timer);
    window.removeEventListener('contextmenu', swallow, true);
    window.removeEventListener('mouseup', release, true);
    window.removeEventListener('pointerdown', cleanup, true);
  };
  const swallow = (event: Event) => {
    if (event.cancelable) event.preventDefault();
    event.stopPropagation();
    cleanup();
  };
  // Windows opens the menu when the button is released, however long it was held.
  const release = (event: MouseEvent) => {
    if (event.button === 2) timer = window.setTimeout(cleanup, 100);
  };
  window.addEventListener('contextmenu', swallow, true);
  window.addEventListener('mouseup', release, true);
  // The current press has already been dispatched to this phase, so this sees only the next one.
  window.setTimeout(() => {
    if (timer === undefined) window.addEventListener('pointerdown', cleanup, true);
  });
}

interface ActiveDrag {
  pointerId: number;
  lastX: number;
  startValue: number;
  exactValue: number;
  lastValue: number;
  moved: boolean;
  sawButtons: boolean;
  previousBodyCursor: string;
  previousBodyUserSelect: string;
}

export interface ScrubNumberFieldProps {
  label?: string;
  ariaLabel?: string;
  axis?: ScrubAxis;
  value: number;
  min?: number;
  max?: number;
  step?: number;
  dragPixelsPerStep?: number;
  precision?: number;
  disabled?: boolean;
  /** Shows a value that comes from elsewhere. It can be focused and copied, but not changed. */
  readOnly?: boolean;
  suffix?: string;
  liveCommitDebounceMs?: number;
  onScrub?: (next: number) => void;
  onScrubCancel?: () => void;
  onReject?: (rejected: number) => void;
  onCommit: (next: number) => void | Promise<unknown>;
  className?: string;
}

export function ScrubNumberField({
  label,
  ariaLabel,
  axis,
  value,
  min,
  max,
  step = 0.1,
  dragPixelsPerStep = 4,
  precision = 3,
  disabled = false,
  readOnly = false,
  suffix,
  liveCommitDebounceMs = LIVE_COMMIT_DEBOUNCE_MS,
  onScrub,
  onScrubCancel,
  onReject,
  onCommit,
  className,
}: ScrubNumberFieldProps) {
  const [draft, setDraft] = useState<number | null>(null);
  const [pendingCommit, setPendingCommit] = useState<{ value: number; seq: number } | null>(null);
  const [editing, setEditing] = useState(false);
  const [text, setText] = useState('');

  const inputRef = useRef<HTMLInputElement | null>(null);
  const gestureSeqRef = useRef(0);
  const draggingRef = useRef<ActiveDrag | null>(null);
  const cleanupDragRef = useRef<(() => void) | null>(null);
  const liveCommitTimerRef = useRef<number | null>(null);
  const editScrubbedRef = useRef(false);
  const suppressBlurCommitRef = useRef(false);
  const pendingCommitRef = useRef(pendingCommit);
  pendingCommitRef.current = pendingCommit;
  const valueRef = useRef(value);
  valueRef.current = value;
  const minRef = useRef(min);
  minRef.current = min;
  const maxRef = useRef(max);
  maxRef.current = max;
  const stepRef = useRef(step);
  stepRef.current = step;
  const dragPixelsPerStepRef = useRef(dragPixelsPerStep);
  dragPixelsPerStepRef.current = dragPixelsPerStep;
  const precisionRef = useRef(precision);
  precisionRef.current = precision;
  const disabledRef = useRef(disabled);
  disabledRef.current = disabled;
  const onScrubRef = useRef(onScrub);
  onScrubRef.current = onScrub;
  const onScrubCancelRef = useRef(onScrubCancel);
  onScrubCancelRef.current = onScrubCancel;
  const onRejectRef = useRef(onReject);
  onRejectRef.current = onReject;
  const onCommitRef = useRef(onCommit);
  onCommitRef.current = onCommit;

  useEffect(() => {
    if (pendingCommit !== null && Math.abs(value - pendingCommit.value) <= 1e-6) {
      setPendingCommit(null);
    }
  }, [value, pendingCommit]);

  const clearLiveCommitTimer = useCallback(() => {
    if (liveCommitTimerRef.current !== null) {
      window.clearTimeout(liveCommitTimerRef.current);
      liveCommitTimerRef.current = null;
    }
  }, []);

  const displayValue = draft ?? pendingCommit?.value ?? value;
  const formatted = formatNumber(displayValue, precision);
  const effectiveAriaLabel =
    ariaLabel ?? (axis ? `${label ? `${label} ` : ''}${axis.toUpperCase()}` : label);

  const commitValue = useCallback((next: number) => {
    const rounded = roundToPrecision(next, precisionRef.current);
    if (!Number.isFinite(rounded)) return;
    if (minRef.current !== undefined && rounded < minRef.current) return;
    if (maxRef.current !== undefined && rounded > maxRef.current) return;
    if (Math.abs(rounded - valueRef.current) <= 1e-9 && pendingCommitRef.current === null) return;
    const seq = ++gestureSeqRef.current;
    setPendingCommit({ value: rounded, seq });
    void Promise.resolve(onCommitRef.current(rounded))
      .then((result) => {
        if (result === false) {
          setPendingCommit((current) => (current?.seq === seq ? null : current));
        }
      })
      .catch(() => {
        setPendingCommit((current) => (current?.seq === seq ? null : current));
      });
  }, []);

  const releaseDragResources = useCallback((active: ActiveDrag) => {
    cleanupDragRef.current?.();
    cleanupDragRef.current = null;
    if (typeof document !== 'undefined') {
      document.body.style.cursor = active.previousBodyCursor;
      document.body.style.userSelect = active.previousBodyUserSelect;
    }
  }, []);

  const abortDrag = useCallback(() => {
    const active = draggingRef.current;
    if (!active) return;
    draggingRef.current = null;
    releaseDragResources(active);
    setDraft(null);
    onScrubCancelRef.current?.();
  }, [releaseDragResources]);

  const finishDrag = useCallback(() => {
    const active = draggingRef.current;
    if (!active) return;
    draggingRef.current = null;
    releaseDragResources(active);
    const finalValue = active.lastValue;
    const changed = active.moved && Math.abs(finalValue - active.startValue) > 1e-9;
    setDraft(null);
    if (!changed) {
      onScrubCancelRef.current?.();
      return;
    }
    commitValue(finalValue);
  }, [commitValue, releaseDragResources]);

  useEffect(() => {
    return () => {
      clearLiveCommitTimer();
      const active = draggingRef.current;
      if (active) {
        draggingRef.current = null;
        releaseDragResources(active);
      }
    };
  }, [clearLiveCommitTimer, releaseDragResources]);

  const commitText = useCallback(
    (rawText: string) => {
      clearLiveCommitTimer();
      const wasScrubbed = editScrubbedRef.current;
      editScrubbedRef.current = false;
      setEditing(false);
      const parsed = parseEditableNumber(rawText);
      if (parsed === null) {
        if (wasScrubbed) onScrubCancelRef.current?.();
        return;
      }
      if (
        (minRef.current !== undefined && parsed < minRef.current) ||
        (maxRef.current !== undefined && parsed > maxRef.current)
      ) {
        if (wasScrubbed) onScrubCancelRef.current?.();
        onRejectRef.current?.(parsed);
        return;
      }
      const rounded = roundToPrecision(parsed, precisionRef.current);
      if (Math.abs(rounded - valueRef.current) > 1e-9 || pendingCommitRef.current !== null) {
        commitValue(rounded);
      } else if (wasScrubbed) {
        onScrubCancelRef.current?.();
      }
    },
    [clearLiveCommitTimer, commitValue],
  );

  const handleDragPointerDown = (event: React.PointerEvent<HTMLElement>) => {
    if (disabled || readOnly || event.button !== 0) return;
    startDrag(event.pointerId, event.clientX, event.buttons);
    event.stopPropagation();
  };

  const handleDragMouseDown = (event: React.MouseEvent<HTMLElement>) => {
    if (disabled || readOnly || event.button !== 0 || draggingRef.current) return;
    startDrag(null, event.clientX, event.buttons);
    event.stopPropagation();
  };

  const startDrag = (pointerId: number | null, clientX: number, buttons: number) => {
    // Do not call preventDefault() or setPointerCapture() here: Chromium/Electron
    // backends can drop captured pointermove events, and preventDefault() suppresses
    // the compatibility mousemove/mouseup fallback that keeps scrubbing working.
    clearLiveCommitTimer();
    if (editScrubbedRef.current) {
      editScrubbedRef.current = false;
      onScrubCancelRef.current?.();
    }
    const startValue = displayValue;
    setEditing(false);
    setPendingCommit(null);

    const previousBodyCursor = typeof document !== 'undefined' ? document.body.style.cursor : '';
    const previousBodyUserSelect =
      typeof document !== 'undefined' ? document.body.style.userSelect : '';
    const active: ActiveDrag = {
      pointerId: pointerId ?? -1,
      lastX: clientX,
      startValue,
      exactValue: startValue,
      lastValue: startValue,
      moved: false,
      sawButtons: buttons !== 0,
      previousBodyCursor,
      previousBodyUserSelect,
    };
    draggingRef.current = active;
    if (typeof document !== 'undefined') {
      document.body.style.cursor = 'ew-resize';
      document.body.style.userSelect = 'none';
    }
    if (typeof window !== 'undefined') {
      window.getSelection?.()?.removeAllRanges();
    }

    const applyMove = (clientX: number, buttons: number, shiftKey: boolean, altKey: boolean) => {
      const current = draggingRef.current;
      if (!current || disabledRef.current) return;
      if (buttons !== 0) {
        current.sawButtons = true;
      } else if (current.sawButtons) {
        // Button was released where pointerup was missed (e.g. outside the window).
        finishDrag();
        return;
      }
      const deltaPx = clientX - current.lastX;
      if (deltaPx === 0) return;
      current.lastX = clientX;
      const multiplier = shiftKey ? 0.1 : altKey ? 10 : 1;
      const effectiveStep = stepRef.current * multiplier;
      current.exactValue = clampFinite(
        current.exactValue + (deltaPx / dragPixelsPerStepRef.current) * effectiveStep,
        minRef.current,
        maxRef.current,
      );
      const next = roundToPrecision(current.exactValue, precisionRef.current);
      if (!Number.isFinite(next) || next === current.lastValue) return;
      current.moved = true;
      current.lastValue = next;
      setDraft(next);
      onScrubRef.current?.(next);
    };

    const onWindowPointerMove = (moveEvent: PointerEvent) => {
      const current = draggingRef.current;
      if (!current || (current.pointerId !== -1 && current.pointerId !== moveEvent.pointerId))
        return;
      if (moveEvent.button === 2 || (moveEvent.buttons & 2) !== 0) {
        cancelByRightClick(moveEvent);
        return;
      }
      if (moveEvent.cancelable) moveEvent.preventDefault();
      applyMove(moveEvent.clientX, moveEvent.buttons, moveEvent.shiftKey, moveEvent.altKey);
    };

    const onWindowMouseMove = (moveEvent: MouseEvent) => {
      if (!draggingRef.current) return;
      if (moveEvent.button === 2 || (moveEvent.buttons & 2) !== 0) {
        cancelByRightClick(moveEvent);
        return;
      }
      if (moveEvent.cancelable) moveEvent.preventDefault();
      applyMove(moveEvent.clientX, moveEvent.buttons, moveEvent.shiftKey, moveEvent.altKey);
    };

    const cancelByRightClick = (cancelEvent: Event) => {
      if (cancelEvent.cancelable) cancelEvent.preventDefault();
      cancelEvent.stopPropagation();
      suppressNextContextMenu();
      abortDrag();
    };

    const onWindowPointerDown = (downEvent: PointerEvent) => {
      if (!draggingRef.current) return;
      if (downEvent.button === 2 || (downEvent.buttons & 2) !== 0) {
        cancelByRightClick(downEvent);
      }
    };

    const onWindowMouseDown = (downEvent: MouseEvent) => {
      if (!draggingRef.current) return;
      if (downEvent.button === 2 || (downEvent.buttons & 2) !== 0) {
        cancelByRightClick(downEvent);
      }
    };

    const onWindowContextMenu = (contextEvent: Event) => {
      if (!draggingRef.current) return;
      if (contextEvent.cancelable) contextEvent.preventDefault();
      contextEvent.stopPropagation();
      abortDrag();
    };

    const onWindowPointerUp = (upEvent: PointerEvent) => {
      const current = draggingRef.current;
      if (!current || (current.pointerId !== -1 && current.pointerId !== upEvent.pointerId)) return;
      finishDrag();
    };

    const onWindowMouseUp = (upEvent: MouseEvent) => {
      if (!draggingRef.current || upEvent.button !== 0) return;
      finishDrag();
    };

    const onWindowPointerCancel = (cancelEvent: PointerEvent) => {
      const current = draggingRef.current;
      if (!current || (current.pointerId !== -1 && current.pointerId !== cancelEvent.pointerId))
        return;
      abortDrag();
    };

    const onDragStart = (dragEvent: Event) => {
      if (draggingRef.current) dragEvent.preventDefault();
    };

    const onWindowKeyDown = (keyEvent: KeyboardEvent) => {
      if (keyEvent.key !== 'Escape' || !draggingRef.current) return;
      keyEvent.preventDefault();
      keyEvent.stopPropagation();
      abortDrag();
    };

    const onWindowBlur = () => {
      if (!draggingRef.current) return;
      abortDrag();
    };

    // Capture both pointer and mouse compatibility events at window level
    // so scrubbing continues even when a backend drops PointerEvents or a child stops propagation.
    window.addEventListener('pointerdown', onWindowPointerDown, { capture: true, passive: false });
    window.addEventListener('pointermove', onWindowPointerMove, { capture: true, passive: false });
    window.addEventListener('pointerup', onWindowPointerUp, true);
    window.addEventListener('pointercancel', onWindowPointerCancel, true);
    window.addEventListener('mousedown', onWindowMouseDown, { capture: true, passive: false });
    window.addEventListener('mousemove', onWindowMouseMove, { capture: true, passive: false });
    window.addEventListener('mouseup', onWindowMouseUp, true);
    window.addEventListener('contextmenu', onWindowContextMenu, true);
    document.addEventListener('dragstart', onDragStart, true);
    window.addEventListener('keydown', onWindowKeyDown, true);
    window.addEventListener('blur', onWindowBlur);
    cleanupDragRef.current = () => {
      window.removeEventListener('pointerdown', onWindowPointerDown, true);
      window.removeEventListener('pointermove', onWindowPointerMove, true);
      window.removeEventListener('pointerup', onWindowPointerUp, true);
      window.removeEventListener('pointercancel', onWindowPointerCancel, true);
      window.removeEventListener('mousedown', onWindowMouseDown, true);
      window.removeEventListener('mousemove', onWindowMouseMove, true);
      window.removeEventListener('mouseup', onWindowMouseUp, true);
      window.removeEventListener('contextmenu', onWindowContextMenu, true);
      document.removeEventListener('dragstart', onDragStart, true);
      window.removeEventListener('keydown', onWindowKeyDown, true);
      window.removeEventListener('blur', onWindowBlur);
    };
  };

  const handleTextChange = (nextText: string) => {
    setText(nextText);
    clearLiveCommitTimer();

    const parsed = parseEditableNumber(nextText);
    if (
      parsed === null ||
      (min !== undefined && parsed < min) ||
      (max !== undefined && parsed > max)
    ) {
      return;
    }
    const rounded = roundToPrecision(parsed, precision);
    if (onScrubRef.current) {
      editScrubbedRef.current = true;
      onScrubRef.current(rounded);
      return;
    }
    if (liveCommitDebounceMs <= 0) {
      commitValue(rounded);
      return;
    }
    liveCommitTimerRef.current = window.setTimeout(() => {
      liveCommitTimerRef.current = null;
      commitValue(rounded);
    }, liveCommitDebounceMs);
  };

  return (
    <div
      data-slot="scrub-number-field"
      className={cn(
        'flex h-6 min-w-0 items-center overflow-hidden rounded border border-input bg-background text-xs focus-within:border-ring focus-within:ring-1 focus-within:ring-ring/40',
        disabled && 'opacity-50',
        className,
      )}
    >
      {axis ? (
        <span
          role="presentation"
          data-scrub-handle={axis}
          data-scrub-disabled={disabled || readOnly ? 'true' : undefined}
          onPointerDown={handleDragPointerDown}
          onMouseDown={handleDragMouseDown}
          className={cn(
            'flex h-full w-5 shrink-0 touch-none select-none items-center justify-center border-r font-mono text-[10px] font-semibold uppercase transition-colors',
            disabled || readOnly ? 'cursor-not-allowed' : 'cursor-ew-resize',
            AXIS_BADGE_STYLES[axis],
          )}
        >
          {axis}
        </span>
      ) : label ? (
        <span
          role="presentation"
          data-scrub-handle="label"
          data-scrub-disabled={disabled || readOnly ? 'true' : undefined}
          onPointerDown={handleDragPointerDown}
          onMouseDown={handleDragMouseDown}
          className={cn(
            'flex h-full shrink-0 touch-none select-none items-center border-r border-input/70 bg-muted/40 px-1.5 text-[11px] text-muted-foreground',
            disabled || readOnly ? 'cursor-not-allowed' : 'cursor-ew-resize hover:text-foreground',
          )}
        >
          {label}
        </span>
      ) : null}
      <input
        ref={inputRef}
        type="text"
        inputMode="decimal"
        aria-label={effectiveAriaLabel}
        value={editing && !readOnly ? text : formatted}
        disabled={disabled}
        readOnly={readOnly}
        onFocus={(event) => {
          if (readOnly) return;
          suppressBlurCommitRef.current = false;
          setEditing(true);
          setText(formatted);
          editScrubbedRef.current = false;
          event.currentTarget.select();
        }}
        onChange={(event) => {
          handleTextChange(event.currentTarget.value);
        }}
        onBlur={() => {
          if (readOnly) return;
          if (suppressBlurCommitRef.current) {
            suppressBlurCommitRef.current = false;
            return;
          }
          commitText(text);
        }}
        onKeyDown={(event) => {
          if (readOnly) return;
          if (event.key === 'Enter') {
            event.preventDefault();
            suppressBlurCommitRef.current = true;
            commitText(event.currentTarget.value);
            event.currentTarget.blur();
            return;
          }
          if (event.key === 'Escape') {
            event.preventDefault();
            event.stopPropagation();
            clearLiveCommitTimer();
            suppressBlurCommitRef.current = true;
            setEditing(false);
            setText(formatted);
            if (editScrubbedRef.current) {
              editScrubbedRef.current = false;
              onScrubCancelRef.current?.();
            }
            event.currentTarget.blur();
            return;
          }
          if (event.key === 'ArrowUp' || event.key === 'ArrowDown') {
            event.preventDefault();
            clearLiveCommitTimer();
            editScrubbedRef.current = false;
            const direction = event.key === 'ArrowUp' ? 1 : -1;
            const multiplier = event.shiftKey ? 0.1 : event.altKey ? 10 : 1;
            const parsed = editing ? parseEditableNumber(text) : null;
            const current = parsed ?? displayValue;
            const next = roundToPrecision(
              clampFinite(current + direction * step * multiplier, min, max),
              precision,
            );
            setEditing(false);
            commitValue(next);
          }
        }}
        className="h-full min-w-0 flex-1 bg-transparent px-1.5 font-mono text-[11px] text-foreground outline-none disabled:cursor-not-allowed"
      />
      {suffix ? (
        <span className="shrink-0 pr-1.5 text-[10px] text-muted-foreground select-none">
          {suffix}
        </span>
      ) : null}
    </div>
  );
}
