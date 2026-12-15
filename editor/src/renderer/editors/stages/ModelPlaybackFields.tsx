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

export function ModelMorphWeightsFields({
  options,
  value,
  disabled = false,
  live = false,
  min = -4,
  max = 4,
  expression = false,
  onChange,
}: {
  options: readonly Pick<ModelMorphOption, 'key' | 'label' | 'defaultWeight'>[];
  value: Record<string, number>;
  disabled?: boolean;
  live?: boolean;
  min?: number;
  max?: number;
  expression?: boolean;
  onChange: (value: Record<string, number>) => void;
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
