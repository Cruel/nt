import { useState } from 'react';
import { isValidEntityId } from '../../shared/project-schema/authoring-common';
import type { SceneStepData } from '../../shared/project-schema/authoring-scenes';

type Step = Extract<SceneStepData, { type: 'model-playback' }>;
export type ModelPlaybackFieldsValue = Pick<
  Step,
  | 'owner'
  | 'target'
  | 'action'
  | 'clip'
  | 'loopMode'
  | 'clock'
  | 'rate'
  | 'paused'
  | 'replace'
  | 'seconds'
  | 'node'
  | 'transform'
  | 'additive'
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
] as const;
function clean(value: ModelPlaybackFieldsValue): ModelPlaybackFieldsValue {
  const {
    owner,
    target,
    action,
    clip,
    node,
    transform,
    additive,
    seconds,
    loopMode,
    clock,
    rate,
    paused,
    replace,
  } = value;
  const result: ModelPlaybackFieldsValue = { owner, target, action };
  if (action === 'override-node' || action === 'clear-node-override') {
    if (node === undefined || node === '') throw new Error('Select a Model Node binding or name.');
    result.node = node;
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
    if (action === 'play') {
      if (rate !== undefined && (!Number.isFinite(rate) || rate <= 0 || rate > 64))
        throw new Error('Playback rate must be in (0, 64].');
      Object.assign(result, { loopMode, clock, rate, paused, replace });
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
    loopMode: _loop,
    clock: _clock,
    rate: _rate,
    paused: _paused,
    replace: _replace,
    seconds: _seconds,
    node: _node,
    transform: _transform,
    additive: _additive,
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
  return <PlaybackDraft key={JSON.stringify(value)} value={value} onCommit={onCommit} />;
}

function PlaybackDraft({
  value,
  onCommit,
}: {
  value: ModelPlaybackFieldsValue;
  onCommit: (value: ModelPlaybackFieldsValue) => void;
}) {
  const [draft, setDraft] = useState<ModelPlaybackFieldsValue>(value);
  const [address, setAddress] = useState(
    [...value.target.address.compositionInstances, value.target.address.terminal]
      .map((path) => path.join('/'))
      .join(' : '),
  );
  const [error, setError] = useState<string | null>(null);
  const update = (change: Partial<ModelPlaybackFieldsValue>) =>
    setDraft((old) => ({ ...old, ...change }));
  const local = draft.action === 'override-node' || draft.action === 'clear-node-override';
  const apply = () => {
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
      onCommit(
        clean({
          ...draft,
          target: {
            slotId: draft.target.slotId,
            address: { compositionInstances: paths.slice(0, -1), terminal: paths.at(-1)! },
          },
        }),
      );
      setError(null);
    } catch (failure) {
      setError(failure instanceof Error ? failure.message : String(failure));
    }
  };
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
      {local ? (
        <label>
          Model Node binding or name
          <input
            className={control}
            value={draft.node ?? ''}
            onChange={(e) => update({ node: e.currentTarget.value })}
          />
        </label>
      ) : (
        <label>
          Model Clip binding or name
          <input
            className={control}
            value={draft.clip ?? ''}
            placeholder={draft.action === 'stop' ? 'All clips' : undefined}
            onChange={(e) => update({ clip: e.currentTarget.value })}
          />
        </label>
      )}
      {draft.action === 'play' && (
        <>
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
      <button type="button" className="rounded border px-2 py-1" onClick={apply}>
        Apply Model playback
      </button>
    </fieldset>
  );
}
