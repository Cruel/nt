import {
  attachmentViolations,
  billboardViolation,
} from '../../../shared/project-schema/stage-node-attachments';
export {
  attachmentAutoPairRequirements,
  availableStageNodeAttachments,
  inferStageNodeEditorContext,
} from '../../../shared/project-schema/stage-node-attachments';
import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import { nativeFieldJsonPatches } from '@/commands/native-field-json-patches';
import { useCommandStore } from '@/commands/command-store';
import type { CanvasDropRecord } from '../../../shared/preview-protocol';
import { useProjectStore } from '@/project/project-store';
import { buildJsonPointer } from '@/project/json-pointer';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import {
  normalizeInlineStage,
  type InlineStageData,
  type StageData,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import type { CompositionValue } from './CompositionInputControl';

export function uniqueSpatialId(base: string, ids: readonly string[]): string {
  if (!ids.includes(base)) return base;
  let suffix = 2;
  while (ids.includes(`${base}-${suffix}`)) suffix++;
  return `${base}-${suffix}`;
}

/** The native preview supplies the Stage-space point. Never recompute the
 * camera transform or infer coordinates from a DOM rectangle here. */
export async function commitCanvasDrop(
  stageId: string,
  record: CanvasDropRecord,
  point: readonly [number, number],
  previewProjectRevision: number,
) {
  const initial = useProjectStore.getState();
  const workingRevision = useCommandStore.getState().nativeWorkingRevision;
  if (
    workingRevision === null ||
    initial.projectRevision !== previewProjectRevision ||
    initial.projectInstanceId !== record.projectInstanceId ||
    !point.every(Number.isFinite)
  )
    throw new Error('Canvas drop preview was superseded.');
  let nodeId = '';
  const result = await projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const project = latest.admittedProject;
    const owner = spatialEditOwner(project, 'stages', stageId);
    const stage = owner?.record;
    if (
      !project ||
      !owner ||
      stage?.data.kind !== 'stage' ||
      stage.data.space !== 'canvas-2d' ||
      latest.projectInstanceId !== initial.projectInstanceId ||
      latest.projectRevision !== previewProjectRevision ||
      useCommandStore.getState().nativeWorkingRevision !== workingRevision
    )
      throw new Error('Canvas drop preview was superseded.');
    nodeId = uniqueSpatialId(
      record.id,
      stage.data.nodes.map((node) => node.id),
    );
    const node: StageNodeData = { id: nodeId, transform: { position: [point[0], point[1], 0] } };
    let dimensions: { width: number; height: number } | undefined;
    if (record.collection === 'assets') {
      const asset = project.assets[record.id]?.data;
      if (asset?.kind !== 'image' || !asset.imageMetadata)
        throw new Error('Only Image Assets can be dropped onto a Canvas Stage.');
      dimensions = asset.imageMetadata;
      node.visual = { kind: 'image', image: { $ref: { collection: 'assets', id: record.id } } };
    } else if (record.collection === 'animations') {
      const animation = project.animations[record.id]?.data;
      if (!animation) throw new Error('Animation no longer exists.');
      dimensions = animation.canvas;
      node.visual = {
        kind: 'animation',
        animation: { $ref: { collection: 'animations', id: record.id } },
        motionId: null,
        playback: null,
      };
    } else if (record.collection === 'compositions') {
      if (!project.compositions[record.id]) throw new Error('Composition no longer exists.');
      node.composition = { $ref: { collection: 'compositions', id: record.id } };
    } else {
      throw new Error(
        'Only Image Assets, Animations, and Compositions can be dropped onto a Canvas Stage.',
      );
    }
    if (dimensions) {
      // Match the Stage node creation tool: a 256-unit longest side, centered
      // on the drop point, preserving the source aspect ratio.
      const scale = 256 / Math.max(dimensions.width, dimensions.height);
      const width = dimensions.width * scale,
        height = dimensions.height * scale;
      node.bounds = { x: -width / 2, y: -height / 2, width, height };
    }
    return defaultProjectFieldCommand(
      {
        path: buildJsonPointer([...owner.dataPath, 'nodes']),
        saveUnitId: owner.saveUnitId,
        label: 'Place Canvas record',
      },
      toJsonValue([...stage.data.nodes, node]),
    );
  });
  return { result, nodeId };
}

