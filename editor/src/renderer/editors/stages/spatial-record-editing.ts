import { videoDisplaySize, videoVisual, aspectPreservingBounds } from './stage-visual-placement';
import {
  attachmentTargetMissing,
  blurViolation,
  attachmentViolations,
  billboardViolation,
  gridMeshViolation,
  withoutOrphanedGridMesh,
} from '../../../shared/project-schema/stage-node-attachments';
export {
  attachmentAutoPairRequirements,
  availableStageNodeAttachments,
  inferStageNodeEditorContext,
} from '../../../shared/project-schema/stage-node-attachments';
import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import type { CommandExecutionResult, CommandRequest } from '@/commands/command-types';
import { nativeFieldJsonPatches } from '@/commands/native-field-json-patches';
import { useCommandStore } from '@/commands/command-store';
import type { CanvasDropRecord } from '../../../shared/preview-protocol';
import { useProjectStore } from '@/project/project-store';
import { buildJsonPointer } from '@/project/json-pointer';
import { jsonValuesEqual, toJsonValue, type JsonValue } from '@/project/json-value';
import { spatialEditOwner, spatialEditSaveUnit } from '@/project/spatial-edit-owner';
import type { MotionTrackData } from '../../../shared/project-schema/authoring-motion-tracks';
import { emptyMaterialApplication } from '../../../shared/project-schema/authoring-material-applications';
import {
  defaultMaterialData,
  materialRole,
} from '../../../shared/project-schema/authoring-materials';
import {
  materialPresets,
  type MaterialPresetId,
} from '../../../shared/project-schema/authoring-material-presets';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { ShaderRole } from '../../../shared/project-schema/authoring-shaders';
import {
  normalizeInlineStage,
  type InlineStageData,
  type StageData,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import type { MountInputSource } from './MountedInputField';
import { recordable, recordedPose } from './motion-record';
import { removeNodeTracks } from './motion-node-tracks';
import {
  nodeTreePatches,
  pathStartsWith,
  pathsEqual,
  rewriteNodeAddress,
  rewritePathPrefix,
  rewriteSameRecordReferences,
} from './stage-tree-refactoring';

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
  const videoDimensions =
    record.collection === 'assets' &&
    initial.admittedProject?.assets[record.id]?.data.kind === 'video'
      ? await videoDisplaySize(initial.projectSessionId, record.id)
      : undefined;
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
      if (asset?.kind === 'video') {
        dimensions = videoDimensions;
        node.visual = videoVisual(record.id);
      } else if (asset?.kind !== 'image' || !asset.imageMetadata)
        throw new Error('Only Image and Video Assets can be dropped onto a Canvas Stage.');
      else {
        dimensions = asset.imageMetadata;
        node.visual = { kind: 'image', image: { $ref: { collection: 'assets', id: record.id } } };
      }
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
        'Only Image and Video Assets, Animations, and Compositions can be dropped onto a Canvas Stage.',
      );
    }
    if (dimensions || node.visual?.kind === 'video')
      node.bounds = aspectPreservingBounds(
        dimensions,
        'canvas-2d',
        project.settings.display.referenceResolution,
      );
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

export function isActiveViewportCamera(stage: StageData, path: readonly string[]): boolean {
  if (stage.outputs === undefined) {
    const defaultCamera = stage.nodes.find((node) => Boolean(node.camera));
    return Boolean(defaultCamera && path.length === 1 && path[0] === defaultCamera.id);
  }
  const viewportOutput = stage.outputs.find((output) => output.target.kind === 'viewport');
  if (!viewportOutput) return false;
  return (
    viewportOutput.camera.compositionInstances.length === 0 &&
    pathsEqual(viewportOutput.camera.terminal, path)
  );
}

export function commitStageOutputs(
  stageId: string,
  before: StageData['outputs'],
  after: StageData['outputs'],
  label = 'Edit Stage outputs',
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, 'stages', stageId);
    if (
      latest.projectInstanceId !== projectId ||
      !owner ||
      owner.record.data.kind !== 'stage' ||
      !jsonValuesEqual(toJsonValue(owner.record.data.outputs), toJsonValue(before))
    )
      throw new Error('Stage outputs changed before this edit was applied.');
    const path = buildJsonPointer([...owner.dataPath, 'outputs']);
    if (after === undefined) {
      return {
        type: 'project.removeAtPath' as const,
        label,
        payload: { path },
        originSaveUnitId: owner.saveUnitId,
        persistencePolicy: 'manual-save' as const,
      };
    }
    return defaultProjectFieldCommand(
      { path, saveUnitId: owner.saveUnitId, label },
      toJsonValue(after),
    );
  });
}

