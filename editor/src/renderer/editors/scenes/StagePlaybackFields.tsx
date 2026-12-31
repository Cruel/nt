import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { resolveGameplayInstanceRecord } from '../../../shared/project-schema/authoring-archetypes';
import { parseRoomData } from '../../../shared/project-schema/authoring-rooms';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import {
  normalizeInlineStage,
  roomStageSlotId,
  type CompositionData,
  type StageData,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { SemanticNumberInput } from '../scene-dialogue-fields';
import { addressLabel } from '../stages/StageNodeSelector';

type SpatialRecordData = StageData | CompositionData;
type Step = Extract<SceneStepData, { type: 'stage-playback' }>;
const commands: Step['command'][] = [
  { action: 'play' },
  { action: 'pause' },
  { action: 'resume' },
  { action: 'stop' },
  { action: 'restart' },
  { action: 'cancel-waits' },
  { action: 'seek', timeMs: 0 },
  { action: 'seek-frame', frame: 0 },
  { action: 'seek-marker', marker: '' },
  { action: 'set-speed', speed: 1 },
  { action: 'set-loop', loop: true },
  { action: 'set-range', startMs: 0, endMs: 1000 },
];

export const playbackTargets = (
  project: AuthoringProject,
  scene: SceneData,
  owner: Step['owner'],
) =>
  stageNodeTargets(
    project,
    scene,
    owner,
    (node) => node.visual?.kind === 'video' || node.visual?.kind === 'animation',
  );

/** Every accepted Node that a Scene step with this owner can address. */
export function stageNodeTargets(
  project: AuthoringProject,
  scene: SceneData,
  owner: Step['owner'],
  accepts: (
    node: StageNodeData,
    key: string,
    record: SpatialRecordData,
    target: Step['target'],
  ) => boolean,
) {
  const choices = new Map<string, Step['target']>();
  function visit(
    slotId: string,
    record: SpatialRecordData,
    nodes: StageNodeData[] = record.nodes,
    instances: string[][] = [],
    parent: string[] = [],
    ancestors: string[] = [],
  ) {
    for (const node of nodes) {
      const terminal = [...parent, node.id];
      const address = { compositionInstances: instances, terminal };
      const key = slotId + ' / ' + addressLabel(address);
      if (accepts(node, key, record, { slotId, address })) choices.set(key, { slotId, address });
      if (
        node.composition &&
        instances.length < 16 &&
        !ancestors.includes(node.composition.$ref.id)
      ) {
        const nested = project.compositions[node.composition.$ref.id]?.data;
        if (nested)
          visit(
            slotId,
            nested,
            nested.nodes,
            [...instances, terminal],
            [],
            [...ancestors, node.composition.$ref.id],
          );
      } else if (node.children)
        visit(slotId, record, node.children, instances, terminal, ancestors);
    }
  }
  for (const record of Object.values(project.rooms)) {
    if (
      owner === 'runtime-session' ||
      (owner === 'invocation' &&
        (scene.stage.kind === 'blank' ||
          (scene.stage.kind === 'staged-room' && scene.stage.room.$ref.id !== record.id)))
    )
      continue;
    const room = parseRoomData(resolveGameplayInstanceRecord(project, 'room', record)?.data);
    for (const mount of room?.stages ?? []) {
      try {
        const stage =
          'inline' in mount
            ? normalizeInlineStage(mount.inline)
            : project.stages[mount.stage.$ref.id]?.data;
        if (stage) visit(roomStageSlotId(mount), stage);
      } catch {
        /* Room validation reports invalid inline shorthand. */
      }
    }
  }
  if (owner === 'runtime-session')
    for (const mount of project.sessionStages ?? []) {
      const stage = project.stages[mount.stage.$ref.id]?.data;
      if (stage) visit(mount.slotId, stage);
    }
  for (const event of scene.events) {
    if (event.type !== 'mount-stage' || event.owner !== owner) continue;
    const stage = project.stages[event.stage.$ref.id]?.data;
    if (stage) visit(event.slotId, stage);
  }
  return choices;
}

export function StageTargetSelect({
  label,
  choices,
  target,
  onChange,
}: {
  label: string;
  choices: ReadonlyMap<string, Step['target']>;
  target: Step['target'];
  onChange: (target: Step['target']) => void;
}) {
  const selected = target.slotId + ' / ' + addressLabel(target.address);
  return (
    <Label>
      {label}
      <Select
        value={selected}
        onValueChange={(key) => {
          const next = key && choices.get(key);
          if (next) onChange(next);
        }}
      >
        {!choices.has(selected) && (
          <SelectItem value={selected} disabled>
            {selected} (unavailable)
          </SelectItem>
        )}
        {[...choices.keys()].map((key) => (
          <SelectItem key={key} value={key}>
            {key}
          </SelectItem>
        ))}
      </Select>
    </Label>
  );
}

export function StagePlaybackFields({
  project,
  scene,
  sceneId,
  step,
  replace,
}: {
  project: AuthoringProject;
  scene: SceneData;
  sceneId: string;
  step: Step;
  replace: (step: Step) => void;
}) {
  const command = step.command;
  return (
    <>
      <StageTargetSelect
        label="Stage playback target"
        choices={playbackTargets(project, scene, step.owner)}
        target={step.target}
        onChange={(target) => replace({ ...step, target })}
      />
      <Label>
        Playback action
        <Select
          value={command.action}
          onValueChange={(value) => {
            const next = commands.find((c) => c.action === value);
            if (next) replace({ ...step, command: next });
          }}
        >
          {commands.map((c) => (
            <SelectItem key={c.action} value={c.action}>
              {c.action === 'seek'
                ? 'Seek by Time'
                : c.action === 'seek-frame'
                  ? 'Seek by Frame'
                  : c.action === 'seek-marker'
                    ? 'Seek to Marker'
                    : c.action === 'cancel-waits'
                      ? 'Cancel Waits'
                      : c.action
                          .replaceAll('-', ' ')
                          .replace(/\b[a-z]/g, (letter) => letter.toUpperCase())}
            </SelectItem>
          ))}
        </Select>
      </Label>
      {command.action === 'seek-marker' && (
        <Label>
          Marker
          <Input
            value={command.marker}
            placeholder="Marker ID"
            onChange={(event) =>
              replace({ ...step, command: { action: 'seek-marker', marker: event.target.value } })
            }
          />
        </Label>
      )}
      {command.action === 'set-loop' && (
        <Label>
          Loop
          <Switch
            checked={command.loop}
            onCheckedChange={(loop) => replace({ ...step, command: { ...command, loop } })}
          />
        </Label>
      )}
      {Object.entries(command).map(
        ([key, value]) =>
          typeof value === 'number' && (
            <Label key={key}>
              {
                {
                  timeMs: 'Position (ms)',
                  startMs: 'Start (ms)',
                  endMs: 'End (ms)',
                  speed: 'Speed',
                  frame: 'Frame',
                }[key]
              }
              <SemanticNumberInput
                collection="scenes"
                recordId={sceneId}
                pathParts={['events', '@' + step.id, 'command', key]}
                value={value}
                min={0}
                mode={key === 'speed' || key === 'timeMs' ? 'decimal' : 'integer'}
                onChange={(event) =>
                  replace({ ...step, command: { ...command, [key]: Number(event.target.value) } })
                }
              />
            </Label>
          ),
      )}
      <Label>
        Wait
        <Select
          value={step.wait?.kind ?? 'none'}
          onValueChange={(value) => {
            if (value === 'none') {
              const { wait: _removed, ...rest } = step;
              replace(rest);
            } else if (value === 'completion') {
              replace({ ...step, wait: { kind: 'completion', skippable: true } });
            } else if (value === 'loop') {
              replace({ ...step, wait: { kind: 'loop', skippable: true } });
            } else if (value === 'position') {
              replace({ ...step, wait: { kind: 'position', timeMs: 0, skippable: true } });
            } else if (value === 'marker') {
              replace({ ...step, wait: { kind: 'marker', marker: '', skippable: true } });
            }
          }}
        >
          <SelectItem value="none">Do Not Wait</SelectItem>
          <SelectItem value="completion">Wait for Completion</SelectItem>
          <SelectItem value="loop">Wait for Loop</SelectItem>
          <SelectItem value="position">Wait for Position</SelectItem>
          <SelectItem value="marker">Wait for Marker</SelectItem>
        </Select>
      </Label>
      {step.wait?.kind === 'position' && (
        <Label>
          Wait Position (ms)
          <SemanticNumberInput
            collection="scenes"
            recordId={sceneId}
            pathParts={['events', '@' + step.id, 'wait', 'timeMs']}
            value={step.wait.timeMs}
            min={0}
            mode="decimal"
            onChange={(event) =>
              replace({
                ...step,
                wait: { ...step.wait!, kind: 'position', timeMs: Number(event.target.value) },
              })
            }
          />
        </Label>
      )}
      {step.wait?.kind === 'marker' && (
        <Label>
          Wait Marker
          <Input
            value={step.wait.marker}
            placeholder="Marker ID"
            onChange={(event) =>
              replace({
                ...step,
                wait: { ...step.wait!, kind: 'marker', marker: event.target.value },
              })
            }
          />
        </Label>
      )}
      {step.wait && (
        <Label>
          Skippable
          <Switch
            checked={step.wait.skippable}
            onCheckedChange={(skippable) =>
              replace({ ...step, wait: { ...step.wait!, skippable } })
            }
          />
        </Label>
      )}
    </>
  );
}

type VideoStep = Extract<SceneStepData, { type: 'video-playback' }>;
const videoCommands: VideoStep['command'][] = [
  ...commands,
  { action: 'set-volume', volume: 1 },
  { action: 'set-muted', muted: false },
];

export function cinematicPlaybackTargets(
  scene: SceneData,
  beforeEventId?: string,
): Array<{ id: string; label: string; videoAssetId: string }> {
  const limit = beforeEventId
    ? scene.events.findIndex((candidate) => candidate.id === beforeEventId)
    : scene.events.length;
  const end = limit < 0 ? scene.events.length : limit;
  const result: Array<{ id: string; label: string; videoAssetId: string }> = [];
  for (let i = 0; i < end; i += 1) {
    const candidate = scene.events[i]!;
    if (candidate.type === 'play-video' && candidate.enabled) {
      result.push({
        id: candidate.id,
        label: candidate.label || candidate.id,
        videoAssetId: candidate.video.$ref.id,
      });
    }
  }
  return result;
}

export function VideoPlaybackFields({
  scene,
  sceneId,
  step,
  replace,
}: {
  scene: SceneData;
  sceneId: string;
  step: VideoStep;
  replace: (step: VideoStep) => void;
}) {
  const targets = cinematicPlaybackTargets(scene, step.id);
  const hasSelected = targets.some((target) => target.id === step.eventId);
  const command = step.command;
  return (
    <>
      <Label>
        Play Video target
        <Select
          value={step.eventId}
          onValueChange={(eventId) => {
            if (eventId) replace({ ...step, eventId });
          }}
        >
          {!hasSelected && (
            <SelectItem value={step.eventId} disabled>
              {step.eventId} (unavailable)
            </SelectItem>
          )}
          {targets.map((target) => (
            <SelectItem key={target.id} value={target.id}>
              {target.label} ({target.id})
            </SelectItem>
          ))}
        </Select>
      </Label>
      <Label>
        Playback action
        <Select
          value={command.action}
          onValueChange={(value) => {
            const next = videoCommands.find((c) => c.action === value);
            if (next) replace({ ...step, command: next });
          }}
        >
          {videoCommands.map((c) => (
            <SelectItem key={c.action} value={c.action}>
              {c.action === 'seek'
                ? 'Seek by Time'
                : c.action === 'seek-frame'
                  ? 'Seek by Frame'
                  : c.action === 'seek-marker'
                    ? 'Seek to Marker'
                    : c.action === 'cancel-waits'
                      ? 'Cancel Waits'
                      : c.action
                          .replaceAll('-', ' ')
                          .replace(/\b[a-z]/g, (letter) => letter.toUpperCase())}
            </SelectItem>
          ))}
        </Select>
      </Label>
      {command.action === 'seek-marker' && (
        <Label>
          Marker
          <Input
            value={command.marker}
            placeholder="Marker ID"
            onChange={(event) =>
              replace({ ...step, command: { action: 'seek-marker', marker: event.target.value } })
            }
          />
        </Label>
      )}
      {command.action === 'set-loop' && (
        <Label>
          Loop
          <Switch
            checked={command.loop}
            onCheckedChange={(loop) => replace({ ...step, command: { ...command, loop } })}
          />
        </Label>
      )}
      {command.action === 'set-muted' && (
        <Label>
          Muted
          <Switch
            checked={command.muted}
            onCheckedChange={(muted) => replace({ ...step, command: { ...command, muted } })}
          />
        </Label>
      )}
      {Object.entries(command).map(
        ([key, value]) =>
          typeof value === 'number' && (
            <Label key={key}>
              {
                {
                  timeMs: 'Position (ms)',
                  startMs: 'Start (ms)',
                  endMs: 'End (ms)',
                  speed: 'Speed',
                  frame: 'Frame',
                  volume: 'Volume',
                }[key]
              }
              <SemanticNumberInput
                collection="scenes"
                recordId={sceneId}
                pathParts={['events', '@' + step.id, 'command', key]}
                value={value}
                min={0}
                max={key === 'volume' ? 1 : undefined}
                step={key === 'volume' ? 0.05 : undefined}
                mode={
                  key === 'speed' || key === 'timeMs' || key === 'volume' ? 'decimal' : 'integer'
                }
                onChange={(event) =>
                  replace({ ...step, command: { ...command, [key]: Number(event.target.value) } })
                }
              />
            </Label>
          ),
      )}
      <Label>
        Wait
        <Select
          value={step.wait?.kind ?? 'none'}
          onValueChange={(value) => {
            if (value === 'none') {
              const { wait: _removed, ...rest } = step;
              replace(rest);
            } else if (value === 'completion') {
              replace({ ...step, wait: { kind: 'completion', skippable: true } });
            } else if (value === 'loop') {
              replace({ ...step, wait: { kind: 'loop', skippable: true } });
            } else if (value === 'position') {
              replace({ ...step, wait: { kind: 'position', timeMs: 0, skippable: true } });
            } else if (value === 'marker') {
              replace({ ...step, wait: { kind: 'marker', marker: '', skippable: true } });
            }
          }}
        >
          <SelectItem value="none">Do Not Wait</SelectItem>
          <SelectItem value="completion">Wait for Completion</SelectItem>
          <SelectItem value="loop">Wait for Loop</SelectItem>
          <SelectItem value="position">Wait for Position</SelectItem>
          <SelectItem value="marker">Wait for Marker</SelectItem>
        </Select>
      </Label>
      {step.wait?.kind === 'position' && (
        <Label>
          Wait Position (ms)
          <SemanticNumberInput
            collection="scenes"
            recordId={sceneId}
            pathParts={['events', '@' + step.id, 'wait', 'timeMs']}
            value={step.wait.timeMs}
            min={0}
            mode="decimal"
            onChange={(event) =>
              replace({
                ...step,
                wait: { ...step.wait!, kind: 'position', timeMs: Number(event.target.value) },
              })
            }
          />
        </Label>
      )}
      {step.wait?.kind === 'marker' && (
        <Label>
          Wait Marker
          <Input
            value={step.wait.marker}
            placeholder="Marker ID"
            onChange={(event) =>
              replace({
                ...step,
                wait: { ...step.wait!, kind: 'marker', marker: event.target.value },
              })
            }
          />
        </Label>
      )}
      {step.wait && (
        <Label>
          Skippable
          <Switch
            checked={step.wait.skippable}
            onCheckedChange={(skippable) =>
              replace({ ...step, wait: { ...step.wait!, skippable } })
            }
          />
        </Label>
      )}
    </>
  );
}
