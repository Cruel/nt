import { useState } from 'react';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import { useTranslation } from 'react-i18next';
import { vrmaClipOptionKey, type VrmaClipOption } from '../assets/useVrmaClips';
import { humanoidBoneNames } from '../../../shared/project-schema/humanoid-bones';
import {
  characterAssetRef,
  type Model3dProfileData,
  type CharacterData,
} from '../../../shared/project-schema/authoring-characters';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { ModelAssetInspection } from '../../../shared/model-asset-inspection';
import {
  detectExpressionOverdriveWarnings,
  detectVisemeRig,
  seedMouthMorphs,
  type VisemeRigSource,
} from '../../../shared/model-viseme-detection';
import { visemeNames, type Viseme } from '../../../shared/project-schema/authoring-speech';
import type { MaterialApplication } from '../../../shared/project-schema/authoring-material-applications';
import { ModelMorphWeightsFields, ModelVisibilityFields } from '../stages/ModelPlaybackFields';
import { HumanoidModelFields, SpringWindFields } from '../stages/HumanoidModelFields';
import {
  modelSceneIndex,
  modelOccurrenceSelectors,
  resolveModelOccurrenceEditor,
} from '../stages/model-occurrence-editing';

type Profile = Model3dProfileData;
type Pose = Profile['poses'][number];
type Blink = NonNullable<Profile['automaticAnimations']['blink']>;
type Speaking = NonNullable<Profile['automaticAnimations']['speaking']>;
type Expression = Exclude<
  CharacterData['expressions'][number]['profiles'][number],
  { layers: unknown }
>;
type Appearance = Exclude<
  CharacterData['appearances'][number]['profiles'][number],
  { layers: unknown }
>;
type Gesture = Extract<CharacterData['gestures'][number]['profiles'][number], { clip: string }>;
type Idle = NonNullable<CharacterData['idles'][number]['profiles']>[number];
type Timing =
  | { mode?: 'interval'; intervalMs: number }
  | {
      mode: 'random-range';
      minIntervalMs: number;
      maxIntervalMs: number;
      doubleBlinkChance?: number;
    };
type Options = readonly { key: string; label: string }[];
type ClipSelection = Pick<Pose, 'clip' | 'clipAsset'>;
const field = 'block w-full rounded border bg-background px-2 py-1 text-xs';
const button = 'rounded border px-2 py-1 text-xs hover:bg-accent disabled:opacity-50';
const list = (values: readonly string[]) => values.map((key) => ({ key, label: key }));
const sparse = <T,>(value: Record<string, T>) => (Object.keys(value).length ? value : undefined);
const replaceKey = <T,>(
  values: Record<string, T> | undefined,
  key: string,
  value: T | undefined,
) => {
  const next = { ...values };
  if (value === undefined) delete next[key];
  else next[key] = value;
  return sparse(next);
};

function Choice({
  label,
  value,
  options,
  onChange,
  empty = '—',
  required = false,
  disabled = false,
}: {
  label: string;
  value?: string;
  options: Options;
  onChange: (value: string) => void;
  empty?: string;
  required?: boolean;
  disabled?: boolean;
}) {
  return (
    <label className="block text-xs">
      {label}
      <select
        className={field}
        value={value ?? ''}
        disabled={disabled}
        onChange={(e) => onChange(e.currentTarget.value)}
      >
        {!required && <option value="">{empty}</option>}
        {value && !options.some((item) => item.key === value) && (
          <option value={value}>{value} (unresolved)</option>
        )}
        {options.map((item) => (
          <option key={item.key} value={item.key}>
            {item.label}
          </option>
        ))}
      </select>
    </label>
  );
}
function CharacterClipChoice({
  label,
  value,
  options,
  external = [],
  onChange,
}: {
  label: string;
  value?: ClipSelection;
  options: Options;
  external?: readonly VrmaClipOption[];
  onChange: (selection: ClipSelection) => void;
}) {
  const { t } = useTranslation('workspace');
  const externalKey =
    value?.clipAsset && value.clip
      ? vrmaClipOptionKey({ assetId: value.clipAsset.$ref.id, clip: value.clip })
      : undefined;
  return (
    <>
      <Choice
        label={label}
        value={value?.clipAsset ? undefined : value?.clip}
        options={options}
        onChange={(clip) => onChange({ clip: clip || undefined, clipAsset: undefined })}
      />
      {(external.length > 0 || externalKey) && (
        <Choice
          label={t('modelInspector.externalVrma')}
          value={externalKey}
          options={external.map((item) => ({ key: vrmaClipOptionKey(item), label: item.label }))}
          onChange={(key) => {
            const selected = external.find((item) => vrmaClipOptionKey(item) === key);
            if (selected)
              onChange({ clip: selected.clip, clipAsset: characterAssetRef(selected.assetId) });
            else if (!key && externalKey) onChange({ clip: undefined, clipAsset: undefined });
          }}
        />
      )}
    </>
  );
}
function NumberField({
  label,
  value,
  min,
  max,
  step = 'any',
  onChange,
}: {
  label: string;
  value: number;
  min?: number;
  max?: number;
  step?: number | 'any';
  onChange: (value: number) => void;
}) {
  return (
    <label className="block text-xs">
      {label}
      <input
        className={field}
        key={value}
        type="number"
        defaultValue={value}
        min={min}
        max={max}
        step={step}
        onBlur={(e) => {
          const n = e.currentTarget.valueAsNumber;
          if (Number.isFinite(n) && e.currentTarget.validity.valid && n !== value) onChange(n);
          e.currentTarget.value = String(value);
        }}
      />
    </label>
  );
}
export const BLINK_CADENCE_PRESETS = {
  natural: { minIntervalMs: 2500, maxIntervalMs: 5500, doubleBlinkChance: 0.2 },
  alert: { minIntervalMs: 1800, maxIntervalMs: 3600, doubleBlinkChance: 0.12 },
  nervous: { minIntervalMs: 700, maxIntervalMs: 1800, doubleBlinkChance: 0.35 },
} as const;