export function commitSetActiveViewportCamera(
  stageId: string,
  cameraPath: readonly string[],
  label = 'Set active viewport camera',
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, 'stages', stageId);
    if (
      latest.projectInstanceId !== projectId ||
      !owner ||
      owner.record.data.kind !== 'stage' ||
      !cameraPath.length
    )
      throw new Error('Stage record owner no longer exists.');
    const { node } = locateSpatialNodePointer(owner, cameraPath);
    if (!node.camera) throw new Error('Selected node does not have a Camera attachment.');
    const camera = { compositionInstances: [] as string[][], terminal: [...cameraPath] };
    const existing = owner.record.data.outputs ?? [];
    const viewportIndex = existing.findIndex((output) => output.target.kind === 'viewport');
    const nextOutputs =
      viewportIndex >= 0
        ? existing.map((output, index) =>
            index === viewportIndex ? { ...output, camera } : output,
          )
        : [...existing, { camera, target: { kind: 'viewport' as const } }];
    return defaultProjectFieldCommand(
      {
        path: buildJsonPointer([...owner.dataPath, 'outputs']),
        saveUnitId: owner.saveUnitId,
        label,
      },
      toJsonValue(nextOutputs),
    );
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
  const baseline = toJsonValue(
    structuralBaseline(recordedPose(initial.admittedProject, collection, id, before)),
  );
  return projectEdits.execute(
    recordable(collection, id, (project) => {
      const latest = useProjectStore.getState();
      const owner = spatialEditOwner(project, collection, id);
      const record = owner?.record;
      if (
        latest.projectInstanceId !== initial.projectInstanceId ||
        !owner ||
        !record ||
        !initialRecord ||
        !jsonValuesEqual(toJsonValue(structuralBaseline(record.data.nodes)), baseline) ||
        (record.data.kind === 'stage' &&
          initialRecord.data.kind === 'stage' &&
          !jsonValuesEqual(
            toJsonValue(record.data.outputs),
            toJsonValue(initialRecord.data.outputs),
          ))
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
    }),
  );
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
    | 'compositing'
    | 'deformation'
    | 'audioSource'
    | 'simulationSurface'
    | 'particleEmitter'
    | 'inputRegion'
    | 'inputRegions'
    | 'colliders',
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
  return projectEdits.execute(
    recordable(collection, id, (project) => {
      const latest = useProjectStore.getState();
      const owner = spatialEditOwner(project, collection, id);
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
      const space = owner.record.data.kind === 'stage' ? owner.record.data.space : undefined;
      const edited = { ...node, [field]: after };
      const orphanedGridMesh = withoutOrphanedGridMesh(space, edited) !== edited;
      if (after !== undefined) {
        const candidate = withoutOrphanedGridMesh(space, edited);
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
      if (orphanedGridMesh) {
        patches.push({ op: 'remove', path: buildJsonPointer([...pathParts, 'gridMesh']) });
        // Nothing is left to deform, for example after a plane became a box.
        if (node.deformation !== undefined && field !== 'deformation')
          patches.push({ op: 'remove', path: buildJsonPointer([...pathParts, 'deformation']) });
      }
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
    }),
  );
}

export function commitStageToneMapping(
  stageId: string,
  space: StageData['space'],
  before: StageData['toneMapping'],
  after: StageData['toneMapping'],
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, 'stages', stageId);
    if (
      latest.projectInstanceId !== projectId ||
      !owner ||
      owner.record.data.kind !== 'stage' ||
      owner.record.data.space !== space ||
      owner.record.data.toneMapping !== before
    )
      throw new Error('Stage tone mapping changed before this edit was applied.');
    const path = buildJsonPointer([...owner.dataPath, 'toneMapping']);
    if (after === undefined)
      return {
        type: 'project.removeAtPath',
        label: 'Reset Stage tone mapping',
        payload: { path },
        originSaveUnitId: owner.saveUnitId,
        persistencePolicy: 'manual-save' as const,
      };
    return defaultProjectFieldCommand(
      { path, saveUnitId: owner.saveUnitId, label: 'Set Stage tone mapping' },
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

export function commitStageAudioListener(
  stageId: string,
  before: StageData['audioListener'],
  after: StageData['audioListener'],
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, 'stages', stageId);
    if (
      latest.projectInstanceId !== projectId ||
      !owner ||
      owner.record.data.kind !== 'stage' ||
      JSON.stringify(owner.record.data.audioListener) !== JSON.stringify(before)
    )
      throw new Error('Stage Audio Listener changed before this edit was applied.');
    const path = buildJsonPointer([...owner.dataPath, 'audioListener']);
    if (after === undefined)
      return {
        type: 'project.removeAtPath',
        label: 'Clear Stage Audio Listener',
        payload: { path },
        originSaveUnitId: owner.saveUnitId,
        persistencePolicy: 'manual-save' as const,
      };
    return defaultProjectFieldCommand(
      { path, saveUnitId: owner.saveUnitId, label: 'Set Stage Audio Listener' },
      toJsonValue(after),
    );
  });
}

