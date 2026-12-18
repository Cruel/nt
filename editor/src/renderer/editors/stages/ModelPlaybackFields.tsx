import { useCallback, useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { ModelAttachment, ModelSelector, ModelMorphOption } from './model-occurrence-editing';
import { vrmaClipOptionKey, type VrmaClipOption } from '../assets/useVrmaClips';

type InitialClip = NonNullable<ModelAttachment['clips']>[number];
export type ModelPlaybackFieldsValue = InitialClip & { fadeMs?: number };
const field = 'block w-full rounded border bg-background px-1 disabled:opacity-50';
const button = 'rounded px-2 py-1 hover:bg-accent disabled:opacity-50';

function NumberField({
  label,
  value,
  min,
  max,
  step = 'any',
  disabled,
  onChange,
}: {
  label: string;
  value: number;
  min: number;
  max: number;
  step?: number | 'any';
  disabled: boolean;
  onChange: (value: number) => void;
}) {
  return (
    <label className="block">
      {label}
      <input
        key={value}
        className={field}
        type="number"
        defaultValue={value}
        min={min}
        max={max}
        step={step}
        disabled={disabled}
        onBlur={(event) => {
          const next = event.currentTarget.valueAsNumber;
          if (event.currentTarget.validity.valid && Number.isFinite(next) && next !== value)
            onChange(next);
          event.currentTarget.value = String(value);
        }}
      />
    </label>
  );
}

function Choice({
  label,
  value,
  options,
  disabled,
  onChange,
  empty,
}: {
  label: string;
  value: string;
  options: readonly { key: string; label: string }[];
  disabled: boolean;
  onChange: (value: string) => void;
  empty?: string;
}) {
  return (
    <label className="block">
      {label}
      <select
        className={field}
        value={value}
        disabled={disabled}
        onChange={(event) => onChange(event.currentTarget.value)}
      >
        {empty !== undefined && <option value="">{empty}</option>}
        {value && !options.some((option) => option.key === value) && (
          <option value={value}>{value}</option>
        )}
        {options.map((option) => (
          <option key={option.key} value={option.key}>
            {option.label}
          </option>
        ))}
      </select>
    </label>
  );
}

export function ModelPlaybackFields({
  value,
  clips,
  nodes,
  disabled,
  audition = false,
  auditionClock = false,
  externalClips = [],
  onChange,
  onRemove,
}: {
  value: ModelPlaybackFieldsValue;
  clips: readonly ModelSelector[];
  nodes: readonly ModelSelector[];
  disabled: boolean;
  audition?: boolean;
  auditionClock?: boolean;
  externalClips?: readonly VrmaClipOption[];
  onChange: (patch: Partial<ModelPlaybackFieldsValue>) => void;
  onRemove: () => void;
}) {
  const { t } = useTranslation('workspace');
  const choice = <K extends 'mode' | 'loopMode' | 'clock'>(
    key: K,
    label: string,
    fallback: NonNullable<InitialClip[K]>,
    options: NonNullable<InitialClip[K]>[],
  ) => (
    <Choice
      label={label}
      value={value[key] ?? fallback}
      options={options.map((item) => ({ key: item, label: item }))}
      disabled={disabled}
      onChange={(next) => onChange({ [key]: next === fallback ? undefined : next })}
    />
  );
  const number = (
    key: 'layer' | 'weight' | 'rate' | 'fadeMs',
    label: string,
    fallback: number,
    min: number,
    max: number,
    step?: number,
  ) => (
    <NumberField
      label={label}
      value={value[key] ?? fallback}
      min={min}
      max={max}
      step={step}
      disabled={disabled}
      onChange={(next) =>
        onChange({ [key]: next === fallback && (key !== 'layer' || !audition) ? undefined : next })
      }
    />
  );
  return (
    <fieldset className="space-y-1 rounded border p-2" disabled={disabled}>
      <legend>{value.clip}</legend>
      <Choice
        label={t('modelInspector.clips')}
        value={value.clipAsset ? '' : value.clip}
        options={clips}
        disabled={disabled}
        onChange={(clip) => {
          if (clip) onChange({ clip, clipAsset: undefined });
        }}
        empty={value.clipAsset ? '—' : undefined}
      />
      {!audition && (externalClips.length > 0 || value.clipAsset) && (
        <Choice
          label={t('modelInspector.externalVrma')}
          value={
            value.clipAsset
              ? vrmaClipOptionKey({ assetId: value.clipAsset.$ref.id, clip: value.clip })
              : ''
          }
          options={externalClips.map((item) => ({
            key: vrmaClipOptionKey(item),
            label: item.label,
          }))}
          disabled={disabled}
          empty="—"
          onChange={(key) => {
            const option = externalClips.find((item) => vrmaClipOptionKey(item) === key);
            if (option)
              onChange({
                clip: option.clip,
                clipAsset: { $ref: { collection: 'assets', id: option.assetId } },
              });
          }}
        />
      )}
      {number('layer', t('stageModel.layer'), 0, 0, 7, 1)}
      {choice('mode', t('stageModel.blendMode'), 'override', ['override', 'additive'])}
      {number('weight', t('stageModel.weight'), 1, 0, 1)}
      {(value.mask ?? []).map((key) => (
        <div className="flex items-center justify-between" key={key}>
          <span>{key}</span>
          <button
            type="button"
            className={button}
            aria-label={t('stageModel.remove') + ' ' + key}
            onClick={() => {
              const mask = value.mask!.filter((item) => item !== key);
              onChange({ mask: mask.length ? mask : undefined });
            }}
          >
            ×
          </button>
        </div>
      ))}
      <Choice
        label={t('stageModel.mask')}
        value=""
        options={nodes.filter((node) => !value.mask?.includes(node.key))}
        disabled={disabled}
        empty="—"
        onChange={(key) => {
          if (key) onChange({ mask: [...(value.mask ?? []), key] });
        }}
      />
      {audition && number('fadeMs', t('stageModel.fadeMs'), 0, 0, 10000, 1)}
      {choice('loopMode', t('stageModel.loop'), 'once', ['once', 'loop', 'ping-pong'])}
      {(!audition || auditionClock) &&
        choice('clock', t('stageModel.clock'), 'gameplay', ['gameplay', 'ambient'])}
      {number('rate', t('stageModel.rate'), 1, 0.0001, 64)}
      <label className="flex items-center gap-2">
        <input
          type="checkbox"
          checked={value.paused ?? false}
          onChange={(event) => onChange({ paused: event.currentTarget.checked || undefined })}
        />
        {t('stageModel.paused')}
      </label>
      <button type="button" className={button} onClick={onRemove}>
        {t('stageModel.remove')}
      </button>
    </fieldset>
  );
}

function ScrubWeightField({
  label,
  value,
  min,
  max,
  disabled,
  onScrub,
  onScrubCancel,
  onCommit,
}: {
  label: string;
  value: number;
  min: number;
  max: number;
  disabled: boolean;
  onScrub: (value: number) => void;
  onScrubCancel?: () => void;
  onCommit: (value: number) => void;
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
      onCommitRef.current(next);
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
    const handlePointerUp = () => {
      if (pointerActiveRef.current) finishScrub();
    };
    const handlePointerCancel = () => {
      if (pointerActiveRef.current) abortScrub();
    };
    window.addEventListener('pointerup', handlePointerUp);
    window.addEventListener('pointercancel', handlePointerCancel);
    return () => {
      window.removeEventListener('pointerup', handlePointerUp);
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
    <div className="space-y-0.5">
      <div className="flex items-center justify-between gap-2">
        <span className="truncate">{label}</span>
        <input
          aria-label={`${label} value`}
          className="w-16 rounded border bg-background px-1 text-right text-xs disabled:opacity-50"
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
          onChange={(event) => setNumberText(event.currentTarget.value)}
          onKeyDown={(event) => {
            if (event.key === 'Enter') {
              event.currentTarget.blur();
            } else if (event.key === 'Escape') {
              setEditingNumber(false);
              setNumberText('');
              event.currentTarget.blur();
            }
          }}
          onBlur={() => {
            if (editingNumber) {
              commitNumericInput(numberText);
              setEditingNumber(false);
              setNumberText('');
            }
          }}
        />
      </div>
      <input
        aria-label={label}
        className="block w-full disabled:opacity-50"
        type="range"
        min={min}
        max={max}
        step={0.01}
        disabled={disabled}
        value={displayValue}
        onPointerDown={() => {
          if (disabled) return;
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
          if (disabled) return;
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
          onScrub(next);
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

export function ModelMorphWeightsFields({
  options,
  value,
  disabled = false,
  live = false,
  min = -4,
  max = 4,
  expression = false,
  onChange,
  onScrub,
  onScrubCancel,
}: {
  options: readonly Pick<ModelMorphOption, 'key' | 'label' | 'defaultWeight'>[];
  value: Record<string, number>;
  disabled?: boolean;
  live?: boolean;
  min?: number;
  max?: number;
  expression?: boolean;
  onChange: (value: Record<string, number>) => void;
  onScrub?: (value: Record<string, number>) => void;
  onScrubCancel?: () => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <fieldset className="space-y-1" disabled={disabled}>
      <legend>
        {t(expression ? 'modelInspector.vrmExpressionPresets' : 'stageModel.morphWeights')}
      </legend>
      {Object.entries(value).map(([key, weight]) => (
        <div key={key} className="flex items-center gap-2">
          <div className="min-w-0 flex-1">
            {live ? (
              <label className="block">
                {key} · {weight}
                <input
                  aria-label={key}
                  className="block w-full"
                  type="range"
                  min={min}
                  max={max}
                  step={0.01}
                  value={weight}
                  onChange={(event) =>
                    onChange({ ...value, [key]: event.currentTarget.valueAsNumber })
                  }
                />
              </label>
            ) : onScrub ? (
              <ScrubWeightField
                label={key}
                value={weight}
                min={min}
                max={max}
                disabled={disabled}
                onScrub={(next) => onScrub({ ...value, [key]: next })}
                onScrubCancel={onScrubCancel}
                onCommit={(next) => onChange({ ...value, [key]: next })}
              />
            ) : (
              <NumberField
                label={key}
                value={weight}
                min={min}
                max={max}
                disabled={disabled}
                onChange={(next) => onChange({ ...value, [key]: next })}
              />
            )}
          </div>
          <button
            type="button"
            className={button}
            aria-label={t('stageModel.remove') + ' ' + key}
            onClick={() => {
              const next = { ...value };
              delete next[key];
              onChange(next);
            }}
          >
            ×
          </button>
        </div>
      ))}
      <Choice
        label={t(expression ? 'humanoidModel.addExpression' : 'stageModel.addMorph')}
        value=""
        options={options.filter((option) => !Object.hasOwn(value, option.key))}
        disabled={disabled}
        empty="—"
        onChange={(key) => {
          const option = options.find((item) => item.key === key);
          if (option)
            onChange({ ...value, [key]: Math.min(max, Math.max(min, option.defaultWeight)) });
        }}
      />
    </fieldset>
  );
}

export function ModelVisibilityFields({
  options,
  value,
  disabled = false,
  onChange,
}: {
  options: readonly Pick<ModelSelector, 'key' | 'label'>[];
  value: Record<string, boolean>;
  disabled?: boolean;
  onChange: (value: Record<string, boolean>) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <fieldset className="space-y-1" disabled={disabled}>
      <legend>{t('stageModel.nodeVisibility')}</legend>
      {Object.entries(value).map(([key, visible]) => (
        <div key={key} className="flex items-center justify-between gap-2">
          <label className="flex items-center gap-2">
            <input
              type="checkbox"
              checked={visible}
              onChange={(event) => onChange({ ...value, [key]: event.currentTarget.checked })}
            />
            {key}
          </label>
          <button
            type="button"
            className={button}
            aria-label={t('stageModel.remove') + ' ' + key}
            onClick={() => {
              const next = { ...value };
              delete next[key];
              onChange(next);
            }}
          >
            ×
          </button>
        </div>
      ))}
      <Choice
        label={t('stageModel.addVisibility')}
        value=""
        options={options.filter((option) => !Object.hasOwn(value, option.key))}
        disabled={disabled}
        empty="—"
        onChange={(key) => {
          if (key) onChange({ ...value, [key]: false });
        }}
      />
    </fieldset>
  );
}