export function BlinkTimingFields<T extends Timing>({
  blink,
  onChange,
}: {
  blink: T;
  onChange: (value: T) => void;
}) {
  const { t } = useTranslation('workspace');
  function applyPreset(presetKey: keyof typeof BLINK_CADENCE_PRESETS) {
    const preset = BLINK_CADENCE_PRESETS[presetKey];
    const {
      mode: _mode,
      intervalMs: _interval,
      minIntervalMs: _min,
      maxIntervalMs: _max,
      doubleBlinkChance: _chance,
      ...rest
    } = blink as Omit<T, 'mode'> & {
      mode?: 'interval' | 'random-range';
      intervalMs?: number;
      minIntervalMs?: number;
      maxIntervalMs?: number;
      doubleBlinkChance?: number;
    };
    onChange({
      ...rest,
      mode: 'random-range',
      minIntervalMs: preset.minIntervalMs,
      maxIntervalMs: preset.maxIntervalMs,
      doubleBlinkChance: preset.doubleBlinkChance,
    } as unknown as T);
  }
  function setMode(mode: string) {
    const { mode: _mode, ...rest } = blink;
    if (mode === 'random-range' && blink.mode !== 'random-range') {
      const { intervalMs: _interval, ...target } = rest as Omit<T, 'mode'> & { intervalMs: number };
      const interval = Math.max(100, Math.min(60000, blink.intervalMs));
      onChange({
        ...target,
        mode: 'random-range',
        minIntervalMs: interval,
        maxIntervalMs: interval,
      } as unknown as T);
    } else if (mode === 'interval' && blink.mode === 'random-range') {
      const {
        minIntervalMs,
        maxIntervalMs: _max,
        doubleBlinkChance: _chance,
        ...target
      } = rest as Omit<T, 'mode'> & {
        minIntervalMs: number;
        maxIntervalMs: number;
        doubleBlinkChance?: number;
      };
      onChange({ ...target, intervalMs: minIntervalMs } as unknown as T);
    }
  }
  return (
    <div className="space-y-1">
      <div className="flex flex-wrap items-center gap-1">
        <span className="text-[11px] text-muted-foreground">{t('humanoidModel.blinkPresets')}</span>
        {(['natural', 'alert', 'nervous'] as const).map((presetKey) => (
          <button
            key={presetKey}
            type="button"
            className={button}
            onClick={() => applyPreset(presetKey)}
          >
            {t(`humanoidModel.blinkPreset_${presetKey}`)}
          </button>
        ))}
      </div>
      <Choice
        label="Blink mode"
        value={blink.mode ?? 'interval'}
        options={list(['interval', 'random-range'])}
        required
        onChange={setMode}
      />
      {blink.mode === 'random-range' ? (
        <>
          <NumberField
            label="Minimum blink interval (ms)"
            value={blink.minIntervalMs}
            min={100}
            max={blink.maxIntervalMs}
            step={1}
            onChange={(minIntervalMs) => onChange({ ...blink, minIntervalMs })}
          />
          <NumberField
            label="Maximum blink interval (ms)"
            value={blink.maxIntervalMs}
            min={blink.minIntervalMs}
            max={60000}
            step={1}
            onChange={(maxIntervalMs) => onChange({ ...blink, maxIntervalMs })}
          />
          <NumberField
            label="Double blink chance"
            value={blink.doubleBlinkChance ?? 0}
            min={0}
            max={1}
            onChange={(doubleBlinkChance) =>
              onChange({ ...blink, doubleBlinkChance: doubleBlinkChance || undefined })
            }
          />
        </>
      ) : (
        <NumberField
          label="Blink interval (ms)"
          value={blink.intervalMs}
          min={1}
          step={1}
          onChange={(intervalMs) => onChange({ ...blink, intervalMs })}
        />
      )}
    </div>
  );
}

