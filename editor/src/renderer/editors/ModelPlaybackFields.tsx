import { useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { isValidEntityId } from '../../shared/project-schema/authoring-common';
import type { SceneStepData } from '../../shared/project-schema/authoring-scenes';
import {
  modelAuthoritativeGazeSchema,
  modelIkCommandIntentSchema,
} from '../../shared/project-schema/authoring-spatial';
import { defaultIk, IkChainFields, TargetFields } from './stages/HumanoidModelFields';
import { useVrmaClips, vrmaClipOptionKey } from './assets/useVrmaClips';

type Step = Extract<SceneStepData, { type: 'model-playback' }>;
export type ModelPlaybackFieldsValue = Pick<
  Step,
  | 'owner'
  | 'target'
  | 'action'
  | 'clip'
  | 'clipAsset'
  | 'loopMode'
  | 'clock'
  | 'rate'
  | 'paused'
  | 'replace'
  | 'seconds'
  | 'node'
  | 'transform'
  | 'additive'
  | 'layer'
  | 'mode'
  | 'weight'
  | 'mask'
  | 'morphTarget'
  | 'morphWeight'
  | 'fadeMs'
  | 'visible'
  | 'gaze'
  | 'ik'
  | 'expression'
  | 'expressionWeight'
>;

const control = 'block w-full rounded border bg-background px-2 py-1 text-xs';
const actions = [
  'play',
  'pause',
  'resume',
  'seek',
  'stop',
  'override-node',
  'clear-node-override',
  'set-layer',
  'set-morph-weight',
  'clear-morph-weight',
  'set-node-visibility',
  'clear-node-visibility',
  'set-gaze',
  'clear-gaze',
  'set-ik',
  'clear-ik',
  'set-expression',
] as const;
const humanoidActions = new Set<Step['action']>([
  'set-gaze',
  'clear-gaze',
  'set-ik',
  'clear-ik',
  'set-expression',
]);
const clipActions = new Set<Step['action']>(['play', 'pause', 'resume', 'seek', 'stop']);

type CommandIk = NonNullable<Step['ik']>[number];
type DraftIk = ReturnType<typeof defaultIk>;
function ikDraftFromCommand(chain: CommandIk): DraftIk {
  const binding = chain.binding;
  return {
    ...chain,
    binding:
      'limb' in binding
        ? binding
        : { start: String(binding.start), mid: String(binding.mid), end: String(binding.end) },
  };
}
function ikCommandFromDraft(chain: DraftIk): CommandIk {
  const binding = chain.binding;
  return {
    ...chain,
    binding:
      'limb' in binding
        ? binding
        : {
            start: binding.start === '' ? NaN : Number(binding.start),
            mid: binding.mid === '' ? NaN : Number(binding.mid),
            end: binding.end === '' ? NaN : Number(binding.end),
          },
  };
}

function clean(value: ModelPlaybackFieldsValue): ModelPlaybackFieldsValue {
  const {
    owner,
    target,
    action,
    clip,
    clipAsset,
    node,
    transform,
    additive,
    seconds,
    loopMode,
    clock,
    rate,
    paused,
    replace,
    layer,
    mode,
    weight,
    mask,
    morphTarget,
    morphWeight,
    fadeMs,
    visible,
    gaze,
    ik,
    expression,
    expressionWeight,
  } = value;
  const result: ModelPlaybackFieldsValue = { owner, target, action };
  if (humanoidActions.has(action)) {
    if (action === 'set-gaze') {
      result.gaze = modelAuthoritativeGazeSchema.parse(gaze ?? { kind: 'none' });
    } else if (action === 'set-ik') {
      const chains = modelIkCommandIntentSchema.array().min(1).max(4).parse(ik);
      if (
        new Set(chains.map((chain) => JSON.stringify(chain.binding))).size !== chains.length ||
        chains.some(
          (chain) =>
            ('start' in chain.binding && new Set(Object.values(chain.binding)).size !== 3) ||
            (chain.poleVector && Math.abs(Math.hypot(...chain.poleVector) - 1) > 1e-4),
        )
      )
        throw new Error('IK bindings must be distinct and pole vectors must have unit length.');
      result.ik = chains;
    } else if (action === 'set-expression') {
      if (!expression?.trim()) throw new Error('Enter a VRM expression name.');
      const weight = expressionWeight ?? 0;
      if (!Number.isFinite(weight) || weight < 0 || weight > 1)
        throw new Error('Expression weight must be in [0, 1].');
      result.expression = expression;
      result.expressionWeight = weight;
    }
    return result;
  }
  if (
    action === 'set-layer' ||
    action === 'play' ||
    action === 'pause' ||
    action === 'resume' ||
    action === 'seek' ||
    action === 'stop'
  ) {
    if (layer !== undefined && (!Number.isInteger(layer) || layer < 0 || layer > 7))
      throw new Error('Layer must be an integer from 0 to 7.');
    if (layer !== undefined || action === 'set-layer') result.layer = layer ?? 0;
  }
  if (action === 'set-layer' || action === 'play') {
    if (weight !== undefined && (!Number.isFinite(weight) || weight < 0 || weight > 1))
      throw new Error('Layer weight must be in [0, 1].');
    if (mask && (mask.length > 512 || mask.some((name) => !name.trim())))
      throw new Error('Enter at most 512 Model Node selectors.');
    Object.assign(result, { mode, weight, mask });
  }
  if (action === 'set-layer') return result;
  if (action === 'set-morph-weight' || action === 'clear-morph-weight') {
    if (!morphTarget?.trim()) throw new Error('Select a morph binding or name.');
    result.morphTarget = morphTarget;
    if (action === 'set-morph-weight') {
      const weight = morphWeight ?? 0;
      if (!Number.isFinite(weight) || weight < -4 || weight > 4)
        throw new Error('Morph weight must be in [-4, 4].');
      result.morphWeight = weight;
    }
    return result;
  }
  if (
    action === 'override-node' ||
    action === 'clear-node-override' ||
    action === 'set-node-visibility' ||
    action === 'clear-node-visibility'
  ) {
    if (node === undefined || node === '') throw new Error('Select a Model Node binding or name.');
    result.node = node;
    if (action === 'set-node-visibility') result.visible = visible ?? true;
    if (action === 'override-node') {
      if (!transform || !Object.keys(transform).length)
        throw new Error('Set a local transform channel.');
      if (
        Object.values(transform).some((channel) => channel.some((value) => !Number.isFinite(value)))
      )
        throw new Error('Transform channels must be finite.');
      if (transform.scale?.some((value) => !value)) throw new Error('Scale must be nonzero.');
      result.transform = transform;
      result.additive = additive ?? false;
    }
  } else {
    if (action !== 'stop' && (clip === undefined || clip === ''))
      throw new Error('Select a Model Clip binding or name.');
    if (clip !== undefined && clip !== '') result.clip = clip;
    if (result.clip !== undefined && clipAsset) result.clipAsset = clipAsset;
    if (action === 'play') {
      if (rate !== undefined && (!Number.isFinite(rate) || rate <= 0 || rate > 64))
        throw new Error('Playback rate must be in (0, 64].');
      Object.assign(result, { loopMode, clock, rate, paused, replace });
      if (fadeMs !== undefined && (!Number.isInteger(fadeMs) || fadeMs < 0 || fadeMs > 10000))
        throw new Error('Fade duration must be an integer from 0 to 10000 ms.');
      if (fadeMs) result.fadeMs = fadeMs;
    } else if (action === 'seek') {
      if (seconds !== undefined && !Number.isFinite(seconds))
        throw new Error('Enter a finite seek time.');
      result.seconds = seconds ?? 0;
    }
  }
  return result;
}

// Preserve enclosing Event/Cue identity and scheduling while clearing every
// action-specific field that no longer belongs to the selected command.
export function replaceModelPlayback<T extends ModelPlaybackFieldsValue>(
  current: T,
  next: ModelPlaybackFieldsValue,
): T {
  const {
    owner: _owner,
    target: _target,
    action: _action,
    clip: _clip,
    clipAsset: _clipAsset,
    loopMode: _loop,
    clock: _clock,
    rate: _rate,
    paused: _paused,
    replace: _replace,
    seconds: _seconds,
    node: _node,
    transform: _transform,
    additive: _additive,
    layer: _layer,
    mode: _mode,
    weight: _weight,
    mask: _mask,
    morphTarget: _morphTarget,
    morphWeight: _morphWeight,
    fadeMs: _fadeMs,
    visible: _visible,
    gaze: _gaze,
    ik: _ik,
    expression: _expression,
    expressionWeight: _expressionWeight,
    ...rest
  } = current;
  return { ...rest, ...clean(next) } as T;
}

export function ModelPlaybackFields({
  value,
  onCommit,
}: {
  value: ModelPlaybackFieldsValue;
  onCommit: (value: ModelPlaybackFieldsValue) => void;
}) {
  // Reset on an acknowledged Undo/Redo or an externally edited command.
  return (
    <PlaybackDraft
      key={(value as { id?: string }).id ?? 'playback'}
      value={value}
      onCommit={onCommit}
    />
  );
}

function PlaybackDraft({
  value,
  onCommit,
}: {
  value: ModelPlaybackFieldsValue;
  onCommit: (value: ModelPlaybackFieldsValue) => void;
}) {
  const { t } = useTranslation('workspace');
  const [draft, setDraft] = useState<ModelPlaybackFieldsValue>(value);
  const [ikDraft, setIkDraft] = useState<DraftIk[]>(() => value.ik?.map(ikDraftFromCommand) ?? []);
  const [externalRequested, setExternalRequested] = useState(!!value.clipAsset);
  const vrmaClips = useVrmaClips(externalRequested && clipActions.has(draft.action));
  const [address, setAddress] = useState(
    [...value.target.address.compositionInstances, value.target.address.terminal]
      .map((path) => path.join('/'))
      .join(' : '),
  );
  const [error, setError] = useState<string | null>(null);
  const update = (change: Partial<ModelPlaybackFieldsValue>) =>
    setDraft((old) => ({ ...old, ...change }));
  const local =
    draft.action === 'override-node' ||
    draft.action === 'clear-node-override' ||
    draft.action === 'set-node-visibility' ||
    draft.action === 'clear-node-visibility';
  const morph = draft.action === 'set-morph-weight' || draft.action === 'clear-morph-weight';
  const layerCommand = draft.action === 'set-layer';
  const humanoidCommand = humanoidActions.has(draft.action);
  const externalKey =
    draft.clipAsset && typeof draft.clip === 'string'
      ? vrmaClipOptionKey({ assetId: draft.clipAsset.$ref.id, clip: draft.clip })
      : '';
  const acknowledged = JSON.stringify(value);
  const valueRef = useRef(value);
  valueRef.current = value;
  const pending = useRef<string[]>([]);
  const commitRef = useRef(onCommit);
  commitRef.current = onCommit;
  const skip = useRef(true);
  const lastAcknowledged = useRef(acknowledged);
  useEffect(() => {
    if (lastAcknowledged.current === acknowledged) return;
    lastAcknowledged.current = acknowledged;
    const latest = valueRef.current;
    const key = JSON.stringify(clean(latest));
    const index = pending.current.lastIndexOf(key);
    if (index >= 0) {
      pending.current.splice(0, index + 1);
      return;
    }
    pending.current = [];
    skip.current = true;
    setDraft(latest);
    setIkDraft(latest.ik?.map(ikDraftFromCommand) ?? []);
    setExternalRequested(!!latest.clipAsset);
    setAddress(
      [...latest.target.address.compositionInstances, latest.target.address.terminal]
        .map((path) => path.join('/'))
        .join(' : '),
    );
  }, [acknowledged]);
  useEffect(() => {
    if (skip.current) {
      skip.current = false;
      return;
    }
    try {
      const paths = address.split(':').map((path) =>
        path
          .trim()
          .split('/')
          .map((id) => id.trim()),
      );
      if (
        !isValidEntityId(draft.target.slotId) ||
        paths.length > 17 ||
        paths.some((path) => path.length > 128 || path.some((id) => !isValidEntityId(id)))
      )
        throw new Error('Enter a valid mount slot and Stage Node address.');
      const next = clean({
        ...draft,
        ...(draft.action === 'set-ik' ? { ik: ikDraft.map(ikCommandFromDraft) } : {}),
        target: {
          slotId: draft.target.slotId,
          address: { compositionInstances: paths.slice(0, -1), terminal: paths.at(-1)! },
        },
      });
      const key = JSON.stringify(next);
      if (key !== (pending.current.at(-1) ?? JSON.stringify(clean(valueRef.current)))) {
        pending.current.push(key);
        commitRef.current(next);
      }
      setError(null);
    } catch (failure) {
      setError(failure instanceof Error ? failure.message : String(failure));
    }
  }, [draft, ikDraft, address]);
  return (
    <fieldset className="space-y-2 text-xs">
      <legend>Model playback</legend>
      <label>
        Presentation owner
        <select
          className={control}
          value={draft.owner}
          onChange={(e) => update({ owner: e.currentTarget.value as Step['owner'] })}
        >
          {['invocation', 'active-room', 'runtime-session'].map((owner) => (
            <option key={owner}>{owner}</option>
          ))}
        </select>
      </label>
      <label>
        Stage mount slot
        <input
          className={control}
          value={draft.target.slotId}
          onChange={(e) => update({ target: { ...draft.target, slotId: e.currentTarget.value } })}
        />
      </label>
      <label>
        Stage Node address
        <input
          className={control}
          value={address}
          onChange={(e) => setAddress(e.currentTarget.value)}
        />
      </label>
      <p className="text-muted-foreground">
        Separate node IDs with / and Composition boundaries with :.
      </p>
      <label>
        Action
        <select
          className={control}
          value={draft.action}
          onChange={(e) => update({ action: e.currentTarget.value as Step['action'] })}
        >
          {actions.map((action) => (
            <option key={action}>{action}</option>
          ))}
        </select>
      </label>
      {draft.action === 'set-gaze' ? (
        <>
          <TargetFields
            target={draft.gaze ?? { kind: 'none' }}
            onChange={(gaze) => update({ gaze })}
          />
          <label>
            {t('humanoidModel.smoothMs')}
            <input
              className={control}
              type="number"
              min={0}
              max={4294967295}
              step={1}
              value={draft.gaze?.smoothMs ?? 0}
              onChange={(e) =>
                update({
                  gaze: {
                    ...(draft.gaze ?? { kind: 'none' }),
                    smoothMs: e.currentTarget.valueAsNumber,
                  },
                })
              }
            />
          </label>
        </>
      ) : draft.action === 'set-ik' ? (
        <>
          {ikDraft.map((chain, index) => (
            <fieldset key={index} className="space-y-2 rounded border p-2">
              <legend>{t('humanoidModel.chain', { number: index + 1 })}</legend>
              <IkChainFields
                chain={chain}
                nodes={[]}
                humanoid
                numericBindings
                onChange={(next) =>
                  setIkDraft((old) => old.map((item, i) => (i === index ? next : item)))
                }
              />
              <button
                type="button"
                className="rounded border px-2 py-1"
                onClick={() => setIkDraft((old) => old.filter((_, i) => i !== index))}
              >
                {t('humanoidModel.removeChain')}
              </button>
            </fieldset>
          ))}
          <button
            type="button"
            className="rounded border px-2 py-1"
            disabled={ikDraft.length >= 4}
            onClick={() => setIkDraft((old) => [...old, defaultIk(true, old)])}
          >
            {t('humanoidModel.addChain')}
          </button>
        </>
      ) : draft.action === 'set-expression' ? (
        <>
          <label>
            {t('modelInspector.vrmExpressionPresets')}
            <input
              className={control}
              value={draft.expression ?? ''}
              onChange={(e) => update({ expression: e.currentTarget.value })}
            />
          </label>
          <label>
            {t('humanoidModel.weight')}
            <input
              className={control}
              type="number"
              min={0}
              max={1}
              step="any"
              value={draft.expressionWeight ?? 0}
              onChange={(e) => update({ expressionWeight: e.currentTarget.valueAsNumber })}
            />
          </label>
        </>
      ) : humanoidCommand ? null : local ? (
        <label>
          Model Node binding or name
          <input
            className={control}
            value={draft.node ?? ''}
            onChange={(e) => update({ node: e.currentTarget.value })}
          />
        </label>
      ) : morph ? (
        <label>
          Morph binding or name
          <input
            className={control}
            value={draft.morphTarget ?? ''}
            onChange={(e) => update({ morphTarget: e.currentTarget.value })}
          />
        </label>
      ) : !layerCommand ? (
        <>
          <label>
            Model Clip binding or name
            <input
              className={control}
              value={draft.clipAsset ? '' : (draft.clip ?? '')}
              placeholder={draft.action === 'stop' ? 'All clips' : undefined}
              onChange={(e) => update({ clip: e.currentTarget.value, clipAsset: undefined })}
            />
          </label>
          <label>
            {t('modelInspector.externalVrma')}
            <select
              className={control}
              value={externalKey}
              onFocus={() => setExternalRequested(true)}
              onChange={(e) => {
                const option = vrmaClips.find(
                  (item) => vrmaClipOptionKey(item) === e.currentTarget.value,
                );
                if (option)
                  update({
                    clip: option.clip,
                    clipAsset: { $ref: { collection: 'assets', id: option.assetId } },
                  });
                else if (!e.currentTarget.value) update({ clip: undefined, clipAsset: undefined });
              }}
            >
              <option value="">—</option>
              {externalKey &&
                !vrmaClips.some((item) => vrmaClipOptionKey(item) === externalKey) && (
                  <option value={externalKey}>
                    {draft.clipAsset?.$ref.id} · {draft.clip}
                  </option>
                )}
              {vrmaClips.map((item) => (
                <option key={vrmaClipOptionKey(item)} value={vrmaClipOptionKey(item)}>
                  {item.label}
                </option>
              ))}
            </select>
          </label>
        </>
      ) : null}
      {!local && !morph && !humanoidCommand && (
        <label>
          Animation layer
          <select
            className={control}
            value={draft.layer ?? (draft.action === 'stop' && !draft.clip ? '' : '0')}
            onChange={(e) =>
              update({
                layer: e.currentTarget.value === '' ? undefined : Number(e.currentTarget.value),
              })
            }
          >
            {draft.action === 'stop' && !draft.clip && <option value="">All layers</option>}
            {Array.from({ length: 8 }, (_, layer) => (
              <option key={layer} value={layer}>
                {layer}
              </option>
            ))}
          </select>
        </label>
      )}
      {(layerCommand || draft.action === 'play') && (
        <>
          <label>
            Blend mode
            <select
              className={control}
              value={draft.mode ?? ''}
              onChange={(e) =>
                update({
                  mode: e.currentTarget.value ? (e.currentTarget.value as Step['mode']) : undefined,
                })
              }
            >
              <option value="">Keep current</option>
              <option value="override">Override</option>
              <option value="additive">Additive</option>
            </select>
          </label>
          <label>
            Layer weight
            <input
              className={control}
              type="number"
              min={0}
              max={1}
              step="any"
              placeholder="Keep current"
              value={draft.weight ?? ''}
              onChange={(e) =>
                update({
                  weight: e.currentTarget.value === '' ? undefined : e.currentTarget.valueAsNumber,
                })
              }
            />
          </label>
          <label>
            Subtree mask (comma-separated)
            <input
              className={control}
              placeholder="Keep current"
              value={draft.mask?.join(', ') ?? ''}
              onChange={(e) =>
                update({
                  mask: e.currentTarget.value
                    .split(',')
                    .map((s) => s.trim())
                    .filter(Boolean),
                })
              }
            />
          </label>
        </>
      )}
      {draft.action === 'set-morph-weight' && (
        <label>
          Morph weight
          <input
            className={control}
            type="number"
            min={-4}
            max={4}
            step="any"
            value={draft.morphWeight ?? 0}
            onChange={(e) => update({ morphWeight: e.currentTarget.valueAsNumber })}
          />
        </label>
      )}
      {draft.action === 'set-node-visibility' && (
        <label>
          <input
            type="checkbox"
            checked={draft.visible ?? true}
            onChange={(e) => update({ visible: e.currentTarget.checked })}
          />{' '}
          Visible
        </label>
      )}
      {draft.action === 'play' && (
        <>
          <label>
            Crossfade (ms)
            <input
              className={control}
              type="number"
              min={0}
              max={10000}
              step={1}
              value={draft.fadeMs ?? 0}
              onChange={(e) => update({ fadeMs: e.currentTarget.valueAsNumber })}
            />
          </label>
          <label>
            Loop
            <select
              className={control}
              value={draft.loopMode ?? 'once'}
              onChange={(e) => update({ loopMode: e.currentTarget.value as Step['loopMode'] })}
            >
              {['once', 'loop', 'ping-pong'].map((mode) => (
                <option key={mode}>{mode}</option>
              ))}
            </select>
          </label>
          <label>
            Clock
            <select
              className={control}
              value={draft.clock ?? 'gameplay'}
              onChange={(e) => update({ clock: e.currentTarget.value as Step['clock'] })}
            >
              <option>gameplay</option>
              <option>ambient</option>
            </select>
          </label>
          <label>
            Rate
            <input
              className={control}
              type="number"
              step="any"
              value={draft.rate ?? 1}
              onChange={(e) => update({ rate: e.currentTarget.valueAsNumber })}
            />
          </label>
          <label className="block">
            <input
              type="checkbox"
              checked={draft.paused ?? false}
              onChange={(e) => update({ paused: e.currentTarget.checked })}
            />{' '}
            Start paused
          </label>
          <label className="block">
            <input
              type="checkbox"
              checked={draft.replace ?? false}
              onChange={(e) => update({ replace: e.currentTarget.checked })}
            />{' '}
            Replace conflicting clips
          </label>
        </>
      )}
      {draft.action === 'seek' && (
        <label>
          Seek time (seconds)
          <input
            className={control}
            type="number"
            step="any"
            value={draft.seconds ?? 0}
            onChange={(e) => update({ seconds: e.currentTarget.valueAsNumber })}
          />
        </label>
      )}
      {draft.action === 'override-node' && (
        <>
          {(['position', 'rotationDeg', 'scale'] as const).map((channel) => (
            <fieldset key={channel} className="space-y-1">
              <legend>{channel}</legend>
              <label>
                <input
                  type="checkbox"
                  checked={!!draft.transform?.[channel]}
                  onChange={(e) => {
                    const transform = { ...draft.transform };
                    if (e.currentTarget.checked)
                      transform[channel] = channel === 'scale' ? [1, 1, 1] : [0, 0, 0];
                    else delete transform[channel];
                    update({ transform });
                  }}
                />{' '}
                Override
              </label>
              {draft.transform?.[channel] && (
                <div className="flex gap-1">
                  {[0, 1, 2].map((axis) => (
                    <input
                      key={axis}
                      aria-label={channel + ' ' + 'XYZ'[axis]}
                      className="w-0 flex-1 rounded border bg-background"
                      type="number"
                      step="any"
                      value={draft.transform?.[channel]?.[axis] ?? 0}
                      onChange={(e) => {
                        const vector: [number, number, number] = [...draft.transform![channel]!];
                        vector[axis] = e.currentTarget.valueAsNumber;
                        update({ transform: { ...draft.transform, [channel]: vector } });
                      }}
                    />
                  ))}
                </div>
              )}
            </fieldset>
          ))}
          <label>
            <input
              type="checkbox"
              checked={draft.additive ?? false}
              onChange={(e) => update({ additive: e.currentTarget.checked })}
            />{' '}
            Additive
          </label>
        </>
      )}
      {error && (
        <p role="alert" className="text-destructive">
          {error}
        </p>
      )}
    </fieldset>
  );
}
