import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { resolveGameplayInstanceRecord } from '../../../shared/project-schema/authoring-archetypes';
import { parseRoomData } from '../../../shared/project-schema/authoring-rooms';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import {
  normalizeInlineStage,
  roomStageSlotId,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { SemanticNumberInput } from '../scene-dialogue-fields';
import { addressLabel } from '../stages/StageNodeSelector';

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

export function playbackTargets(project: AuthoringProject, scene: SceneData, owner: Step['owner']) {
  const choices = new Map<string, Step['target']>();
  function visit(
    slotId: string,
    nodes: StageNodeData[],
    instances: string[][] = [],
    parent: string[] = [],
    ancestors: string[] = [],
  ) {
    for (const node of nodes) {
      const terminal = [...parent, node.id];
      const address = { compositionInstances: instances, terminal };
      if (node.visual?.kind === 'video' || node.visual?.kind === 'animation')
        choices.set(slotId + ' / ' + addressLabel(address), { slotId, address });
      if (
        node.composition &&
        instances.length < 16 &&
        !ancestors.includes(node.composition.$ref.id)
      ) {
        const children = project.compositions[node.composition.$ref.id]?.data.nodes;
        if (children)
          visit(
            slotId,
            children,
            [...instances, terminal],
            [],
            [...ancestors, node.composition.$ref.id],
          );
      } else if (node.children) visit(slotId, node.children, instances, terminal, ancestors);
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
        if (stage) visit(roomStageSlotId(mount), stage.nodes);
      } catch {
        /* Room validation reports invalid inline shorthand. */
      }
    }
  }
  if (owner === 'runtime-session')
    for (const mount of project.sessionStages ?? []) {
      const stage = project.stages[mount.stage.$ref.id]?.data;
      if (stage) visit(mount.slotId, stage.nodes);
    }
  for (const event of scene.events) {
    if (event.type !== 'mount-stage' || event.owner !== owner) continue;
    const stage = project.stages[event.stage.$ref.id]?.data;
    if (stage) visit(event.slotId, stage.nodes);
  }
  return choices;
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
  const choices = playbackTargets(project, scene, step.owner);
  const selected = step.target.slotId + ' / ' + addressLabel(step.target.address);
  const command = step.command;
  return (
    <>
      <Label>
        Stage playback target
        <Select
          value={selected}
          onValueChange={(key) => {
            const target = key && choices.get(key);
            if (target) replace({ ...step, target });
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
