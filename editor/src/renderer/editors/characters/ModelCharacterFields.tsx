import { useEffect, useState } from 'react';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import {
  characterAssetRef,
  type Model3dProfileData,
  type CharacterData,
} from '../../../shared/project-schema/authoring-characters';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { ModelAssetInspection } from '../../../shared/model-asset-inspection';
import type { MaterialApplication } from '../../../shared/project-schema/authoring-material-applications';
import { ModelMorphWeightsFields, ModelVisibilityFields } from '../stages/ModelPlaybackFields';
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
export function BlinkTimingFields<T extends Timing>({
  blink,
  onChange,
}: {
  blink: T;
  onChange: (value: T) => void;
}) {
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

export function useModelCharacterInspections(profiles: CharacterData['profiles']) {
  const session = useProjectStore((state) => state.projectSessionId);
  const revision = useCommandStore((state) => state.nativeWorkingRevision);
  const assets = JSON.stringify(
    [...new Set(profiles.flatMap((p) => (p.kind === 'model-3d' ? [p.asset.$ref.id] : [])))].sort(),
  );
  const key = JSON.stringify([session, revision, assets]);
  const [inspection, setInspection] = useState<{
    key: string;
    results: Record<string, ModelAssetInspection>;
  }>({ key: '', results: {} });
  useEffect(() => {
    if (!session || revision === null || assets === '[]') return;
    let active = true;
    void Promise.all(
      (JSON.parse(assets) as string[]).map(async (asset) => {
        try {
          return [
            asset,
            await window.noveltea.nativeProjectInspectModelAsset(session, revision, asset),
          ] as const;
        } catch {
          return null;
        }
      }),
    ).then((results) => {
      if (active)
        setInspection({
          key,
          results: Object.fromEntries(results.flatMap((result) => (result ? [result] : []))),
        });
    });
    return () => {
      active = false;
    };
  }, [session, revision, assets, key]);
  return inspection.key === key ? inspection.results : {};
}

type InspectedProps = {
  project: AuthoringProject;
  profile: Profile;
  inspection?: ModelAssetInspection;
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
        <MaterialApplicationEditor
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
function Automatic({
  profile,
  opts,
  onChange,
}: {
  profile: Profile;
  opts: ReturnType<typeof selectors>;
  onChange: (v: Profile['automaticAnimations']) => void;
}) {
  const { blink, speaking } = profile.automaticAnimations;
  const clips = opts?.clips ?? [];
  const morphs = opts?.morphs ?? [];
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
        options={list(['morph', 'clip', 'vrm']).filter(
          (item) =>
            item.key === 'vrm' || (item.key === 'morph' ? morphs.length > 0 : clips.length > 0),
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
        </>
      )}
      <Choice
        label="Speaking target"
        value={speaking ? ('vrm' in speaking ? 'vrm' : 'clip' in speaking ? 'clip' : 'morph') : ''}
        options={list(['morph', 'clip', 'vrm']).filter(
          (item) =>
            item.key === 'vrm' || (item.key === 'morph' ? morphs.length > 0 : clips.length > 0),
        )}
        onChange={(kind) => {
          if (!kind) setSpeaking(null);
          else if (kind === 'vrm') setSpeaking({ vrm: true, syncMode: speaking?.syncMode });
          else if (kind === 'clip' && clips[0])
            setSpeaking({
              clip: clips[0].key,
              syncMode: speaking?.syncMode,
              voiceThreshold:
                speaking && 'voiceThreshold' in speaking ? speaking.voiceThreshold : undefined,
            });
          else if (kind === 'morph' && morphs[0])
            setSpeaking({
              morphWeights: { [morphs[0].key]: 1 },
              syncMode: speaking?.syncMode,
              voiceThreshold:
                speaking && 'voiceThreshold' in speaking ? speaking.voiceThreshold : undefined,
            });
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
          {!('vrm' in speaking) && (
            <NumberField
              label="Voice threshold"
              value={speaking.voiceThreshold ?? 0.03}
              min={0.005}
              max={0.5}
              onChange={(voiceThreshold) => setSpeaking({ ...speaking, voiceThreshold })}
            />
          )}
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
          ) : (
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
          )}
        </>
      )}
    </fieldset>
  );
}
export function ModelCharacterProfileFields({
  project,
  profile,
  inspection,
  onChange,
}: InspectedProps & { onChange: (patch: Partial<Profile>) => void }) {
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
    .filter(([, record]) => record.data.kind === 'model')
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
        nodes={opts?.writable ?? []}
        onChange={(layerMasks) => onChange({ layerMasks })}
      />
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
            <Choice
              label="Pose clip"
              value={pose.clip}
              options={opts?.clips ?? []}
              onChange={(clip) => setPose(pose.id, { clip: clip || undefined })}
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
        opts={opts}
        onChange={(automaticAnimations) => onChange({ automaticAnimations })}
      />
    </div>
  );
}
export function ModelExpressionFields({
  project,
  profile,
  inspection,
  value,
  onChange,
}: InspectedProps & { value?: Expression; onChange: (v: Expression) => void }) {
  const opts = selectors({ project, profile, inspection });
  const next = (patch: Partial<Expression>) =>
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
      <Choice
        label="Expression clip"
        value={value?.clip}
        options={opts?.clips ?? []}
        onChange={(clip) =>
          next({ clip: clip || undefined, ...(clip ? {} : { layerMask: undefined }) })
        }
      />
      {value?.clip && (
        <MaskChoice
          profile={profile}
          value={value.layerMask}
          onChange={(layerMask) => next({ layerMask })}
        />
      )}
      <NumberField
        label="Fade (ms)"
        value={value?.fadeMs ?? 0}
        min={0}
        max={10000}
        step={1}
        onChange={(fadeMs) => next({ fadeMs: fadeMs || undefined })}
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
  value,
  onChange,
}: InspectedProps & { value?: Gesture; onChange: (v: Gesture | null) => void }) {
  const opts = selectors({ project, profile, inspection });
  return (
    <div className="space-y-2">
      <Choice
        label="Gesture clip"
        value={value?.clip}
        options={opts?.clips ?? []}
        onChange={(clip) =>
          onChange(clip ? { profileId: profile.id, cues: [], ...value, clip } : null)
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
  value,
  onChange,
}: InspectedProps & { value?: Idle; onChange: (v: Idle | null) => void }) {
  const opts = selectors({ project, profile, inspection });
  return (
    <div className="space-y-2 rounded border p-2 text-xs">
      <div>{profile.label}</div>
      <Choice
        label="Idle clip"
        value={value?.clip}
        options={opts?.clips ?? []}
        onChange={(clip) => onChange(clip ? { profileId: profile.id, ...value, clip } : null)}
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