type InspectedProps = {
  project: AuthoringProject;
  profile: Profile;
  inspection?: ModelAssetInspection;
  externalClips?: readonly VrmaClipOption[];
  renderableAssetIds?: readonly string[];
};
function selectors({ project, profile, inspection }: InspectedProps) {
  const model = inspection?.model;
  if (!model) return null;
  try {
    return resolveModelOccurrenceEditor(
      model,
      project.assets[profile.asset.$ref.id]?.data.modelBindings ?? [],
      {
        asset: profile.asset,
        scene: profile.scene,
        roots: profile.roots,
      },
    );
  } catch {
    return null;
  }
}
function Keys({
  label,
  value,
  options,
  onChange,
}: {
  label: string;
  value: string[];
  options: Options;
  onChange: (v: string[]) => void;
}) {
  return (
    <fieldset className="space-y-1">
      <legend className="text-xs">{label}</legend>
      {value.map((key) => (
        <div key={key} className="flex items-center justify-between text-xs">
          {key}
          <button
            className={button}
            type="button"
            aria-label={'Remove ' + key}
            onClick={() => onChange(value.filter((v) => v !== key))}
          >
            ×
          </button>
        </div>
      ))}
      <Choice
        label={'Add ' + label}
        options={options.filter((item) => !value.includes(item.key))}
        onChange={(key) => {
          if (key) onChange([...value, key]);
        }}
      />
    </fieldset>
  );
}
type Transform = NonNullable<Profile['transform']>;
function TransformFields({
  value,
  onChange,
}: {
  value: Transform;
  onChange: (v: Transform) => void;
}) {
  return (
    <div className="space-y-1">
      {(['position', 'rotationDeg', 'scale'] as const).map((key) => (
        <fieldset key={key}>
          <legend className="text-xs">{key}</legend>
          <div className="grid grid-cols-3 gap-1">
            {(['X', 'Y', 'Z'] as const).map((axis, i) => (
              <NumberField
                key={axis}
                label={axis}
                value={value[key]?.[i] ?? (key === 'scale' ? 1 : 0)}
                onChange={(n) => {
                  const vector: [number, number, number] = [
                    ...(value[key] ?? (key === 'scale' ? [1, 1, 1] : [0, 0, 0])),
                  ];
                  vector[i] = n;
                  onChange({ ...value, [key]: vector });
                }}
              />
            ))}
          </div>
        </fieldset>
      ))}
    </div>
  );
}
function Materials({
  project,
  slots,
  value,
  onChange,
}: {
  project: AuthoringProject;
  slots: Options;
  value?: Record<string, MaterialApplication>;
  onChange: (v: Record<string, MaterialApplication> | undefined) => void;
}) {
  const [pending, setPending] = useState('');
  return (
    <fieldset className="space-y-2">
      <legend className="text-xs">Material overrides</legend>
      {Object.entries(value ?? {}).map(([key, application]) => (
        <div key={key} className="rounded border p-2">
          <div className="text-xs">{key}</div>
          <MaterialApplicationEditor
            project={project}
            value={application}
            expectedRole="engine-3d"
            onChange={(next) => onChange(replaceKey(value, key, next ?? undefined))}
          />
          <button
            type="button"
            className={button}
            onClick={() => onChange(replaceKey(value, key, undefined))}
          >
            Remove {key}
          </button>
        </div>
      ))}
      <Choice
        label="Add material slot"
        value={pending}
        options={slots.filter((slot) => !value?.[slot.key])}
        onChange={setPending}
      />
      {pending && !value?.[pending] && (
        <MaterialApplicationEditor<MaterialApplication>
          project={project}
          value={null}
          expectedRole="engine-3d"
          onChange={(next) => {
            if (next) {
              onChange(replaceKey(value, pending, next));
              setPending('');
            }
          }}
        />
      )}
    </fieldset>
  );
}
function MaskChoice({
  profile,
  value,
  onChange,
}: {
  profile: Profile;
  value?: string;
  onChange: (v: string | undefined) => void;
}) {
  return (
    <Choice
      label="Layer mask"
      value={value}
      options={list(Object.keys(profile.layerMasks ?? {}))}
      onChange={(v) => onChange(v || undefined)}
    />
  );
}
function LayerMasks({
  value,
  nodes,
  onChange,
}: {
  value?: Profile['layerMasks'];
  nodes: Options;
  onChange: (v: Profile['layerMasks']) => void;
}) {
  const [name, setName] = useState('');
  return (
    <fieldset className="space-y-2">
      <legend className="text-xs">Layer masks</legend>
      {Object.entries(value ?? {}).map(([key, keys]) => (
        <div key={key} className="border p-2">
          <div className="text-xs">{key}</div>
          <Keys
            label="Nodes"
            value={keys}
            options={nodes}
            onChange={(next) => onChange(replaceKey(value, key, next.length ? next : undefined))}
          />
          <button
            className={button}
            type="button"
            onClick={() => onChange(replaceKey(value, key, undefined))}
          >
            Remove mask
          </button>
        </div>
      ))}
      <label className="block text-xs">
        Mask name
        <input className={field} value={name} onChange={(e) => setName(e.currentTarget.value)} />
      </label>
      <Choice
        label="First mask node"
        options={nodes}
        disabled={!name.trim() || !!value?.[name.trim()]}
        onChange={(key) => {
          if (key && name.trim()) {
            onChange({ ...value, [name.trim()]: [key] });
            setName('');
          }
        }}
      />
    </fieldset>
  );
}
function ExpressionSmoothingFields({
  value,
  onChange,
}: {
  value: Profile['expressionSmoothing'];
  onChange: (value: Profile['expressionSmoothing']) => void;
}) {
  const { t } = useTranslation('workspace');
  const mode = value?.mode === 'spring' ? 'spring' : 'smooth-damp';
  const smoothTimeMs = value?.mode === 'spring' ? 120 : (value?.smoothTimeMs ?? 120);
  const stiffness = value?.mode === 'spring' ? (value.stiffness ?? 180) : 180;
  const dampingRatio = value?.mode === 'spring' ? (value.dampingRatio ?? 0.7) : 0.7;
  const emitSmoothDamp = (ms: number) =>
    onChange(ms === 120 ? undefined : { mode: 'smooth-damp', smoothTimeMs: ms });
  const emitSpring = (nextStiffness: number, nextDampingRatio: number) =>
    onChange({
      mode: 'spring',
      stiffness: nextStiffness === 180 ? undefined : nextStiffness,
      dampingRatio: nextDampingRatio === 0.7 ? undefined : nextDampingRatio,
    });
  return (
    <fieldset className="space-y-2 rounded border p-2">
      <legend className="text-xs">{t('humanoidModel.expressionSmoothing')}</legend>
      <Choice
        label={t('humanoidModel.expressionSmoothingMode')}
        required
        value={mode}
        options={[
          { key: 'smooth-damp', label: t('humanoidModel.expressionSmoothingSmoothDamp') },
          { key: 'spring', label: t('humanoidModel.expressionSmoothingSpring') },
        ]}
        onChange={(nextMode) => {
          if (nextMode === 'spring') emitSpring(stiffness, dampingRatio);
          else emitSmoothDamp(smoothTimeMs);
        }}
      />
      {mode === 'smooth-damp' ? (
        <NumberField
          label={t('humanoidModel.expressionSmoothingSmoothTimeMs')}
          value={smoothTimeMs}
          min={0}
          max={10000}
          step={1}
          onChange={emitSmoothDamp}
        />
      ) : (
        <div className="grid grid-cols-2 gap-1">
          <NumberField
            label={t('humanoidModel.expressionSmoothingStiffness')}
            value={stiffness}
            min={1}
            max={2000}
            step="any"
            onChange={(nextStiffness) => emitSpring(nextStiffness, dampingRatio)}
          />
          <NumberField
            label={t('humanoidModel.expressionSmoothingDampingRatio')}
            value={dampingRatio}
            min={0.1}
            max={2}
            step="any"
            onChange={(nextDampingRatio) => emitSpring(stiffness, nextDampingRatio)}
          />
        </div>
      )}
    </fieldset>
  );
}
function ExpressionFadeOverrideField({
  value,
  onChange,
}: {
  value: number | undefined;
  onChange: (value: number | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <label className="block text-xs">
      {t('humanoidModel.expressionFadeOverride')}
      <div className="flex items-center gap-1">
        <input
          className={field}
          type="number"
          min={0}
          max={10000}
          step={1}
          placeholder={t('humanoidModel.inheritProfileSmoothing')}
          value={value ?? ''}
          onChange={(e) => {
            const raw = e.currentTarget.value.trim();
            if (raw === '') {
              onChange(undefined);
              return;
            }
            const parsed = Number(raw);
            if (Number.isFinite(parsed)) onChange(Math.min(10000, Math.max(0, Math.round(parsed))));
          }}
        />
        {value !== undefined && (
          <button className={button} type="button" onClick={() => onChange(undefined)}>
            {t('humanoidModel.inheritProfileSmoothing')}
          </button>
        )}
      </div>
    </label>
  );
}
function visemeSourceLabel(source: VisemeRigSource, t: (key: string) => string): string {
  switch (source) {
    case 'vrchat':
      return t('modelInspector.visemeSourceVrchat');
    case 'oculus':
      return t('modelInspector.visemeSourceOculus');
    case 'arkit':
      return t('modelInspector.visemeSourceArkit');
    case 'mixed':
      return t('modelInspector.visemeSourceMixed');
    case 'none':
      return t('modelInspector.visemeSourceNone');
  }
}

function VisemeBindingsFields({
  model,
  morphs,
  expressionNames,
  value,
  requireNonEmpty,
  onChange,
}: {
  model: ModelAssetInspection['model'] | undefined;
  morphs: NonNullable<ReturnType<typeof selectors>>['morphs'];
  expressionNames: string[];
  value: Speaking['visemes'];
  requireNonEmpty: boolean;
  onChange: (next: Speaking['visemes']) => void;
}) {
  const { t } = useTranslation('workspace');
  const detected = detectVisemeRig(model, morphs);
  const current = value ?? {};
  const boundVisemes = visemeNames.filter((name) => current[name] !== undefined);
  const unboundVisemes = visemeNames.filter((name) => current[name] === undefined);

  const update = (next: Record<string, NonNullable<Speaking['visemes']>[Viseme] | undefined>) => {
    const cleaned: NonNullable<Speaking['visemes']> = {};
    for (const name of visemeNames) {
      const entry = next[name];
      if (
        entry &&
        (Object.keys(entry.morphWeights ?? {}).length > 0 ||
          Object.keys(entry.expressionWeights ?? {}).length > 0)
      ) {
        cleaned[name] = entry;
      }
    }
    onChange(Object.keys(cleaned).length > 0 ? cleaned : undefined);
  };

  return (
    <fieldset className="space-y-2 rounded border p-2">
      <legend className="text-xs">{t('modelInspector.visemeBindings')}</legend>
      <div className="flex flex-wrap items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('modelInspector.detectedVisemeRig', {
            source: visemeSourceLabel(detected.source, t),
            count: detected.detectedCount,
          })}
        </span>
        <button
          className={button}
          type="button"
          disabled={detected.detectedCount === 0}
          onClick={() => update({ ...current, ...detected.bindings })}
        >
          {t('modelInspector.autoDetectVisemes')}
        </button>
      </div>
      {boundVisemes.map((viseme) => {
        const binding = current[viseme]!;
        const canRemove = !requireNonEmpty || boundVisemes.length > 1;
        return (
          <div key={viseme} className="space-y-1 rounded border p-1.5">
            <div className="flex items-center justify-between gap-2">
              <span className="font-mono text-xs">{viseme}</span>
              <button
                className={button}
                type="button"
                disabled={!canRemove}
                aria-label={t('modelInspector.removeVisemeBinding', { viseme })}
                onClick={() => {
                  const next = { ...current };
                  delete next[viseme];
                  update(next);
                }}
              >
                ×
              </button>
            </div>
            {morphs.length > 0 && (
              <details open={!!binding.morphWeights}>
                <summary className="cursor-pointer text-[11px]">
                  {t('modelInspector.visemeMorphWeights')}
                </summary>
                <ModelMorphWeightsFields
                  options={morphs}
                  value={binding.morphWeights ?? {}}
                  min={0}
                  max={1}
                  live
                  onChange={(morphWeights) => {
                    update({
                      ...current,
                      [viseme]: {
                        ...binding,
                        morphWeights: sparse(morphWeights),
                      },
                    });
                  }}
                />
              </details>
            )}
            {expressionNames.length > 0 && (
              <details open={!!binding.expressionWeights}>
                <summary className="cursor-pointer text-[11px]">
                  {t('modelInspector.visemeExpressionWeights')}
                </summary>
                <ModelMorphWeightsFields
                  expression
                  options={expressionNames.map((name) => ({
                    key: name,
                    label: name,
                    defaultWeight: 0,
                  }))}
                  value={binding.expressionWeights ?? {}}
                  min={0}
                  max={1}
                  live
                  onChange={(expressionWeights) => {
                    update({
                      ...current,
                      [viseme]: {
                        ...binding,
                        expressionWeights: sparse(expressionWeights),
                      },
                    });
                  }}
                />
              </details>
            )}
          </div>
        );
      })}
      {unboundVisemes.length > 0 && (morphs.length > 0 || expressionNames.length > 0) && (
        <Choice
          label={t('modelInspector.addVisemeBinding')}
          options={list(unboundVisemes)}
          onChange={(selected) => {
            if (!selected) return;
            const viseme = selected as Viseme;
            const defaultBinding =
              detected.bindings[viseme] ??
              (morphs[0]
                ? { morphWeights: { [morphs[0].key]: 1 } }
                : expressionNames[0]
                  ? { expressionWeights: { [expressionNames[0]]: 1 } }
                  : undefined);
            if (defaultBinding) update({ ...current, [viseme]: defaultBinding });
          }}
        />
      )}
    </fieldset>
  );
}

