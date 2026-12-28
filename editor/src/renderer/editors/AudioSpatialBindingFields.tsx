import { SemanticNumberInput } from './scene-dialogue-fields';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import {
  acousticBounds,
  acousticDefaults,
  attenuationModelValues,
  audioBindingMode,
  audioSpatialNodeOwnerValues,
  redundantSilenceDistance,
  type AudioAttenuation,
  type AudioCone,
  type AudioSpatialBinding,
} from '../../shared/project-schema/authoring-audio';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  roomStageAnchorIds,
  roomStageCast,
  roomStageNodeChoices,
  stageNodeChoices,
} from '../../shared/project-schema/authoring-rooms';

type Actor = Extract<AudioSpatialBinding, { kind: 'character-presentation' }>['actor'];
type StageNodeBinding = Extract<AudioSpatialBinding, { kind: 'stage-node' }>;
interface Choice<T> {
  key: string;
  label: string;
  value: T;
}

const roomRef = (id: string) => ({ $ref: { collection: 'rooms' as const, id } });

const ownerLabels = {
  invocation: 'Calling Scene',
  'active-room': 'Active Room',
  'runtime-session': 'Runtime Session',
  room: 'Named Room',
} as const;

/** Keeps a target that is no longer offered visible, so opening the record never changes it. */
function ChoiceSelect<T>({
  label,
  current,
  choices,
  onPick,
}: {
  label: string;
  current: string;
  choices: Choice<T>[];
  onPick: (value: T) => void;
}) {
  return (
    <Label>
      {label}
      <Select
        aria-label={label}
        value={current}
        onValueChange={(key) => {
          const choice = choices.find((candidate) => candidate.key === key);
          if (choice) onPick(choice.value);
        }}
      >
        {choices.some((choice) => choice.key === current) ? null : (
          <SelectItem value={current}>{current} (not found)</SelectItem>
        )}
        {choices.map((choice) => (
          <SelectItem key={choice.key} value={choice.key}>
            {choice.label}
          </SelectItem>
        ))}
      </Select>
    </Label>
  );
}