/** Sparse overrides belong to the mount's authored Stage, never its definition. */
export function commitMountedCompositionInput(
  stageId: string,
  path: string[],
  name: string,
  value: MountInputSource | undefined,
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

type NodePatchOp =
  | { op: 'add'; path: string; value: JsonValue }
  | { op: 'replace'; path: string; value: JsonValue }
  | { op: 'remove'; path: string };

export function locateSpatialNodePointer(
  owner: NonNullable<ReturnType<typeof spatialEditOwner>>,
  nodePath: readonly string[],
): { node: StageNodeData; pathParts: string[] } {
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
  if (!node) throw new Error('Spatial node no longer exists.');
  return { node, pathParts };
}

export function commitSpatialNodeAnchor(
  collection: 'stages' | 'compositions',
  id: string,
  nodePath: readonly string[],
  before: StageNodeData['anchor'],
  after: StageNodeData['anchor'],
  label = 'Toggle Stage node anchor',
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, collection, id);
    if (latest.projectInstanceId !== projectId || !owner || !nodePath.length)
      throw new Error('Spatial record owner no longer exists.');
    const { node, pathParts } = locateSpatialNodePointer(owner, nodePath);
    if (node.anchor !== before) throw new Error('Spatial node anchor changed before edit.');
    const pointer = buildJsonPointer([...pathParts, 'anchor']);
    const op: NodePatchOp =
      after === undefined
        ? { op: 'remove', path: pointer }
        : before === undefined
          ? { op: 'add', path: pointer, value: after }
          : { op: 'replace', path: pointer, value: after };
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: [op],
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
}

export function commitSpatialNodeTransform(
  collection: 'stages' | 'compositions',
  id: string,
  nodePath: readonly string[],
  before: StageNodeData['transform'],
  after: StageNodeData['transform'],
  label = 'Edit Stage node transform',
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(
    recordable(collection, id, (project) => {
      const latest = useProjectStore.getState();
      const owner = spatialEditOwner(project, collection, id);
      if (latest.projectInstanceId !== projectId || !owner || !nodePath.length)
        throw new Error('Spatial record owner no longer exists.');
      const { node, pathParts } = locateSpatialNodePointer(owner, nodePath);
      if (!jsonValuesEqual(toJsonValue(node.transform), toJsonValue(before)))
        throw new Error('Stage transform changed before this edit was applied.');
      const space = owner.record.data.kind === 'stage' ? owner.record.data.space : undefined;
      const candidate = after === undefined ? { ...node } : { ...node, transform: after };
      if (after === undefined) delete candidate.transform;
      if (billboardViolation(space, candidate)) throw new Error('Billboard requires World3D.');
      const invalid = attachmentViolations(space, candidate);
      if (invalid.length) throw new Error('Invalid Stage Node attachment: ' + invalid.join(', '));

      const pointer = buildJsonPointer([...pathParts, 'transform']);
      const nextValue =
        after === undefined ? undefined : toJsonValue(JSON.parse(JSON.stringify(after)));
      const patches =
        nextValue === undefined
          ? [{ op: 'remove' as const, path: pointer }]
          : before === undefined
            ? [{ op: 'add' as const, path: pointer, value: nextValue }]
            : nativeFieldJsonPatches(toJsonValue(before), nextValue, pointer);
      return {
        type: 'project.applyPatch' as const,
        label,
        payload: patches,
        originSaveUnitId: owner.saveUnitId,
        persistencePolicy: 'manual-save' as const,
      };
    }),
  );
}