function Automatic({
  profile,
  model,
  opts,
  expressionNames,
  onChange,
}: {
  profile: Profile;
  model: ModelAssetInspection['model'] | undefined;
  opts: ReturnType<typeof selectors>;
  expressionNames: string[];
  onChange: (v: Profile['automaticAnimations']) => void;
}) {
  const { t } = useTranslation('workspace');
  const { blink, speaking } = profile.automaticAnimations;
  const clips = opts?.clips ?? [];
  const morphs = opts?.morphs ?? [];
  const vrmBlink =
    expressionNames.includes('blink') ||
    (expressionNames.includes('blinkLeft') && expressionNames.includes('blinkRight'));
  const vrmSpeaking = expressionNames.includes('aa');
  const speakingKind = speaking
    ? 'vrm' in speaking
      ? 'vrm'
      : 'clip' in speaking
        ? 'clip'
        : 'morphWeights' in speaking
          ? 'morph'
          : 'visemes'
    : '';
  const detectedVisemes = detectVisemeRig(model, morphs);
  const setBlink = (value: Blink | null) =>
    onChange({ ...profile.automaticAnimations, blink: value });
  const setSpeaking = (value: Speaking | null) =>
    onChange({ ...profile.automaticAnimations, speaking: value });
  return (
    <fieldset className="space-y-2 rounded border p-2">
      <legend className="text-xs">Automatic animation behavior</legend>
      <Choice
        label="Blink target"
        value={blink ? (blink.vrm ? 'vrm' : blink.clip ? 'clip' : 'morph') : ''}
        options={list(['morph', 'clip', 'vrm']).filter((item) =>
          item.key === 'vrm'
            ? vrmBlink || !!blink?.vrm
            : item.key === 'morph'
              ? morphs.length > 0
              : clips.length > 0,
        )}
        onChange={(kind) => {
          if (!kind) setBlink(null);
          else {
            const {
              clip: _clip,
              morphWeights: _weights,
              vrm: _vrm,
              ...rest
            } = blink ?? { intervalMs: 3000 };
            if (kind === 'vrm') setBlink({ ...rest, vrm: true });
            if (kind === 'clip' && clips[0]) setBlink({ ...rest, clip: clips[0].key });
            if (kind === 'morph' && morphs[0])
              setBlink({ ...rest, morphWeights: { [morphs[0].key]: 1 } });
          }
        }}
      />
      {blink && (
        <>
          <BlinkTimingFields blink={blink} onChange={setBlink} />
          {blink.vrm ? null : blink.clip ? (
            <Choice
              label="Blink clip"
              required
              value={blink.clip}
              options={clips}
              onChange={(clip) => setBlink({ ...blink, clip })}
            />
          ) : (
            <ModelMorphWeightsFields
              options={morphs}
              value={blink.morphWeights ?? {}}
              min={0}
              max={1}
              live
              onChange={(morphWeights) => setBlink({ ...blink, morphWeights })}
            />
          )}
          {(['closeMs', 'holdMs', 'openMs'] as const).map((key) => (
            <NumberField
              key={key}
              label={key}
              value={blink[key] ?? (key === 'holdMs' ? 30 : 80)}
              min={key === 'holdMs' ? 0 : 1}
              step={1}
              onChange={(value) => setBlink({ ...blink, [key]: value })}
            />
          ))}
          <label className="flex items-center gap-1.5 text-xs">
            <input
              type="checkbox"
              checked={blink.blinkOnGazeShift ?? false}
              onChange={(e) => {
                const enabled = e.currentTarget.checked;
                setBlink({
                  ...blink,
                  blinkOnGazeShift: enabled ? true : undefined,
                  gazeShiftThresholdDeg: enabled ? blink.gazeShiftThresholdDeg : undefined,
                  gazeShiftCooldownMs: enabled ? blink.gazeShiftCooldownMs : undefined,
                });
              }}
            />
            {t('humanoidModel.blinkOnGazeShift')}
          </label>
          {blink.blinkOnGazeShift && (
            <div className="grid grid-cols-2 gap-1">
              <NumberField
                label={t('humanoidModel.gazeShiftThresholdDeg')}
                value={blink.gazeShiftThresholdDeg ?? 20}
                min={1}
                max={180}
                step={1}
                onChange={(value) =>
                  setBlink({
                    ...blink,
                    gazeShiftThresholdDeg: value === 20 ? undefined : value,
                  })
                }
              />
              <NumberField
                label={t('humanoidModel.gazeShiftCooldownMs')}
                value={blink.gazeShiftCooldownMs ?? 400}
                min={0}
                max={60000}
                step={10}
                onChange={(value) =>
                  setBlink({
                    ...blink,
                    gazeShiftCooldownMs: value === 400 ? undefined : value,
                  })
                }
              />
            </div>
          )}
        </>
      )}
      <Choice
        label="Speaking target"
        value={speakingKind}
        options={[
          ...list(['morph', 'clip', 'vrm']).filter((item) =>
            item.key === 'vrm'
              ? vrmSpeaking || speakingKind === 'vrm'
              : item.key === 'morph'
                ? morphs.length > 0
                : clips.length > 0,
          ),
          ...(detectedVisemes.detectedCount > 0 ||
          morphs.length > 0 ||
          expressionNames.length > 0 ||
          speakingKind === 'visemes'
            ? [{ key: 'visemes', label: t('modelInspector.speakingTargetVisemes') }]
            : []),
        ]}
        onChange={(kind) => {
          const shared = speaking
            ? {
                syncMode: speaking.syncMode,
                voiceThreshold: speaking.voiceThreshold,
                visemes: speaking.visemes,
                loudnessEmphasis: speaking.loudnessEmphasis,
                visemeSmoothMs: speaking.visemeSmoothMs,
              }
            : {};
          if (!kind) setSpeaking(null);
          else if (kind === 'vrm') setSpeaking({ vrm: true, ...shared });
          else if (kind === 'clip' && clips[0]) setSpeaking({ clip: clips[0].key, ...shared });
          else if (kind === 'morph' && morphs[0])
            setSpeaking({ morphWeights: { [morphs[0].key]: 1 }, ...shared });
          else if (kind === 'visemes') {
            const initial =
              speaking?.visemes && Object.keys(speaking.visemes).length > 0
                ? speaking.visemes
                : detectedVisemes.detectedCount > 0
                  ? detectedVisemes.bindings
                  : morphs[0]
                    ? { aa: { morphWeights: { [morphs[0].key]: 1 } } }
                    : expressionNames[0]
                      ? { aa: { expressionWeights: { [expressionNames[0]]: 1 } } }
                      : undefined;
            if (initial) setSpeaking({ ...shared, visemes: initial });
          }
        }}
      />
      {speaking && (
        <>
          <Choice
            label="Speaking sync mode"
            value={speaking.syncMode ?? 'auto'}
            required
            options={list(['auto', 'voice', 'text', 'always'])}
            onChange={(v) =>
              setSpeaking({
                ...speaking,
                syncMode: v === 'auto' ? undefined : (v as Speaking['syncMode']),
              })
            }
          />
          <NumberField
            label="Voice threshold"
            value={speaking.voiceThreshold ?? 0.04}
            min={0.005}
            max={0.5}
            onChange={(voiceThreshold) => setSpeaking({ ...speaking, voiceThreshold })}
          />
          {'vrm' in speaking ? null : 'clip' in speaking ? (
            <>
              <Choice
                label="Speaking clip"
                required
                value={speaking.clip}
                options={clips}
                onChange={(clip) => setSpeaking({ ...speaking, clip })}
              />
              <MaskChoice
                profile={profile}
                value={speaking.layerMask}
                onChange={(layerMask) => setSpeaking({ ...speaking, layerMask })}
              />
            </>
          ) : 'morphWeights' in speaking ? (
            <>
              <ModelMorphWeightsFields
                options={morphs}
                value={speaking.morphWeights}
                min={0}
                max={1}
                live
                onChange={(morphWeights) => setSpeaking({ ...speaking, morphWeights })}
              />
              <NumberField
                label="Attack (ms)"
                value={speaking.attackMs ?? 50}
                min={0}
                max={1000}
                onChange={(attackMs) => setSpeaking({ ...speaking, attackMs })}
              />
              <NumberField
                label="Release (ms)"
                value={speaking.releaseMs ?? 100}
                min={0}
                max={2000}
                onChange={(releaseMs) => setSpeaking({ ...speaking, releaseMs })}
              />
              <NumberField
                label="Gain"
                value={speaking.gain ?? 1}
                min={0.001}
                max={16}
                onChange={(gain) => setSpeaking({ ...speaking, gain })}
              />
            </>
          ) : null}
          <NumberField
            label={t('modelInspector.loudnessEmphasis')}
            value={speaking.loudnessEmphasis ?? 0.35}
            min={0}
            max={1}
            onChange={(value) =>
              setSpeaking({
                ...speaking,
                loudnessEmphasis: Math.abs(value - 0.35) < 1e-6 ? undefined : value,
              })
            }
          />
          <label className="flex items-center gap-1.5 text-xs">
            <input
              type="checkbox"
              checked={speaking.visemeSmoothMs === 0}
              onChange={(e) =>
                setSpeaking({
                  ...speaking,
                  visemeSmoothMs: e.currentTarget.checked ? 0 : undefined,
                })
              }
            />
            {t('modelInspector.visemeRaw')}
          </label>
          <label className="block text-xs">
            {t('modelInspector.visemeSmoothMs')}
            <input
              className={field}
              type="number"
              min={0}
              max={500}
              step={1}
              placeholder={t('modelInspector.visemeSmoothDefault')}
              value={speaking.visemeSmoothMs ?? ''}
              onChange={(e) => {
                const raw = e.currentTarget.value.trim();
                if (raw === '') {
                  setSpeaking({ ...speaking, visemeSmoothMs: undefined });
                  return;
                }
                const parsed = Number(raw);
                if (Number.isFinite(parsed))
                  setSpeaking({
                    ...speaking,
                    visemeSmoothMs: Math.min(500, Math.max(0, Math.round(parsed))),
                  });
              }}
            />
          </label>
          <VisemeBindingsFields
            model={model}
            morphs={morphs}
            expressionNames={expressionNames}
            value={speaking.visemes}
            requireNonEmpty={speakingKind === 'visemes'}
            onChange={(visemes) => setSpeaking({ ...speaking, visemes } as Speaking)}
          />
        </>
      )}
    </fieldset>
  );
}
export function ModelCharacterProfileFields({
  project,
  profile,
  inspection,
  externalClips,
  renderableAssetIds,
  onChange,
}: InspectedProps & { onChange: (patch: Partial<Profile>) => void }) {
  const { t } = useTranslation('workspace');
  const opts = selectors({ project, profile, inspection });
  const model = inspection?.model;
  const scene = model ? modelSceneIndex(model, profile.scene) : null;
  const roots =
    model && scene !== null
      ? modelOccurrenceSelectors(
          model,
          project.assets[profile.asset.$ref.id]?.data.modelBindings ?? [],
          scene,
        ).nodes
      : [];
  const assets = Object.entries(project.assets)
    .filter(
      ([id, record]) =>
        record.data.kind === 'model' &&
        (renderableAssetIds === undefined || renderableAssetIds.includes(id)),
    )
    .map(([key, record]) => ({ key, label: record.label }));
  const setPose = (id: string, patch: Partial<Pose>) =>
    onChange({
      poses: profile.poses.map((pose) => (pose.id === id ? { ...pose, ...patch } : pose)),
    });
  return (
    <div className="space-y-2">
      <Choice
        label="Model Asset"
        value={profile.asset.$ref.id}
        options={assets}
        required
        onChange={(id) => {
          if (
            id !== profile.asset.$ref.id &&
            window.confirm('Change Model Asset? Existing Model selectors may need repair.')
          )
            onChange({ asset: characterAssetRef(id) });
        }}
      />
      {inspection?.diagnostics.map((diagnostic, i) => (
        <p key={i} className="text-xs text-destructive">
          {diagnostic.message}
        </p>
      ))}
      <Choice
        label="Model scene"
        value={profile.scene}
        options={(model?.scenes ?? [])
          .filter(
            (item, _, all) => item.name && all.filter((s) => s.name === item.name).length === 1,
          )
          .map((item) => ({ key: item.name, label: item.name }))}
        onChange={(scene) => onChange({ scene: scene || undefined, roots: undefined })}
      />
      <Keys
        label="Roots"
        value={profile.roots ?? []}
        options={roots}
        onChange={(roots) => onChange({ roots: roots.length ? roots : undefined })}
      />
      <details>
        <summary className="text-xs">Model alignment</summary>
        <TransformFields
          value={profile.transform ?? {}}
          onChange={(transform) => onChange({ transform })}
        />
      </details>
      {(['castShadows', 'receiveShadows'] as const).map((key) => (
        <label key={key} className="flex items-center gap-2 text-xs">
          <input
            type="checkbox"
            checked={profile[key] ?? true}
            onChange={(e) => onChange({ [key]: e.currentTarget.checked ? undefined : false })}
          />
          {key}
        </label>
      ))}
      <Materials
        project={project}
        slots={opts?.textures ?? []}
        value={profile.materialOverrides}
        onChange={(materialOverrides) => onChange({ materialOverrides })}
      />
      <LayerMasks
        value={profile.layerMasks}
        nodes={[
          ...humanoidBoneNames
            .filter((bone) => {
              const index = model?.humanoid?.bones[bone];
              return index !== undefined && opts?.writable.some((item) => item.index === index);
            })
            .map((bone) => ({ key: bone, label: bone })),
          ...(opts?.writable ?? []).filter(
            (item) =>
              !humanoidBoneNames.some((bone) => model?.humanoid?.bones[bone] === item.index),
          ),
        ]}
        onChange={(layerMasks) => onChange({ layerMasks })}
      />
      <HumanoidModelFields
        value={profile}
        nodes={opts?.writable ?? []}
        humanoid={!!model?.meta}
        disabled={!opts}
        onChange={onChange}
      />
      {(model?.springBones || profile.springWind) && (
        <SpringWindFields
          value={profile.springWind}
          onChange={(springWind) => onChange({ springWind })}
        />
      )}
      <ExpressionSmoothingFields
        value={profile.expressionSmoothing}
        onChange={(expressionSmoothing) => onChange({ expressionSmoothing })}
      />
      <fieldset className="space-y-2 rounded border p-2">
        <legend className="text-xs">{t('modelInspector.mouthMorphs')}</legend>
        <label className="flex items-center gap-2 text-xs">
          <input
            type="checkbox"
            checked={profile.autoMouthMask ?? true}
            onChange={(e) =>
              onChange({ autoMouthMask: e.currentTarget.checked ? undefined : false })
            }
          />
          {t('modelInspector.autoMouthMask')}
        </label>
        <div className="flex flex-wrap items-center gap-2">
          <button
            className={button}
            type="button"
            disabled={!opts?.morphs.length}
            onClick={() =>
              onChange({
                mouthMorphs: seedMouthMorphs(
                  model,
                  opts?.morphs ?? [],
                  profile.automaticAnimations.speaking?.visemes,
                ),
              })
            }
          >
            {t('modelInspector.autoSeedMouthMorphs')}
          </button>
          {profile.mouthMorphs !== undefined && (
            <button
              className={button}
              type="button"
              onClick={() => onChange({ mouthMorphs: undefined })}
            >
              {t('modelInspector.mouthMorphsUseAuto')}
            </button>
          )}
        </div>
        {profile.mouthMorphs === undefined && (
          <p className="text-[11px] text-muted-foreground">{t('modelInspector.mouthMorphsAuto')}</p>
        )}
        <Keys
          label={t('modelInspector.mouthMorphs')}
          value={profile.mouthMorphs ?? []}
          options={opts?.morphs ?? []}
          onChange={(mouthMorphs) => onChange({ mouthMorphs })}
        />
      </fieldset>
      <fieldset className="space-y-2">
        <legend className="text-xs">Poses</legend>
        <button
          className={button}
          type="button"
          onClick={() => {
            let n = 1;
            while (profile.poses.some((p) => p.id === 'pose-' + n)) n++;
            onChange({ poses: [...profile.poses, { id: 'pose-' + n, label: 'Pose' }] });
          }}
        >
          Add Pose
        </button>
        {profile.poses.map((pose) => (
          <div key={pose.id} className="space-y-2 rounded border p-2">
            <label className="block text-xs">
              Pose label
              <input
                className={field}
                value={pose.label}
                onChange={(e) => setPose(pose.id, { label: e.currentTarget.value })}
              />
            </label>
            <CharacterClipChoice
              label="Pose clip"
              value={pose}
              options={opts?.clips ?? []}
              external={model?.meta ? externalClips : undefined}
              onChange={(selection) => setPose(pose.id, selection)}
            />
            <Choice
              label="Loop mode"
              required
              value={pose.loopMode ?? 'loop'}
              options={list(['loop', 'once', 'ping-pong'])}
              onChange={(loopMode) =>
                setPose(pose.id, {
                  loopMode: loopMode === 'loop' ? undefined : (loopMode as Pose['loopMode']),
                })
              }
            />
            <NumberField
              label="Rate"
              value={pose.rate ?? 1}
              min={0.0001}
              max={64}
              onChange={(rate) => setPose(pose.id, { rate: rate === 1 ? undefined : rate })}
            />
            <NumberField
              label="Fade (ms)"
              value={pose.fadeMs ?? 0}
              min={0}
              max={10000}
              step={1}
              onChange={(fadeMs) => setPose(pose.id, { fadeMs: fadeMs || undefined })}
            />
            <ModelMorphWeightsFields
              options={opts?.morphs ?? []}
              value={pose.morphWeights ?? {}}
              live
              onChange={(v) => setPose(pose.id, { morphWeights: sparse(v) })}
            />
            {Object.entries(pose.nodeOverrides ?? {}).map(([key, override]) => (
              <div className="rounded border p-2" key={key}>
                <div className="text-xs">{key}</div>
                <Choice
                  label="Override mode"
                  value={override.mode ?? 'replace'}
                  required
                  options={list(['replace', 'additive'])}
                  onChange={(mode) =>
                    setPose(pose.id, {
                      nodeOverrides: replaceKey(pose.nodeOverrides, key, {
                        ...override,
                        mode: mode === 'replace' ? undefined : 'additive',
                      }),
                    })
                  }
                />
                <TransformFields
                  value={override}
                  onChange={(transform) =>
                    setPose(pose.id, {
                      nodeOverrides: replaceKey(pose.nodeOverrides, key, {
                        ...override,
                        ...transform,
                      }),
                    })
                  }
                />
                <button
                  className={button}
                  type="button"
                  onClick={() =>
                    setPose(pose.id, {
                      nodeOverrides: replaceKey(pose.nodeOverrides, key, undefined),
                    })
                  }
                >
                  Remove node override
                </button>
              </div>
            ))}
            <Choice
              label="Add node override"
              options={(opts?.writable ?? []).filter((item) => !pose.nodeOverrides?.[item.key])}
              onChange={(key) => {
                if (key)
                  setPose(pose.id, {
                    nodeOverrides: {
                      ...pose.nodeOverrides,
                      [key]: { position: [0, 0, 0], mode: 'additive' },
                    },
                  });
              }}
            />
            <button
              className={button}
              type="button"
              disabled={profile.poses.length <= 1}
              onClick={() => {
                const poses = profile.poses.filter((p) => p.id !== pose.id);
                onChange({
                  poses,
                  defaultPoseId:
                    profile.defaultPoseId === pose.id ? poses[0]!.id : profile.defaultPoseId,
                });
              }}
            >
              Delete Pose
            </button>
          </div>
        ))}
      </fieldset>
      <Automatic
        profile={profile}
        model={model}
        opts={opts}
        expressionNames={inspection?.model?.expressions?.map((expression) => expression.name) ?? []}
        onChange={(automaticAnimations) => onChange({ automaticAnimations })}
      />
    </div>
  );
}
export function ModelExpressionFields({
  project,
  profile,
  inspection,
  externalClips,
  value,
  onChange,
}: InspectedProps & { value?: Expression; onChange: (v: Expression) => void }) {
  const { t } = useTranslation('workspace');
  const opts = selectors({ project, profile, inspection });
  const next = (patch: Partial<Expression>) =>
    onChange({ profileId: profile.id, ...value, ...patch });
  const overdriveWarnings = detectExpressionOverdriveWarnings(
    inspection?.model,
    opts?.morphs ?? [],
    value ?? {},
  );
  return (
    <div className="space-y-2 rounded border p-2 text-xs">
      <div>{profile.label}</div>
      <Choice
        label={t('modelInspector.blinkPolicy')}
        value={value?.blinkPolicy ?? 'inherit'}
        options={[
          { key: 'inherit', label: t('modelInspector.blinkPolicyInherit') },
          { key: 'block', label: t('modelInspector.blinkPolicyBlock') },
          { key: 'allow', label: t('modelInspector.blinkPolicyAllow') },
        ]}
        required
        onChange={(blinkPolicy) =>
          next({
            blinkPolicy:
              blinkPolicy === 'inherit'
                ? undefined
                : (blinkPolicy as Expression['blinkPolicy']),
          })
        }
      />
      <Choice
        label={t('modelInspector.mouthPolicy')}
        value={value?.mouthPolicy ?? 'override'}
        options={[
          { key: 'override', label: t('modelInspector.mouthPolicyOverride') },
          { key: 'blend', label: t('modelInspector.mouthPolicyBlend') },
        ]}
        required
        onChange={(mouthPolicy) =>
          next({
            mouthPolicy:
              mouthPolicy === 'override'
                ? undefined
                : (mouthPolicy as Expression['mouthPolicy']),
          })
        }
      />
      {overdriveWarnings.length > 0 && (
        <div
          role="status"
          data-testid="expression-overdrive-warning"
          className="space-y-1 rounded border border-amber-500/50 bg-amber-500/10 p-2 text-[11px] text-amber-800 dark:text-amber-200"
        >
          {overdriveWarnings.map((warning, index) => (
            <p key={index}>
              {warning.kind === 'expression-sum'
                ? t('modelInspector.expressionOverdrivePresetSum', {
                    presets: warning.presets.join(', '),
                    total: warning.total.toFixed(2),
                  })
                : t('modelInspector.expressionOverdriveSharedMorph', {
                    morph: warning.morphName,
                    total: warning.total.toFixed(2),
                    sources: warning.sources.join(', '),
                  })}
            </p>
          ))}
        </div>
      )}
      <ModelMorphWeightsFields
        options={opts?.morphs ?? []}
        value={value?.morphWeights ?? {}}
        live
        onChange={(v) => next({ morphWeights: sparse(v) })}
      />
      {!!inspection?.model?.expressions?.length && (
        <ModelMorphWeightsFields
          expression
          min={0}
          max={1}
          live
          options={inspection.model.expressions.map(({ name }) => ({
            key: name,
            label: name,
            defaultWeight: 0,
          }))}
          value={value?.expressionWeights ?? {}}
          onChange={(expressionWeights) => next({ expressionWeights: sparse(expressionWeights) })}
        />
      )}
      <CharacterClipChoice
        label="Expression clip"
        value={value}
        options={opts?.clips ?? []}
        external={inspection?.model?.meta ? externalClips : undefined}
        onChange={(selection) =>
          next({ ...selection, ...(selection.clip ? {} : { layerMask: undefined }) })
        }
      />
      {value?.clip && (
        <MaskChoice
          profile={profile}
          value={value.layerMask}
          onChange={(layerMask) => next({ layerMask })}
        />
      )}
      <ExpressionFadeOverrideField value={value?.fadeMs} onChange={(fadeMs) => next({ fadeMs })} />
      <Materials
        project={project}
        slots={opts?.textures ?? []}
        value={value?.materialOverrides}
        onChange={(materialOverrides) => next({ materialOverrides })}
      />
    </div>
  );
}
export function ModelAppearanceFields({
  project,
  profile,
  inspection,
  value,
  onChange,
}: InspectedProps & { value?: Appearance; onChange: (v: Appearance) => void }) {
  const opts = selectors({ project, profile, inspection });
  const next = (patch: Partial<Appearance>) =>
    onChange({ profileId: profile.id, ...value, ...patch });
  return (
    <div className="space-y-2 rounded border p-2 text-xs">
      <div>{profile.label}</div>
      <ModelMorphWeightsFields
        options={opts?.morphs ?? []}
        value={value?.morphWeights ?? {}}
        live
        onChange={(v) => next({ morphWeights: sparse(v) })}
      />
      <ModelVisibilityFields
        options={opts?.writable ?? []}
        value={value?.nodeVisibility ?? {}}
        onChange={(v) => next({ nodeVisibility: sparse(v) })}
      />
      <Materials
        project={project}
        slots={opts?.textures ?? []}
        value={value?.materialOverrides}
        onChange={(materialOverrides) => next({ materialOverrides })}
      />
    </div>
  );
}
export function ModelGestureFields({
  project,
  profile,
  inspection,
  externalClips,
  value,
  onChange,
}: InspectedProps & { value?: Gesture; onChange: (v: Gesture | null) => void }) {
  const opts = selectors({ project, profile, inspection });
  return (
    <div className="space-y-2">
      <CharacterClipChoice
        label="Gesture clip"
        value={value}
        options={opts?.clips ?? []}
        external={inspection?.model?.meta ? externalClips : undefined}
        onChange={({ clip, clipAsset }) =>
          onChange(clip ? { profileId: profile.id, cues: [], ...value, clip, clipAsset } : null)
        }
      />
      {value && (
        <>
          <MaskChoice
            profile={profile}
            value={value.layerMask}
            onChange={(layerMask) => onChange({ ...value, layerMask })}
          />
          <NumberField
            label="Fade in (ms)"
            value={value.fadeInMs ?? 0}
            min={0}
            max={10000}
            step={1}
            onChange={(fadeInMs) => onChange({ ...value, fadeInMs: fadeInMs || undefined })}
          />
          <NumberField
            label="Fade out (ms)"
            value={value.fadeOutMs ?? 0}
            min={0}
            max={10000}
            step={1}
            onChange={(fadeOutMs) => onChange({ ...value, fadeOutMs: fadeOutMs || undefined })}
          />
        </>
      )}
    </div>
  );
}
export function ModelIdleFields({
  project,
  profile,
  inspection,
  externalClips,
  value,
  onChange,
}: InspectedProps & { value?: Idle; onChange: (v: Idle | null) => void }) {
  const opts = selectors({ project, profile, inspection });
  return (
    <div className="space-y-2 rounded border p-2 text-xs">
      <div>{profile.label}</div>
      <CharacterClipChoice
        label="Idle clip"
        value={value}
        options={opts?.clips ?? []}
        external={inspection?.model?.meta ? externalClips : undefined}
        onChange={({ clip, clipAsset }) =>
          onChange(clip ? { profileId: profile.id, ...value, clip, clipAsset } : null)
        }
      />
      {value && (
        <>
          <MaskChoice
            profile={profile}
            value={value.layerMask}
            onChange={(layerMask) => onChange({ ...value, layerMask })}
          />
          <Choice
            label="Blend mode"
            value={value.mode ?? 'override'}
            required
            options={list(['override', 'additive'])}
            onChange={(mode) =>
              onChange({ ...value, mode: mode === 'override' ? undefined : 'additive' })
            }
          />
          <NumberField
            label="Weight"
            value={value.weight ?? 1}
            min={0}
            max={1}
            onChange={(weight) => onChange({ ...value, weight: weight === 1 ? undefined : weight })}
          />
        </>
      )}
    </div>
  );
}