/** Distance falloff and cone, shared by cue bindings and Audio Sources. */
export function AcousticSettingsFields({
  collection,
  recordId,
  pathParts,
  value,
  disabled = false,
  onChange,
}: {
  collection: 'scenes' | 'dialogues' | 'stages' | 'compositions' | 'rooms';
  recordId: string;
  pathParts: readonly string[];
  value: { attenuation?: AudioAttenuation; cone?: AudioCone };
  disabled?: boolean;
  onChange: (patch: { attenuation?: AudioAttenuation; cone?: AudioCone }) => void;
}) {
  const attenuation: AudioAttenuation = {
    ...acousticDefaults.attenuation,
    ...value.attenuation,
  };
  const cone: AudioCone = { ...acousticDefaults.cone, ...value.cone };
  const setAttenuation = (patch: AudioAttenuation) => {
    const next = { ...value.attenuation, ...patch };
    if (next.silenceDistance === undefined) delete next.silenceDistance;
    onChange({ attenuation: next });
  };
  const setCone = (patch: AudioCone) => {
    onChange({ cone: { ...value.cone, ...patch } });
  };
  const number = (
    label: string,
    record: 'attenuation' | 'cone',
    field: string,
    current: number | undefined,
    [min, max]: readonly [number, number],
    apply: (value: number) => void,
  ) => (
    <Label key={field}>
      {label}
      <SemanticNumberInput
        aria-label={label}
        collection={collection}
        recordId={recordId}
        pathParts={[...pathParts, record, field]}
        min={min}
        max={max}
        disabled={disabled}
        value={current ?? ''}
        onChange={(event) => apply(Number(event.target.value))}
      />
    </Label>
  );

  return (
    <>
      <Label>
        Distance model
        <Select
          aria-label="Distance model"
          value={attenuation.model}
          disabled={disabled}
          onValueChange={(value) => {
            const model = attenuationModelValues.find((item) => item === value);
            if (model && model !== attenuation.model) setAttenuation({ model });
          }}
        >
          <SelectItem value="inverse">Inverse</SelectItem>
          <SelectItem value="linear">Linear</SelectItem>
          <SelectItem value="exponential">Exponential</SelectItem>
        </Select>
      </Label>
      {number(
        'Full volume within (m)',
        'attenuation',
        'minDistance',
        attenuation.minDistance,
        acousticBounds.distance,
        (minDistance) => setAttenuation({ minDistance }),
      )}
      {number(
        'Falloff ends at (m)',
        'attenuation',
        'maxDistance',
        attenuation.maxDistance,
        acousticBounds.distance,
        (maxDistance) => setAttenuation({ maxDistance }),
      )}
      {number(
        'Rolloff',
        'attenuation',
        'rolloff',
        attenuation.rolloff,
        acousticBounds.rolloff,
        (rolloff) => setAttenuation({ rolloff }),
      )}
      {number(
        'Silent beyond (m, 0 for never)',
        'attenuation',
        'silenceDistance',
        attenuation.silenceDistance ?? 0,
        [0, 3.4028234663852886e38],
        (silenceDistance) =>
          setAttenuation({
            silenceDistance: silenceDistance > 0 ? silenceDistance : undefined,
          }),
      )}
      {number(
        'Cone inner angle (full opening, °)',
        'cone',
        'innerDegrees',
        cone.innerDegrees,
        acousticBounds.degrees,
        (innerDegrees) => setCone({ innerDegrees }),
      )}
      {number(
        'Cone outer angle (full opening, °)',
        'cone',
        'outerDegrees',
        cone.outerDegrees,
        acousticBounds.degrees,
        (outerDegrees) => setCone({ outerDegrees }),
      )}
      {number(
        'Volume behind the cone',
        'cone',
        'outerGain',
        cone.outerGain,
        acousticBounds.unit,
        (outerGain) => setCone({ outerGain }),
      )}
      <p className="text-muted-foreground text-xs">
        Distance and cone apply in World Stages. A Canvas Stage ignores them and pans in stereo.
        Cone angles are full opening angles, unlike Spot Lights.
      </p>
      {redundantSilenceDistance(attenuation) ? (
        <p role="status" className="text-xs text-amber-400">
          Linear falloff is already silent at the end of its range, so the silent distance has no
          effect.
        </p>
      ) : null}
    </>
  );
}

