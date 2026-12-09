import { useState } from 'react';
import { ArrowDown, ArrowUp, Trash2 } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { EditorSectionHeading } from '@/components/editor-section-heading';
import { projectEdits } from '@/commands/project-editing';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { parseRoomData, type RoomData } from '../../../shared/project-schema/authoring-rooms';
import { resolveGameplayInstanceRecord } from '../../../shared/project-schema/authoring-archetypes';
import { parseInteractableData } from '../../../shared/project-schema/authoring-interactables';
import {
  normalizeInlineStage,
  roomStageSlotId,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';

type Claim = NonNullable<RoomData['dropSurfaces']>[number];
type Rule = NonNullable<RoomData['reachability']>[number];
type Match = Rule['match'];
type Binding = NonNullable<RoomData['regionBindings']>[number];
type RegionAddress = Omit<Binding, 'target'>;

function visitMountedNodes(
  project: AuthoringProject,
  data: RoomData,
  visit: (address: Claim, node: StageNodeData) => void,
) {
  for (const mount of data.stages ?? []) {
    const slotId = roomStageSlotId(mount);
    const walk = (
      nodes: StageNodeData[],
      parent: string[],
      instances: string[][],
      ancestry: Set<string>,
    ) => {
      for (const node of nodes) {
        const path = [...parent, node.id];
        if (path.length > 128) continue;
        visit({ slotId, node: { compositionInstances: instances, terminal: path } }, node);
        walk(node.children ?? [], path, instances, ancestry);
        const id = node.composition?.$ref.id;
        if (id && !ancestry.has(id) && instances.length < 16) {
          const definition = project.compositions[id];
          if (definition)
            walk(definition.data.nodes, [], [...instances, path], new Set([...ancestry, id]));
        }
      }
    };
    let nodes: StageNodeData[] | undefined;
    try {
      nodes =
        'inline' in mount
          ? normalizeInlineStage(mount.inline).nodes
          : project.stages[mount.stage.$ref.id]?.data.nodes;
    } catch {
      continue;
    }
    walk(nodes ?? [], [], [], new Set());
  }
}

export function mountedDropSurfaces(project: AuthoringProject, data: RoomData): Claim[] {
  const result: Claim[] = [];
  visitMountedNodes(project, data, (address, node) => {
    if (node.dropSurface) result.push(address);
  });
  return result;
}

export function mountedNeutralRegions(project: AuthoringProject, data: RoomData): RegionAddress[] {
  const result: RegionAddress[] = [];
  visitMountedNodes(project, data, (address, node) => {
    if (node.inputRegion && !node.inputRegion.target && !node.inputRegion.signal)
      result.push({ ...address, regionId: node.id });
    for (const region of node.inputRegions ?? [])
      if (!region.target && !region.signal) result.push({ ...address, regionId: region.id });
  });
  return result;
}

const claimLabel = (claim: Claim) =>
  [
    claim.slotId,
    ...claim.node.compositionInstances.map((path) => path.join('/')),
    claim.node.terminal.join('/'),
  ].join(' / ');
const key = (value: unknown) => JSON.stringify(value);
function matchChoices(project: AuthoringProject, roomId: string, data: RoomData) {
  const choices: { label: string; match: Match }[] = [];
  for (const [id, character] of Object.entries(project.characters))
    choices.push({
      label: `Character: ${character.label} (${id})`,
      match: {
        subject: { kind: 'character', character: { $ref: { collection: 'characters', id } } },
      },
    });
  for (const [id, instance] of Object.entries(project.interactableInstances)) {
    choices.push({
      label: `Instance: ${instance.editorLabel ?? id}`,
      match: {
        subject: {
          kind: 'interactable',
          interactable: { $ref: { registry: 'interactableInstances', id } },
        },
      },
    });
    const definition = project.interactables[instance.definition.$ref.id];
    const effective =
      definition && resolveGameplayInstanceRecord(project, 'interactable', definition);
    const features = parseInteractableData(effective?.data)?.features ?? [];
    for (const feature of features)
      choices.push({
        label: `Instance Feature: ${id} / ${feature.label}`,
        match: {
          subject: {
            kind: 'feature',
            feature: {
              ownerKind: 'interactable',
              interactable: { $ref: { registry: 'interactableInstances', id } },
              featureId: feature.id,
            },
          },
        },
      });
  }
  const continuous = (room: RoomData) =>
    new Set(
      (room.stages ?? []).flatMap((mount) =>
        'stage' in mount && project.stages[mount.stage.$ref.id]?.data.continuity === 'continuous'
          ? [mount.stage.$ref.id]
          : [],
      ),
    );
  const shared = continuous(data);
  const groups = new Set(
    (data.stages ?? []).flatMap((mount) =>
      (mount.slotClaims ?? []).flatMap((claim) => (claim.group ? [claim.group] : [])),
    ),
  );
  for (const [id, room] of Object.entries(project.rooms)) {
    const effective = parseRoomData(resolveGameplayInstanceRecord(project, 'room', room)?.data);
    if (!effective) continue;
    for (const feature of effective.features)
      choices.push({
        label: `Room Feature: ${room.label} / ${feature.label}`,
        match: {
          subject: {
            kind: 'feature',
            feature: {
              ownerKind: 'room',
              room: { $ref: { collection: 'rooms', id } },
              featureId: feature.id,
            },
          },
        },
      });
    if (id !== roomId && [...continuous(effective)].some((stage) => shared.has(stage))) {
      choices.push({
        label: `Sibling Room: ${room.label}`,
        match: { room: { $ref: { collection: 'rooms', id } } },
      });
      for (const mount of effective.stages ?? []) {
        if ('stage' in mount && shared.has(mount.stage.$ref.id))
          for (const claim of mount.slotClaims ?? []) if (claim.group) groups.add(claim.group);
      }
    }
  }
  for (const group of groups)
    choices.push({ label: `Slot group: ${group}`, match: { slotGroup: group } });
  return choices;
}

export function RoomSpatialPolicies({
  roomId,
  data,
  project,
}: {
  roomId: string;
  data: RoomData;
  project: AuthoringProject;
}) {
  const pending = useCommandStore((state) => state.nativeMutationPending);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [surface, setSurface] = useState('');
  const [match, setMatch] = useState('');
  const [mode, setMode] = useState('full');
  const [verbs, setVerbs] = useState<string[]>([]);
  const [exit, setExit] = useState('');
  const [region, setRegion] = useState('');
  const [target, setTarget] = useState('');
  const claims = data.dropSurfaces ?? [];
  const rules = data.reachability ?? [];
  const bindings = data.regionBindings ?? [];
  const bindingKey = ({ target: _target, ...address }: Binding) => key(address);
  const regions = mountedNeutralRegions(project, data).filter(
    (address) => !bindings.some((binding) => bindingKey(binding) === key(address)),
  );
  const selectedRegion = regions.find((address) => key(address) === region);
  const surfaces = mountedDropSurfaces(project, data).filter(
    (candidate) => !claims.some((claim) => key(claim) === key(candidate)),
  );
  const choices = matchChoices(project, roomId, data);
  const targets: { label: string; target: Binding['target'] }[] = [
    ...data.exits.map((exit) => ({
      label: `Exit: ${exit.id}`,
      target: { kind: 'exit' as const, exitId: exit.id },
    })),
    ...data.features.map((feature) => ({
      label: `Feature: ${feature.label}`,
      target: { kind: 'owner-feature' as const, featureId: feature.id },
    })),
    ...choices.flatMap((choice) =>
      'subject' in choice.match
        ? [
            {
              label: choice.label,
              target: { kind: 'subject' as const, subject: choice.match.subject },
            },
          ]
        : [],
    ),
  ];
  const selectedTarget = targets.find((item) => key(item.target) === target);
  const available = choices.filter(
    (choice) => !rules.some((rule) => key(rule.match) === key(choice.match)),
  );
  const selected = available.find((choice) => key(choice.match) === match);
  const selectedSurface = surfaces.find((claim) => key(claim) === surface);
  const disabled = busy || pending;
  async function commit<K extends 'dropSurfaces' | 'reachability' | 'regionBindings'>(
    field: K,
    next: RoomData[K],
    label: string,
  ) {
    if (disabled) return;
    const instance = useProjectStore.getState().projectInstanceId;
    const before = toJsonValue(data[field]);
    const intent = projectEdits.recordData({
      record: { collection: 'rooms', id: roomId },
      before: data,
      after: { ...data, [field]: next },
      label,
    });
    if (!intent) return;
    setBusy(true);
    setError(null);
    try {
      const result = await projectEdits.execute(() => {
        const state = useProjectStore.getState();
        const currentProject = state.admittedProject;
        const record = currentProject?.rooms[roomId];
        const current =
          record &&
          currentProject &&
          parseRoomData(resolveGameplayInstanceRecord(currentProject, 'room', record)?.data);
        if (
          state.projectInstanceId !== instance ||
          !current ||
          !jsonValuesEqual(toJsonValue(current[field]), before)
        )
          throw new Error('Room spatial policy changed before this edit was applied.');
        return intent();
      });
      if (!result.ok) setError(result.diagnostics[0]?.message ?? 'Room policy edit rejected.');
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : String(reason));
    } finally {
      setBusy(false);
    }
  }
  const move = <T,>(items: T[], index: number, delta: number) => {
    const next = [...items];
    [next[index], next[index + delta]] = [next[index + delta]!, next[index]!];
    return next;
  };
  const addRule = () => {
    if (!selected) return;
    const rule: Rule =
      mode === 'distant'
        ? {
            match: selected.match,
            mode: 'distant',
            verbs: verbs.map((id) => ({ $ref: { collection: 'verbs', id } })),
          }
        : mode === 'approach'
          ? { match: selected.match, mode: 'distant', approachExit: exit }
          : { match: selected.match, mode: mode === 'visual-only' ? 'visual-only' : 'full' };
    void commit('reachability', [...rules, rule], 'Add Reachability rule');
  };
  const selectStyle = 'min-w-0 rounded border bg-background p-1 text-sm';
  return (
    <div className="space-y-4">
      <section className="space-y-2" data-workbench-anchor="room.regionBindings">
        <EditorSectionHeading title="Input Region bindings" />
        <p className="text-xs text-muted-foreground">
          Bind a mounted neutral region to a target in this Room. Shared Stage geometry stays
          unchanged.
        </p>
        {bindings.map((binding, index) => (
          <div key={bindingKey(binding)} className="flex items-center gap-2">
            <span className="min-w-0 flex-1 truncate text-sm">
              {claimLabel(binding)} / {binding.regionId}
            </span>
            <select
              className={selectStyle}
              aria-label={`Input Region binding ${index + 1} target`}
              value={key(binding.target)}
              disabled={disabled}
              onChange={(event) => {
                const next = targets.find((item) => key(item.target) === event.currentTarget.value);
                if (next)
                  void commit(
                    'regionBindings',
                    bindings.map((item, i) =>
                      i === index ? { ...item, target: next.target } : item,
                    ),
                    'Change Input Region target',
                  );
              }}
            >
              {!targets.some((item) => key(item.target) === key(binding.target)) && (
                <option value={key(binding.target)}>{key(binding.target)}</option>
              )}
              {targets.map((item) => (
                <option key={key(item.target)} value={key(item.target)}>
                  {item.label}
                </option>
              ))}
            </select>
            <Button
              variant="ghost"
              size="icon"
              aria-label={`Remove Input Region binding ${index + 1}`}
              disabled={disabled}
              onClick={() =>
                void commit(
                  'regionBindings',
                  bindings.filter((_, i) => i !== index),
                  'Remove Input Region binding',
                )
              }
            >
              <Trash2 />
            </Button>
          </div>
        ))}
        <div className="flex flex-wrap items-center gap-2">
          <select
            className={selectStyle + ' flex-1'}
            aria-label="Input Region to bind"
            value={selectedRegion ? region : ''}
            disabled={disabled}
            onChange={(event) => setRegion(event.currentTarget.value)}
          >
            <option value="">Choose mounted Input Region</option>
            {regions.map((address) => (
              <option key={key(address)} value={key(address)}>
                {claimLabel(address)} / {address.regionId}
              </option>
            ))}
          </select>
          <select
            className={selectStyle + ' flex-1'}
            aria-label="Input Region target"
            value={selectedTarget ? target : ''}
            disabled={disabled}
            onChange={(event) => setTarget(event.currentTarget.value)}
          >
            <option value="">Choose target</option>
            {targets.map((item) => (
              <option key={key(item.target)} value={key(item.target)}>
                {item.label}
              </option>
            ))}
          </select>
          <Button
            size="sm"
            disabled={disabled || !selectedRegion || !selectedTarget}
            onClick={() =>
              selectedRegion &&
              selectedTarget &&
              void commit(
                'regionBindings',
                [...bindings, { ...selectedRegion, target: selectedTarget.target }],
                'Bind Input Region',
              )
            }
          >
            Bind
          </Button>
        </div>
      </section>
      <section className="space-y-2" data-workbench-anchor="room.dropSurfaces">
        <EditorSectionHeading title="Drop Surfaces" />
        <p className="text-xs text-muted-foreground">
          Claims are tried in order. Only mounted nodes with a Drop Surface attachment can be
          claimed.
        </p>
        {claims.map((claim, index) => (
          <div key={key(claim)} className="flex items-center gap-1">
            <span className="min-w-0 flex-1 truncate text-sm" title={claimLabel(claim)}>
              {claimLabel(claim)}
            </span>
            <Button
              variant="ghost"
              size="icon"
              aria-label={`Move Drop Surface ${index + 1} earlier`}
              disabled={disabled || index === 0}
              onClick={() =>
                void commit('dropSurfaces', move(claims, index, -1), 'Reorder Drop Surfaces')
              }
            >
              <ArrowUp />
            </Button>
            <Button
              variant="ghost"
              size="icon"
              aria-label={`Move Drop Surface ${index + 1} later`}
              disabled={disabled || index === claims.length - 1}
              onClick={() =>
                void commit('dropSurfaces', move(claims, index, 1), 'Reorder Drop Surfaces')
              }
            >
              <ArrowDown />
            </Button>
            <Button
              variant="ghost"
              size="icon"
              aria-label={`Remove Drop Surface ${index + 1}`}
              disabled={disabled}
              onClick={() =>
                void commit(
                  'dropSurfaces',
                  claims.filter((_, i) => i !== index),
                  'Remove Drop Surface claim',
                )
              }
            >
              <Trash2 />
            </Button>
          </div>
        ))}
        <div className="flex items-center gap-2">
          <select
            className={selectStyle + ' flex-1'}
            aria-label="Drop Surface to claim"
            value={selectedSurface ? surface : ''}
            onChange={(event) => setSurface(event.currentTarget.value)}
            disabled={disabled}
          >
            <option value="">Choose mounted Drop Surface</option>
            {surfaces.map((claim) => (
              <option key={key(claim)} value={key(claim)}>
                {claimLabel(claim)}
              </option>
            ))}
          </select>
          <Button
            size="sm"
            disabled={disabled || !selectedSurface}
            onClick={() =>
              selectedSurface &&
              void commit('dropSurfaces', [...claims, selectedSurface], 'Claim Drop Surface')
            }
          >
            Claim
          </Button>
        </div>
      </section>
      <section className="space-y-2" data-workbench-anchor="room.reachability">
        <EditorSectionHeading title="Reachability" />
        <p className="text-xs text-muted-foreground">
          Exact subjects take precedence over slot groups and sibling Rooms. Earlier matching groups
          take precedence over later ones.
        </p>
        {rules.map((rule, index) => (
          <div key={key(rule.match)} className="flex items-center gap-1">
            <span className="min-w-0 flex-1 text-sm">
              {choices.find((choice) => key(choice.match) === key(rule.match))?.label ??
                key(rule.match)}{' '}
              —{' '}
              {rule.mode === 'distant'
                ? 'verbs' in rule
                  ? `Distant: ${rule.verbs.map((verb) => verb.$ref.id).join(', ')}`
                  : `Approach: ${rule.approachExit}`
                : rule.mode}
            </span>
            <Button
              variant="ghost"
              size="icon"
              aria-label={`Move Reachability rule ${index + 1} earlier`}
              disabled={disabled || index === 0}
              onClick={() =>
                void commit('reachability', move(rules, index, -1), 'Reorder Reachability rules')
              }
            >
              <ArrowUp />
            </Button>
            <Button
              variant="ghost"
              size="icon"
              aria-label={`Move Reachability rule ${index + 1} later`}
              disabled={disabled || index === rules.length - 1}
              onClick={() =>
                void commit('reachability', move(rules, index, 1), 'Reorder Reachability rules')
              }
            >
              <ArrowDown />
            </Button>
            <Button
              variant="ghost"
              size="icon"
              aria-label={`Remove Reachability rule ${index + 1}`}
              disabled={disabled}
              onClick={() =>
                void commit(
                  'reachability',
                  rules.filter((_, i) => i !== index),
                  'Remove Reachability rule',
                )
              }
            >
              <Trash2 />
            </Button>
          </div>
        ))}
        <div className="flex flex-wrap items-center gap-2">
          <select
            className={selectStyle + ' flex-1'}
            aria-label="Reachability match"
            disabled={disabled}
            value={selected ? match : ''}
            onChange={(event) => setMatch(event.currentTarget.value)}
          >
            <option value="">Choose subject, group or Room</option>
            {available.map((choice) => (
              <option key={key(choice.match)} value={key(choice.match)}>
                {choice.label}
              </option>
            ))}
          </select>
          <select
            className={selectStyle}
            aria-label="Reachability mode"
            disabled={disabled}
            value={mode}
            onChange={(event) => setMode(event.currentTarget.value)}
          >
            <option value="full">Full</option>
            <option value="visual-only">Visual only</option>
            <option value="distant">Distant verbs</option>
            <option value="approach">Approach Exit</option>
          </select>
        </div>
        {mode === 'distant' && (
          <div className="flex flex-wrap gap-2">
            {Object.values(project.verbs).map((verb) => (
              <label key={verb.id} className="flex items-center gap-1 text-sm">
                <input
                  type="checkbox"
                  disabled={disabled}
                  checked={verbs.includes(verb.id)}
                  onChange={(event) => {
                    const checked = event.currentTarget.checked;
                    setVerbs((previous) =>
                      checked ? [...previous, verb.id] : previous.filter((id) => id !== verb.id),
                    );
                  }}
                />
                {verb.label}
              </label>
            ))}
          </div>
        )}
        {mode === 'approach' && (
          <select
            className={selectStyle}
            aria-label="Approach Exit"
            value={exit}
            disabled={disabled}
            onChange={(event) => setExit(event.currentTarget.value)}
          >
            <option value="">Choose Exit</option>
            {data.exits.map((item) => (
              <option key={item.id} value={item.id}>
                {item.label}
              </option>
            ))}
          </select>
        )}
        <Button
          size="sm"
          disabled={
            disabled ||
            !selected ||
            (mode === 'distant' && (!verbs.length || verbs.some((id) => !project.verbs[id]))) ||
            (mode === 'approach' && !data.exits.some((item) => item.id === exit))
          }
          onClick={addRule}
        >
          Add Reachability rule
        </Button>
      </section>
      {error && (
        <p role="alert" className="text-sm text-destructive">
          {error}
        </p>
      )}
    </div>
  );
}