export function spatialChildren(
  nodes: StageNodeData[],
  path: readonly string[],
): StageNodeData[] | undefined {
  if (!path.length) return nodes;
  const node = nodes.find((candidate) => candidate.id === path[0]);
  return node ? spatialChildren(node.children ?? [], path.slice(1)) : undefined;
}

/** Only authored children are traversed, never expanded Composition occurrences. */
export function editSpatialChildren(
  nodes: StageNodeData[],
  parent: readonly string[],
  edit: (children: StageNodeData[]) => StageNodeData[],
): StageNodeData[] {
  if (!parent.length) return edit(nodes);
  if (!nodes.some((node) => node.id === parent[0]))
    throw new Error('Parent node no longer exists.');
  return nodes.map((node) =>
    node.id === parent[0]
      ? { ...node, children: editSpatialChildren(node.children ?? [], parent.slice(1), edit) }
      : node,
  );
}

export function isOutputCameraAncestor(stage: StageData, path: readonly string[]): boolean {
  if (stage.outputs === undefined) {
    return path.length === 1 && stage.nodes.some((node) => node.id === path[0] && node.camera);
  }
  return stage.outputs.some(({ camera }) => {
    const rootPath = camera.compositionInstances[0] ?? camera.terminal;
    return path.length <= rootPath.length && path.every((id, index) => rootPath[index] === id);
  });
}

// A queued structural action can follow a transform acknowledgment without
// overwriting it. Any other tree edit remains a conflict.
function structuralBaseline(nodes: StageNodeData[]): unknown {
  return nodes.map(({ transform: _transform, children, ...node }) => ({
    ...node,
    ...(children ? { children: structuralBaseline(children) } : {}),
  }));
}

/** Capture topology and Project identity at the event boundary. Apply the
 * structural operation to the latest acknowledged tree, preserving transforms. */
export function commitSpatialNodes(
  collection: 'stages' | 'compositions',
  id: string,
  before: StageNodeData[],
  edit: (nodes: StageNodeData[]) => StageNodeData[],
  label: string,
) {
  const initial = useProjectStore.getState();
  const initialRecord = spatialEditOwner(initial.admittedProject, collection, id)?.record;
  const baseline = toJsonValue(structuralBaseline(before));
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, collection, id);
    const record = owner?.record;
    if (
      latest.projectInstanceId !== initial.projectInstanceId ||
      !owner ||
      !record ||
      !initialRecord ||
      !jsonValuesEqual(toJsonValue(structuralBaseline(record.data.nodes)), baseline) ||
      (record.data.kind === 'stage' &&
        initialRecord.data.kind === 'stage' &&
        !jsonValuesEqual(toJsonValue(record.data.outputs), toJsonValue(initialRecord.data.outputs)))
    )
      throw new Error('Spatial record changed before this edit was applied.');
    return defaultProjectFieldCommand(
      {
        path: buildJsonPointer([...owner.dataPath, 'nodes']),
        saveUnitId: owner.saveUnitId,
        label,
      },
      toJsonValue(edit(record.data.nodes)),
    );
  });
}

/** A Controller edit owns exactly the attachment; unchanged siblings and
 * normalized shorthand references are not written back to sparse YAML. */
export function commitSpatialController(
  collection: 'stages' | 'compositions',
  id: string,
  nodePath: readonly string[],
  before: StageNodeData['controller'],
  after: StageNodeData['controller'],
  label: string,
) {
  return commitSpatialNodeField(collection, id, nodePath, 'controller', before, after, label);
}