function buildSpatialNodeFieldsPatchCommand(
  owner: NonNullable<ReturnType<typeof spatialEditOwner>>,
  nodePath: readonly string[],
  patch: Partial<StageNodeData>,
  label: string,
): CommandRequest {
  if (
    Object.hasOwn(patch, 'camera') &&
    patch.camera === undefined &&
    owner.record.data.kind === 'stage' &&
    isOutputCameraAncestor(owner.record.data, nodePath)
  ) {
    throw new Error('Camera used by an output cannot be removed.');
  }
  const { node, pathParts } = locateSpatialNodePointer(owner, nodePath);
  const candidate: Record<string, unknown> = { ...node };
  const patches: NodePatchOp[] = [];
  for (const [key, value] of Object.entries(patch)) {
    const current = (node as Record<string, unknown>)[key];
    const pointer = buildJsonPointer([...pathParts, key]);
    if (value === undefined) {
      delete candidate[key];
      if (current !== undefined) {
        patches.push({ op: 'remove', path: pointer });
      }
    } else {
      const serialized = toJsonValue(JSON.parse(JSON.stringify(value)));
      candidate[key] = serialized;
      if (current === undefined) {
        patches.push({ op: 'add', path: pointer, value: serialized });
      } else if (!jsonValuesEqual(toJsonValue(current), serialized)) {
        patches.push(...nativeFieldJsonPatches(toJsonValue(current), serialized, pointer));
      }
    }
  }
  if (
    node.deformation !== undefined &&
    !Object.hasOwn(patch, 'deformation') &&
    attachmentTargetMissing('deformation', candidate)
  ) {
    delete candidate.deformation;
    patches.push({ op: 'remove', path: buildJsonPointer([...pathParts, 'deformation']) });
  }
  // Output effects have no meaning without a drawable or flattened target, so they leave with it.
  // A child clip needs no target and stays.
  if (
    node.compositing !== undefined &&
    !Object.hasOwn(patch, 'compositing') &&
    attachmentTargetMissing('compositing', candidate)
  ) {
    const path = buildJsonPointer([...pathParts, 'compositing']);
    const { clip } = node.compositing;
    if (clip) {
      candidate.compositing = { clip };
      patches.push({ op: 'replace', path, value: { clip } });
    } else {
      delete candidate.compositing;
      patches.push({ op: 'remove', path });
    }
  } else if (!Object.hasOwn(patch, 'compositing') && blurViolation(candidate)) {
    // Artwork keeps its other output effects when its group is no longer flattened.
    const { blurRadius: _blur, ...rest } = node.compositing!;
    candidate.compositing = rest;
    patches.push({
      op: 'remove',
      path: buildJsonPointer([...pathParts, 'compositing', 'blurRadius']),
    });
  }
  if (!patches.length) {
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: [],
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  }
  const space = owner.record.data.kind === 'stage' ? owner.record.data.space : undefined;
  if (billboardViolation(space, candidate)) throw new Error('Billboard requires World3D.');
  const invalid = attachmentViolations(space, candidate);
  if (invalid.length) throw new Error('Invalid Stage Node attachment: ' + invalid.join(', '));
  if (patch.gridMesh === undefined && withoutOrphanedGridMesh(space, candidate) !== candidate) {
    delete candidate.gridMesh;
    patches.push({ op: 'remove', path: buildJsonPointer([...pathParts, 'gridMesh']) });
    // Nothing is left to deform, for example after a plane became a box.
    if (candidate.deformation !== undefined && !Object.hasOwn(patch, 'deformation')) {
      delete candidate.deformation;
      patches.push({ op: 'remove', path: buildJsonPointer([...pathParts, 'deformation']) });
    }
  }
  const gridMesh = gridMeshViolation(space, candidate);
  if (gridMesh) throw new Error(gridMesh);
  return {
    type: 'project.applyPatch' as const,
    label,
    payload: patches,
    originSaveUnitId: owner.saveUnitId,
    persistencePolicy: 'manual-save' as const,
  };
}

/** Atomically patch one or more authored fields on a single Stage Node with
 * attachment-registry validation (supports paired add/remove such as
 * layoutSurface + plane mesh). */
