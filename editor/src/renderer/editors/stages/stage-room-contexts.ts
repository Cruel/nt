import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  roomStageSlotId,
  type StageData,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';

export interface SiblingOutput {
  mount: string;
  surface: string;
}

/** One Room slot that mounts a reusable Stage, with the outputs of its sibling slots. */
export interface StageRoomContext {
  room: string;
  label: string;
  slot: string;
  outputs: SiblingOutput[];
}

type SurfaceSource = NonNullable<StageNodeData['visualOutput']>;
type Outputs = StageData['outputs'];
interface Mount {
  slot: string;
  stage: string | null;
  outputs: Outputs;
}

const surfacesOf = (outputs: Outputs) =>
  (outputs ?? []).flatMap(({ target }) => (target.kind === 'surface' ? [target.surface] : []));

const siblingOutputs = (mounts: readonly Mount[], slot: string): SiblingOutput[] =>
  mounts
    .filter((mount) => mount.slot !== slot)
    .flatMap((mount) =>
      surfacesOf(mount.outputs).map((surface) => ({ mount: mount.slot, surface })),
    );

function roomMounts(project: AuthoringProject): { id: string; label: string; mounts: Mount[] }[] {
  return Object.values(project.rooms)
    .map((room) => ({
      id: room.id,
      label: room.label,
      mounts: (room.data.stages ?? []).map((mount) =>
        'inline' in mount
          ? { slot: roomStageSlotId(mount), stage: null, outputs: mount.inline.outputs }
          : {
              slot: mount.slotId,
              stage: mount.stage.$ref.id,
              outputs: project.stages[mount.stage.$ref.id]?.data.outputs,
            },
      ),
    }))
    .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id));
}

export function stageRoomContexts(project: AuthoringProject, stageId: string): StageRoomContext[] {
  return roomMounts(project).flatMap(({ id, label, mounts }) =>
    mounts
      .filter((mount) => mount.stage === stageId)
      .map((mount) => ({
        room: id,
        label,
        slot: mount.slot,
        outputs: siblingOutputs(mounts, mount.slot),
      })),
  );
}

/** Every sibling output a Stage can name in at least one Room or in the Session. */
export function knownSiblingOutputs(
  project: AuthoringProject,
  stageId: string,
  contexts: readonly StageRoomContext[],
): SiblingOutput[] {
  const session = (project.sessionStages ?? []).map((mount) => ({
    slot: mount.slotId,
    stage: mount.stage.$ref.id,
    outputs: project.stages[mount.stage.$ref.id]?.data.outputs,
  }));
  const all = [
    ...contexts.flatMap((context) => context.outputs),
    ...session
      .filter((mount) => mount.stage === stageId)
      .flatMap((mount) => siblingOutputs(session, mount.slot)),
  ];
  return [...new Map(all.map((output) => [`${output.mount}/${output.surface}`, output])).values()];
}

function visitNodes(
  project: AuthoringProject,
  nodes: readonly StageNodeData[],
  visit: (node: StageNodeData) => void,
  active: readonly string[] = [],
) {
  for (const node of nodes) {
    visit(node);
    visitNodes(project, node.children ?? [], visit, active);
    const id = node.composition?.$ref.id;
    if (id && !active.includes(id))
      visitNodes(project, project.compositions[id]?.data.nodes ?? [], visit, [...active, id]);
  }
}

/** Surfaces shown by these nodes or their Compositions that the given outputs do not provide. */
export function missingStageSurfaces(
  project: AuthoringProject,
  nodes: readonly StageNodeData[],
  own: readonly string[],
  siblings: readonly SiblingOutput[],
): SurfaceSource[] {
  const missing = new Map<string, SurfaceSource>();
  visitNodes(project, nodes, (node) => {
    for (const source of [node.visualOutput, node.mesh?.output, node.compositing?.mask?.output]) {
      if (!source) continue;
      const found = source.mount
        ? siblings.some(
            (output) => output.mount === source.mount && output.surface === source.surface,
          )
        : own.includes(source.surface);
      if (!found) missing.set(`${source.mount ?? ''}/${source.surface}`, source);
    }
  });
  return [...missing.values()];
}

/** Rooms whose mounted Stages use a Composition, directly or through another Composition. */
export function compositionRooms(project: AuthoringProject, compositionId: string) {
  const uses = (nodes: readonly StageNodeData[]) => {
    let found = false;
    visitNodes(project, nodes, (node) => {
      found ||= node.composition?.$ref.id === compositionId;
    });
    return found;
  };
  return Object.values(project.rooms)
    .filter((room) =>
      room.data.stages?.some((mount) =>
        uses(
          ('inline' in mount
            ? mount.inline.nodes
            : project.stages[mount.stage.$ref.id]?.data.nodes) ?? [],
        ),
      ),
    )
    .map((room) => ({ id: room.id, label: room.label }))
    .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id));
}