export function AudioSpatialBindingFields({
  project,
  collection,
  recordId,
  pathParts,
  binding,
  purpose,
  desired = false,
  sceneActorSlots,
  dialogueSlots,
  onChange,
}: {
  project: AuthoringProject;
  collection: 'scenes' | 'dialogues';
  recordId: string;
  pathParts: readonly string[];
  binding: AudioSpatialBinding | null | undefined;
  purpose: string;
  desired?: boolean;
  sceneActorSlots: readonly string[];
  dialogueSlots?: readonly { id: string; label: string }[];
  onChange: (binding: AudioSpatialBinding | null) => void;
}) {
  const rooms = Object.entries(project.rooms).map(([id, room]) => ({
    id,
    label: room.label || id,
  }));
  const actorSlotChoices: Choice<string>[] = sceneActorSlots.map((slotId) => ({
    key: slotId,
    label: slotId,
    value: slotId,
  }));
  const anchorChoices = rooms.flatMap((room) =>
    roomStageAnchorIds(project, room.id).map((anchorId) => ({
      key: `${room.id}\t${anchorId}`,
      label: `${room.label} · ${anchorId}`,
      value: { room: roomRef(room.id), anchorId },
    })),
  );
  const nodeChoices = (owner: StageNodeBinding['owner'], roomId?: string) => {
    const nodes = [
      ...rooms
        .filter((room) => owner !== 'room' || room.id === roomId)
        .flatMap((room) => roomStageNodeChoices(project, room.id)),
      // A Scene can mount a Stage in a slot of its own, the Session or the Room.
      ...Object.values(project.scenes).flatMap((scene) =>
        scene.data.events.flatMap((event) =>
          event.type === 'mount-stage'
            ? stageNodeChoices(event.slotId, project.stages[event.stage.$ref.id]?.data.nodes ?? [])
            : [],
        ),
      ),
    ];
    return [...new Map(nodes.map((node) => [node.label, node])).values()].map((node) => ({
      key: `${node.slotId}\t${node.terminal.join('/')}`,
      label: node.label,
      value: {
        slotId: node.slotId,
        address: { compositionInstances: [], terminal: node.terminal },
      },
    }));
  };
  const actorKey = (actor: Actor) =>
    actor.kind === 'character'
      ? `character\t${actor.character.$ref.id}`
      : actor.kind === 'room-cast'
        ? `room-cast\t${actor.room.$ref.id}\t${actor.slotId}\t${actor.entryId}`
        : actor.kind === 'dialogue-slot'
          ? `dialogue-slot\t${actor.slotId}`
          : `scoped\t${actor.instanceId}`;
  const actors: { label: string; value: Actor }[] = [
    ...(dialogueSlots ?? []).map((slot) => ({
      label: `Dialogue Stage Slot · ${slot.label}`,
      value: { kind: 'dialogue-slot' as const, slotId: slot.id },
    })),
    ...rooms.flatMap((room) =>
      roomStageCast(project, room.id).map(({ slotId, entryId }) => ({
        label: `${room.label} cast · ${slotId} / ${entryId}`,
        value: { kind: 'room-cast' as const, room: roomRef(room.id), slotId, entryId },
      })),
    ),
    ...Object.entries(project.characters).map(([id, character]) => ({
      label: `Character in Room · ${character.label || id}`,
      value: {
        kind: 'character' as const,
        character: { $ref: { collection: 'characters' as const, id } },
      },
    })),
  ];
  const actorChoices = actors.map((actor) => ({ ...actor, key: actorKey(actor.value) }));
  const anyNode = nodeChoices(undefined)[0]?.value;

  const settings = binding
    ? {
        ...(binding.mode ? { mode: binding.mode } : {}),
        ...(binding.sampling ? { sampling: binding.sampling } : {}),
        ...(binding.attenuation ? { attenuation: binding.attenuation } : {}),
        ...(binding.cone ? { cone: binding.cone } : {}),
      }
    : {};
  const chooseKind = (kind: string | null) => {
    if (kind === '__none__') onChange(null);
    else if (kind === 'scene-actor' && sceneActorSlots[0])
      onChange({ ...settings, kind, slotId: sceneActorSlots[0] });
    else if (kind === 'room-anchor' && anchorChoices[0])
      onChange({ ...settings, kind, ...anchorChoices[0].value });
    else if (kind === 'stage-node' && anyNode) onChange({ ...settings, kind, ...anyNode });
    else if (kind === 'character-presentation' && actorChoices[0])
      onChange({ ...settings, kind, actor: actorChoices[0].value });
  };

  const mode = binding ? audioBindingMode(binding, purpose) : 'pan';
  return (
    <>
      <Label>
        Spatial Binding
        <Select
          aria-label="Spatial Binding"
          value={binding?.kind ?? '__none__'}
          onValueChange={chooseKind}
        >
          <SelectItem value="__none__">Fixed pan only</SelectItem>
          {sceneActorSlots.length > 0 || binding?.kind === 'scene-actor' ? (
            <SelectItem value="scene-actor">Scene Actor</SelectItem>
          ) : null}
          {anchorChoices.length > 0 || binding?.kind === 'room-anchor' ? (
            <SelectItem value="room-anchor">Room Anchor</SelectItem>
          ) : null}
          {anyNode || binding?.kind === 'stage-node' ? (
            <SelectItem value="stage-node">Stage Node</SelectItem>
          ) : null}
          {actorChoices.length > 0 || binding?.kind === 'character-presentation' ? (
            <SelectItem value="character-presentation">Character presentation</SelectItem>
          ) : null}
        </Select>
      </Label>
      {binding?.kind === 'scene-actor' ? (
        <ChoiceSelect
          label="Scene Actor slot"
          current={binding.slotId}
          choices={actorSlotChoices}
          onPick={(slotId) => onChange({ ...binding, slotId })}
        />
      ) : null}
      {binding?.kind === 'room-anchor' ? (
        <ChoiceSelect
          label="Room Anchor"
          current={`${binding.room.$ref.id}\t${binding.anchorId}`}
          choices={anchorChoices}
          onPick={(anchor) => onChange({ ...binding, ...anchor })}
        />
      ) : null}
      {binding?.kind === 'stage-node' ? (
        <>
          <Label>
            Stage owner
            <Select
              aria-label="Stage owner"
              value={binding.owner ?? '__default__'}
              onValueChange={(value) => {
                const { owner: _owner, room: _room, ...target } = binding;
                const owner = audioSpatialNodeOwnerValues.find((item) => item === value);
                if (!owner) onChange(target);
                else if (owner !== 'room') onChange({ ...target, owner });
                else {
                  const named = rooms.find((room) => nodeChoices('room', room.id)[0]);
                  const node = named && nodeChoices('room', named.id)[0];
                  if (node) onChange({ ...target, ...node.value, owner, room: roomRef(named.id) });
                }
              }}
            >
              <SelectItem value="__default__">
                {dialogueSlots ? 'Default (Active Room)' : 'Default (owner of the cue)'}
              </SelectItem>
              {audioSpatialNodeOwnerValues.map((owner) => (
                <SelectItem key={owner} value={owner}>
                  {ownerLabels[owner]}
                </SelectItem>
              ))}
            </Select>
          </Label>
          {binding.owner === 'room' && binding.room ? (
            <ChoiceSelect
              label="Stage Room"
              current={binding.room.$ref.id}
              choices={rooms.map((room) => ({ key: room.id, label: room.label, value: room.id }))}
              onPick={(id) =>
                onChange({
                  ...binding,
                  ...nodeChoices('room', id)[0]?.value,
                  room: roomRef(id),
                })
              }
            />
          ) : null}
          <ChoiceSelect
            label="Stage Node"
            current={`${binding.slotId}\t${binding.address.terminal.join('/')}`}
            choices={nodeChoices(binding.owner, binding.room?.$ref.id)}
            onPick={(node) => onChange({ ...binding, ...node })}
          />
        </>
      ) : null}
      {binding?.kind === 'character-presentation' ? (
        <ChoiceSelect
          label="Presentation"
          current={actorKey(binding.actor)}
          choices={actorChoices}
          onPick={(actor) => onChange({ ...binding, actor })}
        />
      ) : null}
      {binding && !desired ? (
        <Label>
          Position
          <Select
            aria-label="Position"
            value={binding.sampling ?? '__default__'}
            onValueChange={(value) => {
              const { sampling: _sampling, ...target } = binding;
              onChange(
                value === 'snapshot' || value === 'track' ? { ...target, sampling: value } : target,
              );
            }}
          >
            <SelectItem value="__default__">
              {purpose === 'voice'
                ? 'Default (follow the target)'
                : 'Default (stay where it fired)'}
            </SelectItem>
            <SelectItem value="snapshot">Stay where it fired</SelectItem>
            <SelectItem value="track">Follow the target</SelectItem>
          </Select>
        </Label>
      ) : null}
      {binding ? (
        <Label>
          Spatial mode
          <Select
            aria-label="Spatial mode"
            value={binding.mode ?? '__default__'}
            onValueChange={(value) => {
              const { mode: _mode, ...target } = binding;
              const next: AudioSpatialBinding =
                value === 'pan' || value === 'spatial' ? { ...target, mode: value } : target;
              if (audioBindingMode(next, purpose) === 'pan') {
                delete next.attenuation;
                delete next.cone;
              }
              onChange(next);
            }}
          >
            <SelectItem value="__default__">
              {audioBindingMode({}, purpose) === 'spatial'
                ? 'Default (distance and cone)'
                : 'Default (pan only)'}
            </SelectItem>
            <SelectItem value="pan">Pan only</SelectItem>
            <SelectItem value="spatial">Distance and cone</SelectItem>
          </Select>
        </Label>
      ) : null}
      {binding && mode === 'spatial' ? (
        <AcousticSettingsFields
          collection={collection}
          recordId={recordId}
          pathParts={pathParts}
          value={binding}
          onChange={(settings) => onChange({ ...binding, ...settings })}
        />
      ) : null}
    </>
  );
}