export function commitSpatialNodeFieldsPatch(
  collection: 'stages' | 'compositions',
  id: string,
  nodePath: readonly string[],
  patch: Partial<StageNodeData>,
  label: string,
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(
    recordable(collection, id, (project) => {
      const latest = useProjectStore.getState();
      const owner = spatialEditOwner(project, collection, id);
      if (latest.projectInstanceId !== projectId || !owner || !nodePath.length)
        throw new Error('Spatial record owner no longer exists.');
      return buildSpatialNodeFieldsPatchCommand(owner, nodePath, patch, label);
    }),
  );
}

/** Changes a Node's Ambient Motion Entries and its owner's inline tracks as one undo step.
 * `record` also creates a catalog track in the same step. */
export function commitNodeMotion(
  collection: 'stages' | 'compositions',
  id: string,
  nodePath: readonly string[],
  before: Pick<StageNodeData, 'motion'> & Pick<StageData, 'motionTracks'>,
  after: Pick<StageNodeData, 'motion'> & Pick<StageData, 'motionTracks'>,
  label: string,
  record?: { id: string; data: MotionTrackData },
) {
  const initial = useProjectStore.getState();
  const saveUnitId = spatialEditSaveUnit(collection, id);
  const request = () => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, collection, id);
    if (latest.projectInstanceId !== initial.projectInstanceId || !owner)
      throw new Error('Spatial record owner no longer exists.');
    const { node, pathParts } = locateSpatialNodePointer(owner, nodePath);
    const json = (value: unknown) => toJsonValue(JSON.parse(JSON.stringify(value ?? [])));
    const patches = (
      [
        [[...owner.dataPath, 'motionTracks'], owner.record.data.motionTracks, 'motionTracks'],
        [[...pathParts, 'motion'], node.motion, 'motion'],
      ] as const
    ).flatMap(([path, current, key]): NodePatchOp[] => {
      if (!jsonValuesEqual(json(current), json(before[key])))
        throw new Error('Motion changed before the edit was applied.');
      const pointer = buildJsonPointer([...path]);
      const next = after[key];
      if (!next?.length) return current ? [{ op: 'remove', path: pointer }] : [];
      return current
        ? nativeFieldJsonPatches(json(current), json(next), pointer)
        : [{ op: 'add', path: pointer, value: json(next) }];
    });
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: patches,
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  };
  if (!record) return projectEdits.execute(request);
  return projectEdits.batch(
    { label, originSaveUnitId: saveUnitId, persistencePolicy: 'manual-save' },
    () => [
      {
        type: 'entity.createRecord' as const,
        label,
        payload: {
          collection: 'motion-tracks' as const,
          entityId: record.id,
          label: record.id,
          data: record.data,
        },
        originSaveUnitId: saveUnitId,
        persistencePolicy: 'manual-save' as const,
      },
      request(),
    ],
  );
}

export const SIMULATION_STARTER_PRESETS = [
  'simulation-shallow-water',
  'simulation-trail-fade',
] as const;

export type SimulationStarterPresetId = (typeof SIMULATION_STARTER_PRESETS)[number];

export type GpuAttachmentSpec =
  | { kind: 'simulationSurface'; preset: SimulationStarterPresetId }
  | { kind: 'particleEmitter' };

function firstMaterialIdForRole(project: AuthoringProject, role: ShaderRole): string | undefined {
  return Object.values(project.materials)
    .filter((material) => materialRole(project, material.id) === role)
    .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))[0]?.id;
}

/** Atomically creates any missing starter Material records and attaches a Simulation Surface
 * or Particle Emitter to a Stage Node in one undoable batch. */