export function commitSpatialReactiveDrivers(
  collection: 'stages' | 'compositions',
  id: string,
  nodePath: readonly string[],
  before: StageNodeData['reactiveDrivers'],
  after: StageNodeData['reactiveDrivers'],
  label: string,
) {
  return commitSpatialNodeField(collection, id, nodePath, 'reactiveDrivers', before, after, label);
}

export function commitSpatialNodeField<
  K extends
    | 'controller'
    | 'reactiveDrivers'
    | 'model'
    | 'mesh'
    | 'light'
    | 'inputRegion'
    | 'inputRegions',
>(
  collection: 'stages' | 'compositions',
  id: string,
  nodePath: readonly string[],
  field: K,
  before: StageNodeData[K],
  after: StageNodeData[K],
  label: string,
  pairedTransform?: {
    before: StageNodeData['transform'];
    after: NonNullable<StageNodeData['transform']>;
  },
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, collection, id);
    if (latest.projectInstanceId !== projectId || !owner || !nodePath.length)
      throw new Error('Spatial record owner no longer exists.');
    let nodes = owner.record.data.nodes;
    const pathParts = [...owner.dataPath, 'nodes'];
    let node: StageNodeData | undefined;
    for (const [depth, nodeId] of nodePath.entries()) {
      const index = nodes.findIndex((item) => item.id === nodeId);
      if (index < 0) throw new Error('Spatial node no longer exists.');
      node = nodes[index]!;
      pathParts.push(String(index));
      if (depth + 1 < nodePath.length) pathParts.push('children');
      nodes = node.children ?? [];
    }
    if (!node || !jsonValuesEqual(toJsonValue(node[field]), toJsonValue(before)))
      throw new Error('Spatial node field changed before the edit was applied.');
    if (after !== undefined) {
      const space = owner.record.data.kind === 'stage' ? owner.record.data.space : undefined;
      const candidate = { ...node, [field]: after };
      if (billboardViolation(space, candidate)) throw new Error('Billboard requires World3D.');
      const invalid = attachmentViolations(space, candidate);
      if (invalid.length) throw new Error('Invalid Stage Node attachment: ' + invalid.join(', '));
    }
    const path = buildJsonPointer([...pathParts, field]);
    // Optional authored fields are absent, not JSON null. In particular,
    // removing the last Model slot override must remove its enclosing map.
    const nextValue =
      after === undefined ? undefined : toJsonValue(JSON.parse(JSON.stringify(after)));
    const patches =
      nextValue === undefined
        ? [{ op: 'remove' as const, path }]
        : before === undefined
          ? [{ op: 'add' as const, path, value: nextValue }]
          : nativeFieldJsonPatches(toJsonValue(before), nextValue, path);
    if (pairedTransform) {
      if (
        field !== 'model' ||
        !jsonValuesEqual(toJsonValue(node.transform), toJsonValue(pairedTransform.before))
      )
        throw new Error('Stage transform changed before Model root ownership transfer.');
      const transformPath = buildJsonPointer([...pathParts, 'transform']);
      patches.push({
        op: pairedTransform.before === undefined ? 'add' : 'replace',
        path: transformPath,
        value: toJsonValue(pairedTransform.after),
      });
    }
    return {
      type: 'project.applyPatch',
      label,
      payload: patches,
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
}

export function commitStageToneMapping(
  stageId: string,
  before: StageData['toneMapping'],
  after: NonNullable<StageData['toneMapping']>,
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, 'stages', stageId);
    if (
      latest.projectInstanceId !== projectId ||
      !owner ||
      owner.record.data.kind !== 'stage' ||
      owner.record.data.space !== 'world-3d' ||
      owner.record.data.toneMapping !== before
    )
      throw new Error('Stage tone mapping changed before this edit was applied.');
    return defaultProjectFieldCommand(
      {
        path: buildJsonPointer([...owner.dataPath, 'toneMapping']),
        saveUnitId: owner.saveUnitId,
        label: 'Set Stage tone mapping',
      },
      toJsonValue(after),
    );
  });
}

