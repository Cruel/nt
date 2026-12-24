import { useCallback, useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Plus, X, type LucideIcon } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import type { ModelAttachment, ModelSelector, ModelMorphOption } from './model-occurrence-editing';
import { vrmaClipOptionKey, type VrmaClipOption } from '../assets/useVrmaClips';
import { ScrubNumberField } from './inspector/ScrubNumberField';

type InitialClip = NonNullable<ModelAttachment['clips']>[number];
export type ModelPlaybackFieldsValue = InitialClip & { fadeMs?: number };

function suppressNextContextMenu(): void {
  if (typeof window === 'undefined') return;
  const cleanup = () => {
    window.clearTimeout(timer);
    window.removeEventListener('contextmenu', swallow, true);
  };
  const swallow = (event: Event) => {
    if (event.cancelable) event.preventDefault();
    event.stopPropagation();
    cleanup();
  };
  const timer = window.setTimeout(cleanup, 500);
  window.addEventListener('contextmenu', swallow, true);
}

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
  const numericStep = typeof step === 'number' && Number.isFinite(step) ? step : 0.05;
  return (
    <ScrubNumberField
      label={label}
      ariaLabel={label}
      value={Number.isFinite(value) ? value : min}
      min={min}
      max={max}
      step={numericStep}
      precision={numericStep >= 1 ? 0 : 3}
      disabled={disabled}
      onCommit={onChange}
    />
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
  const hasUnknown = Boolean(value && !options.some((option) => option.key === value));
  return (
    <div className="space-y-1">
      <span className="block text-[11px] text-muted-foreground">{label}</span>
      <Select
        items={[
          ...(hasUnknown ? [{ value, label: value }] : []),
          ...options.map(({ key, label }) => ({ value: key, label })),
        ]}
        value={empty !== undefined ? value || null : value}
        placeholderItem={empty}
        disabled={disabled}
        onValueChange={(next) => onChange(next ?? '')}
      >
        <SelectTrigger size="sm" aria-label={label} className="w-full">
          <SelectValue />
        </SelectTrigger>
        <SelectContent>
          {hasUnknown && <SelectItem value={value}>{value}</SelectItem>}
          {options.map((option) => (
            <SelectItem key={option.key} value={option.key}>
              {option.label}
            </SelectItem>
          ))}
        </SelectContent>
      </Select>
    </div>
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
    <div
      role="group"
      aria-label={value.clip}
      className="space-y-1.5 rounded-md border border-border/60 bg-background/40 p-2 text-xs"
    >
      <div className="flex items-center justify-between gap-1">
        <span className="truncate font-medium text-foreground">{value.clip}</span>
        <Button type="button" size="xs" variant="ghost" disabled={disabled} onClick={onRemove}>
          <X className="size-3" aria-hidden="true" />
          {t('stageModel.remove')}
        </Button>
      </div>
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
      <div className="grid grid-cols-2 gap-1.5">
        {number('layer', t('stageModel.layer'), 0, 0, 7, 1)}
        {choice('mode', t('stageModel.blendMode'), 'override', ['override', 'additive'])}
        {number('weight', t('stageModel.weight'), 1, 0, 1)}
        {number('rate', t('stageModel.rate'), 1, 0.0001, 64)}
      </div>
      {(value.mask ?? []).length > 0 && (
        <div className="space-y-1">
          {(value.mask ?? []).map((key) => (
            <div
              className="flex items-center justify-between gap-1 rounded bg-muted/40 px-1.5 py-0.5"
              key={key}
            >
              <span className="truncate">{key}</span>
              <Button
                type="button"
                size="icon-xs"
                variant="ghost"
                disabled={disabled}
                aria-label={t('stageModel.remove') + ' ' + key}
                onClick={() => {
                  const mask = value.mask!.filter((item) => item !== key);
                  onChange({ mask: mask.length ? mask : undefined });
                }}
              >
                <X className="size-3" aria-hidden="true" />
              </Button>
            </div>
          ))}
        </div>
      )}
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
      <div className="grid grid-cols-2 gap-1.5">
        {choice('loopMode', t('stageModel.loop'), 'once', ['once', 'loop', 'ping-pong'])}
        {(!audition || auditionClock) &&
          choice('clock', t('stageModel.clock'), 'gameplay', ['gameplay', 'ambient'])}
      </div>
      <label className="flex items-center justify-between gap-2 pt-0.5 text-xs">
        <span className="text-muted-foreground">{t('stageModel.paused')}</span>
        <Switch
          size="sm"
          checked={value.paused ?? false}
          disabled={disabled}
          onCheckedChange={(checked) => onChange({ paused: checked || undefined })}
        />
      </label>
    </div>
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
          if (
            raw.trim() !== '' &&
            Number.isFinite(parsed) &&
            parsed >= min &&
            parsed <= max &&
            onScrub
          ) {
            setDraft(parsed);
            onScrub(parsed);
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
        step={0.01}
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

export function ModelActionSelect({
  icon: Icon = Plus,
  label,
  options,
  disabled,
  onChange,
}: {
  icon?: LucideIcon;
  label: string;
  options: readonly Pick<ModelSelector, 'key' | 'label'>[];
  disabled: boolean;
  onChange: (key: string) => void;
}) {
  if (!options.length) return null;
  return (
    <Select
      items={options.map(({ key, label }) => ({ value: key, label }))}
      value={null}
      disabled={disabled}
      onValueChange={(key) => {
        if (key) onChange(key);
      }}
    >
      <SelectTrigger size="sm" aria-label={label} className="w-full">
        <span className="flex min-w-0 items-center gap-1.5">
          <Icon className="size-3" aria-hidden="true" />
          <span className="truncate">{label}</span>
        </span>
      </SelectTrigger>
      <SelectContent>
        {options.map((option) => (
          <SelectItem key={option.key} value={option.key}>
            {option.label}
          </SelectItem>
        ))}
      </SelectContent>
    </Select>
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
  if (!options.length && !Object.keys(value).length) return null;
  const title = t(expression ? 'modelInspector.vrmExpressionPresets' : 'stageModel.morphWeights');
  return (
    <div role="group" aria-label={title} className="space-y-1.5 text-xs">
      <div className="text-[11px] font-medium text-muted-foreground">{title}</div>
      {Object.entries(value).map(([key, weight]) => (
        <div key={key} className="flex items-center gap-1.5 py-0.5">
          <div className="min-w-0 flex-1">
            {live ? (
              <label className="block space-y-1">
                <span className="flex items-center justify-between text-[11px]">
                  <span className="truncate">{key}</span>
                  <span className="font-mono text-muted-foreground">{weight}</span>
                </span>
                <input
                  aria-label={key}
                  className="block h-1.5 w-full cursor-pointer accent-primary disabled:cursor-not-allowed disabled:opacity-50"
                  type="range"
                  min={min}
                  max={max}
                  step={0.01}
                  disabled={disabled}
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
          <Button
            type="button"
            size="icon-xs"
            variant="ghost"
            disabled={disabled}
            aria-label={t('stageModel.remove') + ' ' + key}
            onClick={() => {
              const next = { ...value };
              delete next[key];
              onChange(next);
            }}
          >
            <X className="size-3" aria-hidden="true" />
          </Button>
        </div>
      ))}
      <ModelActionSelect
        label={t(expression ? 'humanoidModel.addExpression' : 'stageModel.addMorph')}
        options={options.filter((option) => !Object.hasOwn(value, option.key))}
        disabled={disabled}
        onChange={(key) => {
          const option = options.find((item) => item.key === key);
          if (option)
            onChange({ ...value, [key]: Math.min(max, Math.max(min, option.defaultWeight)) });
        }}
      />
    </div>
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
  const title = t('stageModel.nodeVisibility');
  return (
    <div role="group" aria-label={title} className="space-y-1.5 text-xs">
      <div className="text-[11px] font-medium text-muted-foreground">{title}</div>
      {Object.entries(value).map(([key, visible]) => (
        <div
          key={key}
          className="flex items-center justify-between gap-2 rounded bg-muted/40 px-2 py-1"
        >
          <label className="flex min-w-0 flex-1 items-center gap-2 text-xs">
            <Switch
              size="sm"
              checked={visible}
              disabled={disabled}
              onCheckedChange={(checked) => onChange({ ...value, [key]: checked })}
            />
            <span className="truncate">{key}</span>
          </label>
          <Button
            type="button"
            size="icon-xs"
            variant="ghost"
            disabled={disabled}
            aria-label={t('stageModel.remove') + ' ' + key}
            onClick={() => {
              const next = { ...value };
              delete next[key];
              onChange(next);
            }}
          >
            <X className="size-3" aria-hidden="true" />
          </Button>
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
    </div>
  );
}