export function commitSpatialNodeGpuAttachment(
  collection: 'stages' | 'compositions',
  id: string,
  nodePath: readonly string[],
  spec: GpuAttachmentSpec,
  label: string,
): Promise<CommandExecutionResult> {
  const initial = useProjectStore.getState();
  const initialOwner = spatialEditOwner(initial.admittedProject, collection, id);
  if (!initialOwner || !nodePath.length) {
    return Promise.resolve({
      ok: false,
      projectChanged: false,
      diagnostics: [{ severity: 'error', message: 'Spatial record owner no longer exists.' }],
    });
  }
  return projectEdits.batch(
    {
      label,
      originSaveUnitId: initialOwner.saveUnitId,
      persistencePolicy: 'manual-save',
    },
    () => {
      const latest = useProjectStore.getState();
      const project = latest.admittedProject;
      const owner = spatialEditOwner(project, collection, id);
      if (!project || !owner || latest.projectInstanceId !== initial.projectInstanceId)
        throw new Error('Spatial record owner no longer exists.');
      const existingIds = Object.keys(project.materials);
      const commands: CommandRequest[] = [];
      const ensureMaterial = (role: ShaderRole, preset: MaterialPresetId): string => {
        const existing = firstMaterialIdForRole(project, role);
        if (existing) return existing;
        const entityId = uniqueSpatialId(preset, existingIds);
        existingIds.push(entityId);
        const presetLabel = materialPresets[preset].label;
        commands.push({
          type: 'entity.createRecord' as const,
          label: `Create ${presetLabel} Material`,
          payload: {
            collection: 'materials' as const,
            entityId,
            label: presetLabel,
            data: defaultMaterialData(presetLabel, preset),
          },
          originSaveUnitId: owner.saveUnitId,
          persistencePolicy: 'manual-save' as const,
        });
        return entityId;
      };
      const patch: Partial<StageNodeData> =
        spec.kind === 'simulationSurface'
          ? {
              simulationSurface: {
                material: emptyMaterialApplication(ensureMaterial('simulation', spec.preset)),
                resolution: { width: 256, height: 256 },
              },
            }
          : {
              particleEmitter: {
                processMaterial: emptyMaterialApplication(
                  ensureMaterial('particle-process', 'particle-process-standard'),
                ),
                drawMaterial: emptyMaterialApplication(
                  ensureMaterial('particle-draw', 'particle-draw-standard'),
                ),
              },
            };
      commands.push(buildSpatialNodeFieldsPatchCommand(owner, nodePath, patch, label));
      return commands;
    },
  );
}

export function commitBatchSpatialNodeVisibility(
  collection: 'stages' | 'compositions',
  id: string,
  nodePaths: readonly string[][],
  visible: boolean,
  label = 'Set Stage nodes visibility',
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(
    recordable(collection, id, (project) => {
      const latest = useProjectStore.getState();
      const owner = spatialEditOwner(project, collection, id);
      if (latest.projectInstanceId !== projectId || !owner)
        throw new Error('Spatial record owner no longer exists.');
      const patches: NodePatchOp[] = [];
      for (const nodePath of nodePaths) {
        const { node, pathParts } = locateSpatialNodePointer(owner, nodePath);
        const pointer = buildJsonPointer([...pathParts, 'visible']);
        if (visible) {
          if (node.visible !== undefined) patches.push({ op: 'remove', path: pointer });
        } else if (node.visible !== false) {
          patches.push({
            op: node.visible === undefined ? 'add' : 'replace',
            path: pointer,
            value: false,
          });
        }
      }
      return {
        type: 'project.applyPatch' as const,
        label,
        payload: patches,
        originSaveUnitId: owner.saveUnitId,
        persistencePolicy: 'manual-save' as const,
      };
    }),
  );
}

export function commitBatchSpatialNodeDelete(
  collection: 'stages' | 'compositions',
  id: string,
  nodePaths: readonly string[][],
  label = 'Delete selected Stage nodes',
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, collection, id);
    if (latest.projectInstanceId !== projectId || !owner || !nodePaths.length)
      throw new Error('Spatial record owner no longer exists.');
    if (
      owner.record.data.kind === 'stage' &&
      nodePaths.some((path) => isOutputCameraAncestor(owner.record.data as StageData, path))
    ) {
      throw new Error('Camera used by an output cannot be removed.');
    }
    // Filter out descendants whose ancestor is also in the delete set.
    const topPaths = nodePaths.filter(
      (candidate) =>
        !nodePaths.some(
          (other) =>
            other !== candidate &&
            other.length < candidate.length &&
            pathStartsWith(candidate, other),
        ),
    );
    let nextNodes = owner.record.data.nodes;
    for (const path of topPaths) {
      const parent = path.slice(0, -1);
      const nodeId = path.at(-1)!;
      nextNodes = editSpatialChildren(nextNodes, parent, (siblings) =>
        siblings.filter((node) => node.id !== nodeId),
      );
    }
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: nodeTreePatches(
        owner,
        removeNodeTracks(nextNodes, owner.record.data.motionTracks, topPaths),
      ),
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
}