export function commitStageSpringWind(
  stageId: string,
  before: StageData['springWind'],
  after: StageData['springWind'],
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, 'stages', stageId);
    if (
      latest.projectInstanceId !== projectId ||
      !owner ||
      owner.record.data.kind !== 'stage' ||
      owner.record.data.space !== 'world-3d' ||
      JSON.stringify(owner.record.data.springWind) !== JSON.stringify(before)
    )
      throw new Error('Stage spring wind changed before this edit was applied.');
    const path = buildJsonPointer([...owner.dataPath, 'springWind']);
    if (after === undefined)
      return {
        type: 'project.removeAtPath',
        label: 'Clear Stage spring wind',
        payload: { path },
        originSaveUnitId: owner.saveUnitId,
        persistencePolicy: 'manual-save' as const,
      };
    return defaultProjectFieldCommand(
      { path, saveUnitId: owner.saveUnitId, label: 'Set Stage spring wind' },
      toJsonValue(after),
    );
  });
}

/** Sparse overrides belong to the mount's authored Stage, never its definition. */
export function commitMountedCompositionInput(
  stageId: string,
  path: string[],
  name: string,
  value: CompositionValue | undefined,
) {
  const project = useProjectStore.getState().admittedProject;
  const stage = spatialEditOwner(project, 'stages', stageId)?.record;
  const mount =
    stage &&
    spatialChildren(stage.data.nodes, path.slice(0, -1))?.find((node) => node.id === path.at(-1));
  const compositionId = mount?.composition?.$ref.id;
  const declaration = compositionId && project?.compositions[compositionId]?.data.inputs?.[name];
  if (!stage || !compositionId || !declaration)
    return Promise.reject(new Error('Composition input no longer exists.'));
  return commitSpatialNodes(
    'stages',
    stageId,
    stage.data.nodes,
    (nodes) => {
      const latest =
        useProjectStore.getState().admittedProject?.compositions[compositionId]?.data.inputs?.[
          name
        ];
      if (!latest || !jsonValuesEqual(toJsonValue(latest), toJsonValue(declaration)))
        throw new Error('Composition input changed before this edit was applied.');
      return editSpatialChildren(nodes, path.slice(0, -1), (children) =>
        children.map((node) => {
          if (node.id !== path.at(-1)) return node;
          const inputs = { ...node.inputs };
          if (value === undefined) delete inputs[name];
          else inputs[name] = value;
          const { inputs: _previous, ...rest } = node;
          return Object.keys(inputs).length ? { ...rest, inputs } : rest;
        }),
      );
    },
    value === undefined ? 'Reset Composition input' : 'Set Composition input',
  );
}

/** Expand generated shorthand only on an explicit authoring command. */
export function expandedInlineStage(inline: InlineStageData): InlineStageData {
  const { kind: _kind, continuity: _continuity, ...data } = normalizeInlineStage(inline);
  return { ...data, id: inline.id };
}

export function commitExpandInlineStage(stageId: string, before: InlineStageData) {
  const initial = useProjectStore.getState();
  const baseline = toJsonValue(before);
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, 'stages', stageId);
    if (
      latest.projectInstanceId !== initial.projectInstanceId ||
      !owner?.inlineData ||
      !jsonValuesEqual(toJsonValue(owner.inlineData), baseline)
    )
      throw new Error('Inline Stage changed before expansion.');
    return defaultProjectFieldCommand(
      {
        path: buildJsonPointer(owner.dataPath),
        saveUnitId: owner.saveUnitId,
        label: 'Expand Inline Stage shorthand',
      },
      toJsonValue(expandedInlineStage(owner.inlineData)),
    );
  });
}
