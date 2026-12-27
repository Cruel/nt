import { useCallback, useEffect, useRef, useState } from 'react';
import { Input } from '@/components/ui/input';
import { suppressNextContextMenu } from './ScrubNumberField';

/**
 * A slider with a number box. Dragging previews through `onScrub`, and release saves once. Spread
 * `liveFields(...).field(...)` into it.
 */
export function LiveSlider({
  label,
  value,
  min,
  max,
  step = 0.01,
  disabled = false,
  onScrub,
  onScrubCancel,
  onCommit,
}: {
  label: string;
  value: number;
  min: number;
  max: number;
  step?: number;
  disabled?: boolean;
  onScrub?: (value: number) => void;
  onScrubCancel?: () => void;
  /** Resolves to `false` if the edit was rejected. */
  onCommit: (value: number) => unknown;
}) {
  const [draft, setDraft] = useState<number | null>(null);
  const [pendingCommit, setPendingCommit] = useState<{
    value: number;
    baseValue: number;
    gestureSeq: number;
    awaitingPriorCommit: boolean;
  } | null>(null);
  const [editingNumber, setEditingNumber] = useState(false);
  const [numberText, setNumberText] = useState('');
  const baselineRef = useRef<number | null>(null);
  const draftRef = useRef<number | null>(null);
  const scrubbedRef = useRef(false);
  const pointerActiveRef = useRef(false);
  const gestureSeqRef = useRef(0);
  const activeGestureSeqRef = useRef(0);
  const pendingCommitRef = useRef(pendingCommit);
  pendingCommitRef.current = pendingCommit;
  const supersededCommitsRef = useRef<
    Array<{ value: number; baseValue: number; gestureSeq: number; awaitingPriorCommit: boolean }>
  >([]);
  const pointerSupersededRef = useRef<{
    value: number;
    baseValue: number;
    gestureSeq: number;
    awaitingPriorCommit: boolean;
  } | null>(null);
  const onScrubCancelRef = useRef(onScrubCancel);
  onScrubCancelRef.current = onScrubCancel;
  const onCommitRef = useRef(onCommit);
  onCommitRef.current = onCommit;
  const canceledChordRef = useRef(false);

  const supersedePendingCommit = () => {
    const current = pendingCommitRef.current;
    if (current) {
      supersededCommitsRef.current.push(current);
      return current;
    }
    return null;
  };

  useEffect(() => {
    if (pointerActiveRef.current) return;
    if (!pendingCommit) {
      if (supersededCommitsRef.current.length > 0) {
        const idx = supersededCommitsRef.current.findIndex(
          (entry) => Math.abs(value - entry.value) < 1e-6,
        );
        if (idx >= 0) {
          supersededCommitsRef.current.splice(0, idx + 1);
        }
      }
      return;
    }
    if (pendingCommit.gestureSeq !== activeGestureSeqRef.current) {
      setPendingCommit(null);
      return;
    }
    const movedFromBase = Math.abs(value - pendingCommit.baseValue) >= 1e-6;
    if (movedFromBase) {
      const supersededIdx = supersededCommitsRef.current.findIndex(
        (entry) =>
          entry.gestureSeq < pendingCommit.gestureSeq && Math.abs(value - entry.value) < 1e-6,
      );
      if (supersededIdx >= 0) {
        supersededCommitsRef.current.splice(0, supersededIdx + 1);
        setPendingCommit((prev) =>
          prev && prev.gestureSeq === pendingCommit.gestureSeq
            ? { ...prev, baseValue: value, awaitingPriorCommit: false }
            : prev,
        );
        return;
      }
      supersededCommitsRef.current = [];
      setPendingCommit(null);
      return;
    }
    if (!pendingCommit.awaitingPriorCommit && Math.abs(value - pendingCommit.value) < 1e-6) {
      supersededCommitsRef.current = [];
      setPendingCommit(null);
    }
  }, [value, pendingCommit]);

  const abortScrub = useCallback(() => {
    const wasActive = baselineRef.current !== null || pointerActiveRef.current;
    pointerActiveRef.current = false;
    baselineRef.current = null;
    draftRef.current = null;
    scrubbedRef.current = false;
    pointerSupersededRef.current = null;
    activeGestureSeqRef.current = ++gestureSeqRef.current;
    supersededCommitsRef.current = [];
    setDraft(null);
    setPendingCommit(null);
    if (wasActive) onScrubCancelRef.current?.();
  }, []);

  const finishScrub = useCallback(() => {
    const baseline = baselineRef.current;
    const next = draftRef.current;
    const didScrub = scrubbedRef.current;
    const priorPending = pointerSupersededRef.current;
    pointerActiveRef.current = false;
    if (baseline === null) return;
    baselineRef.current = null;
    draftRef.current = null;
    scrubbedRef.current = false;
    pointerSupersededRef.current = null;
    setDraft(null);
    const gestureSeq = ++gestureSeqRef.current;
    activeGestureSeqRef.current = gestureSeq;
    if (next !== null && next !== baseline) {
      const awaitingPriorCommit =
        supersededCommitsRef.current.length > 0 && Math.abs(value - next) < 1e-6;
      setPendingCommit({
        value: next,
        baseValue: value,
        gestureSeq,
        awaitingPriorCommit,
      });
      const release = () =>
        setPendingCommit((current) => (current?.gestureSeq === gestureSeq ? null : current));
      void Promise.resolve(onCommitRef.current(next)).then((result) => {
        if (result === false) release();
      }, release);
    } else if (didScrub) {
      supersededCommitsRef.current = [];
      setPendingCommit(null);
      onScrubCancelRef.current?.();
    } else if (priorPending && Math.abs(value - priorPending.value) >= 1e-6) {
      // Bare click without dragging while an earlier commit is still settling.
      activeGestureSeqRef.current = priorPending.gestureSeq;
      setPendingCommit(priorPending);
    } else {
      supersededCommitsRef.current = [];
      setPendingCommit(null);
    }
  }, [value]);

  useEffect(() => {
    if (disabled && (baselineRef.current !== null || pointerActiveRef.current)) {
      abortScrub();
    }
  }, [disabled, abortScrub]);

  useEffect(() => {
    const cancelByRightClick = (event: Event) => {
      if (event.cancelable) event.preventDefault();
      event.stopPropagation();
      canceledChordRef.current = true;
      suppressNextContextMenu();
      abortScrub();
    };
    const handleChordCancel = (event: PointerEvent | MouseEvent) => {
      if (!pointerActiveRef.current) return;
      if (event.button === 2 || (event.buttons & 2) !== 0) {
        cancelByRightClick(event);
      }
    };
    const handleContextMenu = (event: Event) => {
      if (!pointerActiveRef.current) return;
      cancelByRightClick(event);
    };
    const handlePointerUp = (event: PointerEvent) => {
      if (canceledChordRef.current) {
        if (event.buttons === 0 || event.button === 0) canceledChordRef.current = false;
        return;
      }
      if (pointerActiveRef.current) finishScrub();
    };
    const handleMouseUp = (event: MouseEvent) => {
      if (canceledChordRef.current && (event.buttons === 0 || event.button === 0)) {
        canceledChordRef.current = false;
      }
    };
    const handlePointerCancel = () => {
      canceledChordRef.current = false;
      if (pointerActiveRef.current) abortScrub();
    };
    window.addEventListener('pointerdown', handleChordCancel, true);
    window.addEventListener('pointermove', handleChordCancel, true);
    window.addEventListener('mousedown', handleChordCancel, true);
    window.addEventListener('mousemove', handleChordCancel, true);
    window.addEventListener('contextmenu', handleContextMenu, true);
    window.addEventListener('pointerup', handlePointerUp);
    window.addEventListener('mouseup', handleMouseUp);
    window.addEventListener('pointercancel', handlePointerCancel);
    return () => {
      window.removeEventListener('pointerdown', handleChordCancel, true);
      window.removeEventListener('pointermove', handleChordCancel, true);
      window.removeEventListener('mousedown', handleChordCancel, true);
      window.removeEventListener('mousemove', handleChordCancel, true);
      window.removeEventListener('contextmenu', handleContextMenu, true);
      window.removeEventListener('pointerup', handlePointerUp);
      window.removeEventListener('mouseup', handleMouseUp);
      window.removeEventListener('pointercancel', handlePointerCancel);
    };
  }, [finishScrub, abortScrub]);

  const displayValue = pointerActiveRef.current
    ? (draft ?? value)
    : (draft ??
      (pendingCommit?.gestureSeq === activeGestureSeqRef.current ? pendingCommit.value : value));
  const commitNumericInput = (raw: string) => {
    const next = Number(raw);
    if (
      raw.trim() !== '' &&
      Number.isFinite(next) &&
      next >= min &&
      next <= max &&
      next !== displayValue
    ) {
      activeGestureSeqRef.current = ++gestureSeqRef.current;
      setPendingCommit(null);
      onCommit(next);
    }
  };

  return (
    <div className="grid grid-cols-[minmax(0,1fr)_minmax(0,1.3fr)_3.5rem] items-center gap-2">
      <span title={label} className="truncate text-[11px] text-foreground">
        {label}
      </span>
      <Input
        aria-label={`${label} value`}
        className="order-last h-6 w-full px-1.5 text-right font-mono text-[11px]"
        type="number"
        min={min}
        max={max}
        step="any"
        disabled={disabled}
        value={editingNumber ? numberText : String(displayValue)}
        onFocus={(event) => {
          setEditingNumber(true);
          setNumberText(event.currentTarget.value);
        }}
        onChange={(event) => {
          const raw = event.currentTarget.value;
          setNumberText(raw);
          const parsed = Number(raw);
          if (raw.trim() !== '' && Number.isFinite(parsed) && parsed >= min && parsed <= max) {
            setDraft(parsed);
            onScrub?.(parsed);
          }
        }}
        onKeyDown={(event) => {
          if (event.key === 'Enter') {
            event.currentTarget.blur();
          } else if (event.key === 'Escape') {
            setEditingNumber(false);
            setNumberText('');
            if (draft !== null) {
              setDraft(null);
              onScrubCancel?.();
            }
            event.currentTarget.blur();
          }
        }}
        onBlur={() => {
          if (editingNumber) {
            setDraft(null);
            commitNumericInput(numberText);
            setEditingNumber(false);
            setNumberText('');
          }
        }}
      />
      <input
        aria-label={label}
        className="block h-1.5 w-full cursor-pointer accent-primary disabled:cursor-not-allowed disabled:opacity-50"
        type="range"
        min={min}
        max={max}
        step={step}
        disabled={disabled}
        value={displayValue}
        onPointerDown={(event) => {
          if (disabled || event.button !== 0) return;
          canceledChordRef.current = false;
          const startValue = displayValue;
          pointerSupersededRef.current = supersedePendingCommit();
          pointerActiveRef.current = true;
          scrubbedRef.current = false;
          activeGestureSeqRef.current = ++gestureSeqRef.current;
          baselineRef.current = startValue;
          draftRef.current = startValue;
          setDraft(startValue);
          setPendingCommit(null);
        }}
        onPointerUp={() => {
          if (pointerActiveRef.current) finishScrub();
        }}
        onPointerCancel={() => {
          if (pointerActiveRef.current) abortScrub();
        }}
        onChange={(event) => {
          if (disabled || canceledChordRef.current) return;
          const next = event.currentTarget.valueAsNumber;
          if (!Number.isFinite(next)) return;
          if (!pointerActiveRef.current) {
            const startValue = displayValue;
            supersedePendingCommit();
            activeGestureSeqRef.current = ++gestureSeqRef.current;
            if (baselineRef.current === null) baselineRef.current = startValue;
            setPendingCommit(null);
          } else if (baselineRef.current === null) {
            baselineRef.current = displayValue;
          }
          scrubbedRef.current = true;
          draftRef.current = next;
          setDraft(next);
          onScrub?.(next);
        }}
        onKeyDown={(event) => {
          if (event.key === 'Escape' && baselineRef.current !== null) {
            event.preventDefault();
            event.stopPropagation();
            abortScrub();
          }
        }}
        onKeyUp={() => {
          if (!pointerActiveRef.current && baselineRef.current !== null) finishScrub();
        }}
        onBlur={() => {
          if (baselineRef.current !== null) finishScrub();
        }}
      />
    </div>
  );
}