export async function commitGroupSpatialNodesUnderNewNode(
  collection: 'stages' | 'compositions',
  id: string,
  nodePaths: readonly string[][],
  label = 'Group Stage nodes',
) {
  const projectId = useProjectStore.getState().projectInstanceId;
  let groupPath: string[] = [];
  const result = await projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const project = latest.admittedProject;
    const owner = spatialEditOwner(project, collection, id);
    if (!project || !owner || latest.projectInstanceId !== projectId || nodePaths.length < 2)
      throw new Error('Select at least two sibling nodes to group.');
    const parentPath = nodePaths[0]!.slice(0, -1);
    if (!nodePaths.every((path) => pathsEqual(path.slice(0, -1), parentPath))) {
      throw new Error('Only sibling nodes sharing the same parent can be grouped.');
    }
    const siblings = spatialChildren(owner.record.data.nodes, parentPath);
    if (!siblings) throw new Error('Parent node no longer exists.');
    const selectedIdSet = new Set(nodePaths.map((path) => path.at(-1)!));
    const orderedSelected = siblings.filter((node) => selectedIdSet.has(node.id));
    if (orderedSelected.length !== selectedIdSet.size) {
      throw new Error('One or more selected nodes no longer exist.');
    }
    const insertIndex = siblings.findIndex((node) => selectedIdSet.has(node.id));
    const groupId = uniqueSpatialId(
      'group',
      siblings.map((node) => node.id),
    );
    groupPath = [...parentPath, groupId];
    const groupNode: StageNodeData = {
      id: groupId,
      children: orderedSelected,
    };
    const groupedNodes = editSpatialChildren(owner.record.data.nodes, parentPath, (current) => {
      const remaining = current.filter((node) => !selectedIdSet.has(node.id));
      remaining.splice(insertIndex, 0, groupNode);
      return remaining;
    });

    let after = { ...owner.record.data, nodes: groupedNodes };
    for (const child of orderedSelected) {
      const oldPath = [...parentPath, child.id];
      const newPath = [...groupPath, child.id];
      after = rewriteSameRecordReferences(after, after.nodes, oldPath, newPath, null);
    }

    const patches: NodePatchOp[] = [];
    const appendField = (
      basePath: readonly string[],
      field: string,
      beforeVal: unknown,
      afterVal: unknown,
    ) => {
      const b = beforeVal === undefined ? undefined : toJsonValue(beforeVal);
      const a = afterVal === undefined ? undefined : toJsonValue(afterVal);
      if (b === undefined && a === undefined) return;
      if (b !== undefined && a !== undefined && jsonValuesEqual(b, a)) return;
      const pointer = buildJsonPointer([...basePath, field]);
      if (a === undefined) patches.push({ op: 'remove', path: pointer });
      else if (b === undefined) patches.push({ op: 'add', path: pointer, value: a });
      else patches.push({ op: 'replace', path: pointer, value: a });
    };

    appendField(owner.dataPath, 'nodes', owner.record.data.nodes, after.nodes);
    appendField(owner.dataPath, 'motionTracks', owner.record.data.motionTracks, after.motionTracks);
    if (owner.record.data.kind === 'stage' && after.kind === 'stage') {
      appendField(owner.dataPath, 'outputs', owner.record.data.outputs, after.outputs);
      appendField(owner.dataPath, 'cast', owner.record.data.cast, after.cast);
    }
    if (owner.inline) {
      const roomId = owner.dataPath[1]!;
      const stageIndex = Number(owner.dataPath[4]!);
      const mount = project.rooms[roomId]?.data.stages?.[stageIndex];
      if (mount && 'inline' in mount) {
        const mountBasePath = owner.dataPath.slice(0, -1);
        let slotClaims = mount.slotClaims;
        let signalBindings = mount.signalBindings;
        for (const child of orderedSelected) {
          const oldPath = [...parentPath, child.id];
          const newPath = [...groupPath, child.id];
          if (slotClaims) {
            slotClaims = slotClaims.map((claim) => ({
              ...claim,
              node: rewritePathPrefix(claim.node, oldPath, newPath),
            }));
          }
          if (signalBindings) {
            signalBindings = signalBindings.map((binding) => ({
              ...binding,
              instance: rewriteNodeAddress(binding.instance, oldPath, newPath),
            }));
          }
        }
        appendField(mountBasePath, 'slotClaims', mount.slotClaims, slotClaims);
        appendField(mountBasePath, 'signalBindings', mount.signalBindings, signalBindings);
      }
    }

    return {
      type: 'project.applyPatch' as const,
      label,
      payload: patches,
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
  return { result, groupPath };
}
