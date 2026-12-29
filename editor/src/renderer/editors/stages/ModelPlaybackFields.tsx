import { useTranslation } from 'react-i18next';
import { Plus, X, type LucideIcon } from 'lucide-react';
import { Button } from '@/components/ui/button';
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
import { LiveSlider } from './inspector/LiveSlider';
import { ScrubNumberField } from './inspector/ScrubNumberField';
import { StageParameterControl } from './inspector/StageParameterControl';

type InitialClip = NonNullable<ModelAttachment['clips']>[number];
export type ModelPlaybackFieldsValue = InitialClip & { fadeMs?: number };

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
  shownKeys = [],
  parameterPath,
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
  /** Weights to show without a value of their own, such as bound ones. They cannot be removed. */
  shownKeys?: readonly string[];
  /** Address of a weight that Composition Inputs can feed. */
  parameterPath?: (key: string) => string;
  onChange: (value: Record<string, number>) => unknown;
  onScrub?: (value: Record<string, number>) => void;
  onScrubCancel?: () => void;
}) {
  const { t } = useTranslation('workspace');
  if (!options.length && !Object.keys(value).length && !shownKeys.length) return null;
  const defaultWeight = (key: string) =>
    Math.min(max, Math.max(min, options.find((option) => option.key === key)?.defaultWeight ?? 0));
  const rows = [...new Set([...Object.keys(value), ...shownKeys])];
  const title = t(expression ? 'modelInspector.vrmExpressionPresets' : 'stageModel.morphWeights');
  return (
    <div role="group" aria-label={title} className="space-y-1.5 text-xs">
      <div className="text-[11px] font-medium text-muted-foreground">{title}</div>
      {rows.map((key) => {
        const authored = value[key] ?? defaultWeight(key);
        const field = (weight: number, readOnly: boolean) =>
          live ? (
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
                disabled={disabled || readOnly}
                value={weight}
                onChange={(event) =>
                  onChange({ ...value, [key]: event.currentTarget.valueAsNumber })
                }
              />
            </label>
          ) : onScrub ? (
            <LiveSlider
              label={key}
              value={weight}
              min={min}
              max={max}
              disabled={disabled || readOnly}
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
              disabled={disabled || readOnly}
              onChange={(next) => onChange({ ...value, [key]: next })}
            />
          );
        return (
          <div key={key} className="flex items-center gap-1.5 py-0.5">
            <div className="min-w-0 flex-1">
              {parameterPath ? (
                <StageParameterControl
                  path={parameterPath(key)}
                  label={t('stageInspector.parameter.morphWeight', { name: key })}
                  value={authored}
                >
                  {(shown) => field(shown.value, shown.readOnly)}
                </StageParameterControl>
              ) : (
                field(authored, false)
              )}
            </div>
            <Button
              type="button"
              size="icon-xs"
              variant="ghost"
              disabled={disabled || shownKeys.includes(key)}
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
        );
      })}
      <ModelActionSelect
        label={t(expression ? 'humanoidModel.addExpression' : 'stageModel.addMorph')}
        options={options.filter((option) => !rows.includes(option.key))}
        disabled={disabled}
        onChange={(key) => {
          if (options.some((item) => item.key === key))
            onChange({ ...value, [key]: defaultWeight(key) });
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
