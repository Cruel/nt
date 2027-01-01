import { recordable } from './motion-record';
import { copyNodeTracks, removeNodeTracks } from './motion-node-tracks';
import { projectEdits } from '@/commands/project-editing';
import { buildJsonPointer } from '@/project/json-pointer';
import { jsonValuesEqual, toJsonValue, type JsonValue } from '@/project/json-value';
import { useProjectStore } from '@/project/project-store';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import { entityIdSchema } from '../../../shared/project-schema/authoring-common';
import type { MotionSegmentData } from '../../../shared/project-schema/authoring-motion-tracks';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type {
  CompositionData,
  RoomInlineStageMount,
  StageData,
  StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import {
  editSpatialChildren,
  isOutputCameraAncestor,
  spatialChildren,
  uniqueSpatialId,
} from './spatial-record-editing';

export type NodeAddress = {
  compositionInstances: string[][];
  terminal: string[];
};

export type ExternalRoomRefField = 'camera' | 'slotClaims' | 'signalBindings';

export interface ExternalRoomReferenceWarning {
  roomId: string;
  roomLabel: string;
  fields: ExternalRoomRefField[];
}

export type StageNodeRenameValidation =
  | { ok: true }
  | { ok: false; reason: 'invalid-id' | 'duplicate-id' | 'reserved-camera-id' };

export function pathsEqual(a: readonly string[], b: readonly string[]): boolean {
  return a.length === b.length && a.every((part, index) => part === b[index]);
}

export function pathStartsWith(path: readonly string[], prefix: readonly string[]): boolean {
  return prefix.length <= path.length && prefix.every((part, index) => path[index] === part);
}

export function rewritePathPrefix(
  path: readonly string[],
  oldPrefix: readonly string[],
  newPrefix: readonly string[],
): string[] {
  if (!pathStartsWith(path, oldPrefix)) return [...path];
  return [...newPrefix, ...path.slice(oldPrefix.length)];
}

export function rewriteNodeAddress(
  address: NodeAddress,
  oldPrefix: readonly string[],
  newPrefix: readonly string[],
): NodeAddress {
  if (address.compositionInstances.length > 0) {
    const first = address.compositionInstances[0]!;
    if (!pathStartsWith(first, oldPrefix)) return address;
    return {
      compositionInstances: [
        rewritePathPrefix(first, oldPrefix, newPrefix),
        ...address.compositionInstances.slice(1),
      ],
      terminal: address.terminal,
    };
  }
  if (!pathStartsWith(address.terminal, oldPrefix)) return address;
  return {
    compositionInstances: address.compositionInstances,
    terminal: rewritePathPrefix(address.terminal, oldPrefix, newPrefix),
  };
}

export function findNodeAtPath(
  nodes: readonly StageNodeData[],
  path: readonly string[],
): StageNodeData | undefined {
  if (!path.length) return undefined;
  let current: readonly StageNodeData[] = nodes;
  let found: StageNodeData | undefined;
  for (const part of path) {
    found = current.find((node) => node.id === part);
    if (!found) return undefined;
    current = found.children ?? [];
  }
  return found;
}

export function validateStageNodeRename(
  nodes: readonly StageNodeData[],
  path: readonly string[],
  candidateId: string,
): StageNodeRenameValidation {
  if (!entityIdSchema.safeParse(candidateId).success) {
    return { ok: false, reason: 'invalid-id' };
  }
  const node = findNodeAtPath(nodes, path);
  if (node?.camera && candidateId === 'inherit') {
    return { ok: false, reason: 'reserved-camera-id' };
  }
  const siblings = spatialChildren(nodes as StageNodeData[], path.slice(0, -1)) ?? [];
  const currentId = path.at(-1);
  if (candidateId !== currentId && siblings.some((sibling) => sibling.id === candidateId)) {
    return { ok: false, reason: 'duplicate-id' };
  }
  return { ok: true };
}

export function rewriteMotionSegment(
  segment: MotionSegmentData,
  oldPrefix: readonly string[],
  newPrefix: readonly string[],
): MotionSegmentData {
  switch (segment.type) {
    case 'wait':
      return segment;
    case 'modelClip':
    case 'keyframes':
    case 'oscillate':
      if (!Array.isArray(segment.target) || !pathStartsWith(segment.target, oldPrefix)) {
        return segment;
      }
      return {
        ...segment,
        target: rewritePathPrefix(segment.target, oldPrefix, newPrefix),
      };
    case 'sequence':
    case 'parallel':
      return {
        ...segment,
        children: segment.children.map((child) =>
          rewriteMotionSegment(child, oldPrefix, newPrefix),
        ),
      };
    case 'stagger':
      return {
        ...segment,
        children: segment.children.map((child) =>
          rewriteMotionSegment(child, oldPrefix, newPrefix),
        ),
        ...(segment.targets
          ? {
              targets: segment.targets.map((target) =>
                Array.isArray(target) && pathStartsWith(target, oldPrefix)
                  ? rewritePathPrefix(target, oldPrefix, newPrefix)
                  : target,
              ),
            }
          : {}),
      };
  }
}

function rewriteNodeInternalRefs(
  nodes: readonly StageNodeData[],
  oldPrefix: readonly string[],
  newPrefix: readonly string[],
  renamedAnchor: { oldId: string; newId: string } | null,
): StageNodeData[] {
  return nodes.map((node) => {
    let next = node;
    if (next.dropSurface?.kind === 'world-slots') {
      const slots = next.dropSurface.slots.map((slot) => ({
        ...slot,
        anchor: rewriteNodeAddress(slot.anchor, oldPrefix, newPrefix),
      }));
      next = { ...next, dropSurface: { ...next.dropSurface, slots } };
    }
    if (next.model) {
      let model = next.model;
      if (model.gaze?.kind === 'stageNode') {
        model = {
          ...model,
          gaze: {
            ...model.gaze,
            address: rewriteNodeAddress(model.gaze.address, oldPrefix, newPrefix),
          },
        };
      } else if (
        model.gaze?.kind === 'anchor' &&
        renamedAnchor &&
        model.gaze.anchor === renamedAnchor.oldId
      ) {
        model = {
          ...model,
          gaze: { ...model.gaze, anchor: renamedAnchor.newId },
        };
      }
      if (model.ik) {
        model = {
          ...model,
          ik: model.ik.map((intent) => {
            if (intent.target.kind === 'stageNode') {
              return {
                ...intent,
                target: {
                  ...intent.target,
                  address: rewriteNodeAddress(intent.target.address, oldPrefix, newPrefix),
                },
              };
            }
            if (
              intent.target.kind === 'anchor' &&
              renamedAnchor &&
              intent.target.anchor === renamedAnchor.oldId
            ) {
              return {
                ...intent,
                target: { ...intent.target, anchor: renamedAnchor.newId },
              };
            }
            return intent;
          }),
        };
      }
      if (model !== next.model) next = { ...next, model };
    }
    if (next.children?.length) {
      next = {
        ...next,
        children: rewriteNodeInternalRefs(next.children, oldPrefix, newPrefix, renamedAnchor),
      };
    }
    return next;
  });
}

export function rewriteSameRecordReferences<T extends StageData | CompositionData>(
  data: T,
  updatedNodes: StageNodeData[],
  oldPath: readonly string[],
  newPath: readonly string[],
  renamedAnchor: { oldId: string; newId: string } | null = null,
): T {
  const nodes = rewriteNodeInternalRefs(updatedNodes, oldPath, newPath, renamedAnchor);
  const motionTracks = data.motionTracks?.map((track) => ({
    ...track,
    root: rewriteMotionSegment(track.root, oldPath, newPath),
  }));
  if (data.kind === 'stage') {
    const outputs = data.outputs?.map((output) => ({
      ...output,
      camera: rewriteNodeAddress(output.camera, oldPath, newPath),
      ...(output.target.kind === 'surface' && output.target.exclude
        ? {
            target: {
              ...output.target,
              exclude: output.target.exclude.map((address) =>
                rewriteNodeAddress(address, oldPath, newPath),
              ),
            },
          }
        : {}),
    }));
    const cast = data.cast?.map((entry) => ({
      ...entry,
      node: rewritePathPrefix(entry.node, oldPath, newPath),
    }));
    return {
      ...data,
      nodes,
      ...(outputs !== undefined ? { outputs } : {}),
      ...(data.audioListener !== undefined
        ? { audioListener: rewriteNodeAddress(data.audioListener, oldPath, newPath) }
        : {}),
      ...(motionTracks !== undefined ? { motionTracks } : {}),
      ...(cast !== undefined ? { cast } : {}),
    };
  }
  return {
    ...data,
    nodes,
    ...(motionTracks !== undefined ? { motionTracks } : {}),
  };
}

export function findExternalRoomReferences(
  project: AuthoringProject | null | undefined,
  stageId: string,
  oldPath: readonly string[],
  newPath: readonly string[],
  nodes: readonly StageNodeData[],
): ExternalRoomReferenceWarning[] {
  if (!project || stageId.startsWith('room:') || pathsEqual(oldPath, newPath)) return [];
  const movedNode = findNodeAtPath(nodes, oldPath);
  const renamedCameraId =
    movedNode?.camera && oldPath.at(-1) !== newPath.at(-1) ? oldPath.at(-1) : undefined;
  const warnings: ExternalRoomReferenceWarning[] = [];

  for (const room of Object.values(project.rooms)) {
    const fields = new Set<ExternalRoomRefField>();
    for (const mount of room.data.stages ?? []) {
      if (!('stage' in mount) || mount.stage.$ref.id !== stageId) continue;
      if (renamedCameraId && mount.camera === renamedCameraId) {
        fields.add('camera');
      }
      if (mount.slotClaims?.some((claim) => pathStartsWith(claim.node, oldPath))) {
        fields.add('slotClaims');
      }
      if (
        mount.signalBindings?.some((binding) => {
          const targetPath =
            binding.instance.compositionInstances.length > 0
              ? binding.instance.compositionInstances[0]!
              : binding.instance.terminal;
          return pathStartsWith(targetPath, oldPath);
        })
      ) {
        fields.add('signalBindings');
      }
    }
    if (fields.size > 0) {
      warnings.push({
        roomId: room.id,
        roomLabel: room.label || room.id,
        fields: [...fields],
      });
    }
  }
  return warnings.sort(
    (a, b) => a.roomLabel.localeCompare(b.roomLabel) || a.roomId.localeCompare(b.roomId),
  );
}

export function renameNodeInTree(
  nodes: StageNodeData[],
  path: readonly string[],
  newId: string,
): StageNodeData[] {
  return editSpatialChildren(nodes, path.slice(0, -1), (siblings) =>
    siblings.map((node) => (node.id === path.at(-1) ? { ...node, id: newId } : node)),
  );
}

export function canMoveNode(
  sourcePath: readonly string[],
  targetParentPath: readonly string[],
): boolean {
  if (!sourcePath.length) return false;
  return !pathStartsWith(targetParentPath, sourcePath);
}

export function moveNodeInTree(
  nodes: StageNodeData[],
  sourcePath: readonly string[],
  targetParentPath: readonly string[],
  targetIndex: number,
): { nodes: StageNodeData[]; newPath: string[]; movedNode: StageNodeData } {
  if (!canMoveNode(sourcePath, targetParentPath)) {
    throw new Error('Cannot move a node into itself or one of its descendants.');
  }
  const sourceParentPath = sourcePath.slice(0, -1);
  const sourceId = sourcePath.at(-1)!;
  const sourceSiblings = spatialChildren(nodes, sourceParentPath);
  if (!sourceSiblings) throw new Error('Source parent node no longer exists.');
  const sourceIndex = sourceSiblings.findIndex((node) => node.id === sourceId);
  if (sourceIndex < 0) throw new Error('Source node no longer exists.');
  const movedNode = sourceSiblings[sourceIndex]!;

  const sameParent = pathsEqual(sourceParentPath, targetParentPath);
  if (sameParent) {
    const adjustedIndex = sourceIndex < targetIndex ? targetIndex - 1 : targetIndex;
    const clampedIndex = Math.max(0, Math.min(sourceSiblings.length - 1, adjustedIndex));
    const reordered = editSpatialChildren(nodes, sourceParentPath, (siblings) => {
      const without = siblings.filter((node) => node.id !== sourceId);
      without.splice(clampedIndex, 0, movedNode);
      return without;
    });
    return { nodes: reordered, newPath: [...sourcePath], movedNode };
  }

  const withoutSource = editSpatialChildren(nodes, sourceParentPath, (siblings) =>
    siblings.filter((node) => node.id !== sourceId),
  );
  const targetSiblings = spatialChildren(withoutSource, targetParentPath);
  if (!targetSiblings) throw new Error('Target parent node no longer exists.');
  const targetSiblingIds = targetSiblings.map((node) => node.id);
  const finalId = targetSiblingIds.includes(movedNode.id)
    ? uniqueSpatialId(movedNode.id, targetSiblingIds)
    : movedNode.id;
  const insertedNode = finalId === movedNode.id ? movedNode : { ...movedNode, id: finalId };
  const clampedIndex = Math.max(0, Math.min(targetSiblings.length, targetIndex));
  const inserted = editSpatialChildren(withoutSource, targetParentPath, (siblings) => {
    const copy = [...siblings];
    copy.splice(clampedIndex, 0, insertedNode);
    return copy;
  });
  return {
    nodes: inserted,
    newPath: [...targetParentPath, finalId],
    movedNode,
  };
}

function collectAllNodeAndSurfaceIds(
  nodes: readonly StageNodeData[],
  nodeIds: Set<string>,
  surfaceIds: Set<string>,
) {
  for (const node of nodes) {
    nodeIds.add(node.id);
    if (node.layoutSurface?.surface) surfaceIds.add(node.layoutSurface.surface);
    if (node.children?.length) collectAllNodeAndSurfaceIds(node.children, nodeIds, surfaceIds);
  }
}

export function duplicateNodeInTree(
  nodes: StageNodeData[],
  path: readonly string[],
  motionTracks?: StageData['motionTracks'],
): { nodes: StageNodeData[]; newPath: string[]; motionTracks: StageData['motionTracks'] } {
  const parentPath = path.slice(0, -1);
  const sourceId = path.at(-1);
  if (!sourceId) throw new Error('Select a node to duplicate.');
  const siblings = spatialChildren(nodes, parentPath);
  if (!siblings) throw new Error('Parent node no longer exists.');
  const sourceIndex = siblings.findIndex((node) => node.id === sourceId);
  if (sourceIndex < 0) throw new Error('Node no longer exists.');

  const usedNodeIds = new Set<string>();
  const usedSurfaceIds = new Set<string>();
  collectAllNodeAndSurfaceIds(nodes, usedNodeIds, usedSurfaceIds);

  const pathRewrites: Array<{ oldPath: string[]; newPath: string[] }> = [];
  const anchorRewrites = new Map<string, string>();

  function cloneWithUniqueIds(
    original: StageNodeData,
    origPath: string[],
    clonedParentPath: string[],
  ): StageNodeData {
    const cloned = JSON.parse(JSON.stringify(original)) as StageNodeData;
    const nextId = uniqueSpatialId(original.id, [...usedNodeIds]);
    usedNodeIds.add(nextId);
    cloned.id = nextId;
    const nextPath = [...clonedParentPath, nextId];
    pathRewrites.push({ oldPath: origPath, newPath: nextPath });
    if (original.anchor) anchorRewrites.set(original.id, nextId);
    if (cloned.layoutSurface) {
      const nextSurface = uniqueSpatialId(cloned.layoutSurface.surface, [...usedSurfaceIds]);
      usedSurfaceIds.add(nextSurface);
      cloned.layoutSurface = { ...cloned.layoutSurface, surface: nextSurface };
    }
    if (original.children?.length) {
      cloned.children = original.children.map((child) =>
        cloneWithUniqueIds(child, [...origPath, child.id], nextPath),
      );
    }
    return cloned;
  }

  let duplicated = cloneWithUniqueIds(siblings[sourceIndex]!, [...path], parentPath);
  // Rewrite any internal references inside the duplicated subtree that pointed
  // to nodes within the original subtree (deepest paths first).
  for (const rewrite of [...pathRewrites].reverse()) {
    const oldAnchorId = rewrite.oldPath.at(-1)!;
    const newAnchorId = anchorRewrites.get(oldAnchorId);
    duplicated = rewriteNodeInternalRefs(
      [duplicated],
      rewrite.oldPath,
      rewrite.newPath,
      newAnchorId ? { oldId: oldAnchorId, newId: newAnchorId } : null,
    )[0]!;
  }

  const tracks = copyNodeTracks(nodes, duplicated, motionTracks, pathRewrites);
  const updated = editSpatialChildren(nodes, parentPath, (currentSiblings) => {
    const copy = [...currentSiblings];
    copy.splice(sourceIndex + 1, 0, tracks.copy);
    return copy;
  });
  return {
    nodes: updated,
    newPath: [...parentPath, duplicated.id],
    motionTracks: tracks.motionTracks,
  };
}

type PatchOp =
  | { op: 'add'; path: string; value: JsonValue }
  | { op: 'replace'; path: string; value: JsonValue }
  | { op: 'remove'; path: string };

function buildFieldPatch(
  basePath: readonly string[],
  field: string,
  before: unknown,
  after: unknown,
): PatchOp | null {
  const beforeJson = before === undefined ? undefined : toJsonValue(before);
  const afterJson = after === undefined ? undefined : toJsonValue(after);
  if (beforeJson === undefined && afterJson === undefined) return null;
  if (
    beforeJson !== undefined &&
    afterJson !== undefined &&
    jsonValuesEqual(beforeJson, afterJson)
  ) {
    return null;
  }
  const path = buildJsonPointer([...basePath, field]);
  if (afterJson === undefined) return { op: 'remove', path };
  if (beforeJson === undefined) return { op: 'add', path, value: afterJson };
  return { op: 'replace', path, value: afterJson };
}

/** Replaces the Node tree and the inline tracks that follow it, in one command. */
export function nodeTreePatches(
  owner: NonNullable<ReturnType<typeof spatialEditOwner>>,
  after: Pick<StageData, 'nodes' | 'motionTracks'>,
): PatchOp[] {
  const { nodes, motionTracks } = owner.record.data;
  return [
    buildFieldPatch(owner.dataPath, 'nodes', nodes, after.nodes),
    buildFieldPatch(owner.dataPath, 'motionTracks', motionTracks, after.motionTracks),
  ].filter((patch) => patch !== null);
}

function appendInlineRoomMountPatches(
  patches: PatchOp[],
  mountBasePath: readonly string[],
  mount: RoomInlineStageMount,
  oldPath: readonly string[],
  newPath: readonly string[],
  renamedCameraOldId: string | undefined,
  renamedCameraNewId: string | undefined,
) {
  if (renamedCameraOldId && renamedCameraNewId && mount.camera === renamedCameraOldId) {
    patches.push({
      op: 'replace',
      path: buildJsonPointer([...mountBasePath, 'camera']),
      value: renamedCameraNewId,
    });
  }
  if (mount.slotClaims) {
    const nextClaims = mount.slotClaims.map((claim) => ({
      ...claim,
      node: rewritePathPrefix(claim.node, oldPath, newPath),
    }));
    const patch = buildFieldPatch(mountBasePath, 'slotClaims', mount.slotClaims, nextClaims);
    if (patch) patches.push(patch);
  }
  if (mount.signalBindings) {
    const nextBindings = mount.signalBindings.map((binding) => ({
      ...binding,
      instance: rewriteNodeAddress(binding.instance, oldPath, newPath),
    }));
    const patch = buildFieldPatch(
      mountBasePath,
      'signalBindings',
      mount.signalBindings,
      nextBindings,
    );
    if (patch) patches.push(patch);
  }
}

function buildRefactorPatches(
  owner: NonNullable<ReturnType<typeof spatialEditOwner>>,
  project: AuthoringProject,
  before: StageData | CompositionData,
  after: StageData | CompositionData,
  oldPath: readonly string[],
  newPath: readonly string[],
  movedNode: StageNodeData,
): PatchOp[] {
  const patches: PatchOp[] = [];
  const nodesPatch = buildFieldPatch(owner.dataPath, 'nodes', before.nodes, after.nodes);
  if (nodesPatch) patches.push(nodesPatch);
  const tracksPatch = buildFieldPatch(
    owner.dataPath,
    'motionTracks',
    before.motionTracks,
    after.motionTracks,
  );
  if (tracksPatch) patches.push(tracksPatch);
  if (before.kind === 'stage' && after.kind === 'stage') {
    const outputsPatch = buildFieldPatch(owner.dataPath, 'outputs', before.outputs, after.outputs);
    if (outputsPatch) patches.push(outputsPatch);
    const castPatch = buildFieldPatch(owner.dataPath, 'cast', before.cast, after.cast);
    if (castPatch) patches.push(castPatch);
  }
  if (owner.inline && !pathsEqual(oldPath, newPath)) {
    const roomId = owner.dataPath[1]!;
    const stageIndex = Number(owner.dataPath[4]!);
    const mount = project.rooms[roomId]?.data.stages?.[stageIndex];
    if (mount && 'inline' in mount) {
      const mountBasePath = owner.dataPath.slice(0, -1);
      const renamedCamera = movedNode.camera && oldPath.at(-1) !== newPath.at(-1);
      appendInlineRoomMountPatches(
        patches,
        mountBasePath,
        mount,
        oldPath,
        newPath,
        renamedCamera ? oldPath.at(-1) : undefined,
        renamedCamera ? newPath.at(-1) : undefined,
      );
    }
  }
  return patches;
}

export async function commitSpatialNodeRename(
  collection: 'stages' | 'compositions',
  recordId: string,
  oldPath: readonly string[],
  newId: string,
  label = 'Rename Stage node',
) {
  const initialProjectId = useProjectStore.getState().projectInstanceId;
  const newPath = [...oldPath.slice(0, -1), newId];
  const result = await projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const project = latest.admittedProject;
    const owner = spatialEditOwner(project, collection, recordId);
    if (!project || !owner || latest.projectInstanceId !== initialProjectId) {
      throw new Error('Spatial record owner no longer exists.');
    }
    const validation = validateStageNodeRename(owner.record.data.nodes, oldPath, newId);
    if (!validation.ok) {
      throw new Error(
        validation.reason === 'reserved-camera-id'
          ? "Camera node ID 'inherit' is reserved for Room mount policy."
          : validation.reason === 'duplicate-id'
            ? `A sibling node named '${newId}' already exists.`
            : 'Node ID must start with a lowercase letter and use lowercase letters, digits, or hyphens.',
      );
    }
    const existing = findNodeAtPath(owner.record.data.nodes, oldPath);
    if (!existing) throw new Error('Spatial node no longer exists.');
    const renamedNodes = renameNodeInTree(owner.record.data.nodes, oldPath, newId);
    const renamedAnchor =
      existing.anchor && existing.id !== newId ? { oldId: existing.id, newId } : null;
    const after = rewriteSameRecordReferences(
      owner.record.data,
      renamedNodes,
      oldPath,
      newPath,
      renamedAnchor,
    );
    const patches = buildRefactorPatches(
      owner,
      project,
      owner.record.data,
      after,
      oldPath,
      newPath,
      existing,
    );
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: patches,
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
  return { result, newPath };
}

export async function commitSpatialNodeMove(
  collection: 'stages' | 'compositions',
  recordId: string,
  sourcePath: readonly string[],
  targetParentPath: readonly string[],
  targetIndex: number,
  label = 'Move Stage node',
) {
  const initialProjectId = useProjectStore.getState().projectInstanceId;
  let committedPath: string[] = [...sourcePath];
  const result = await projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const project = latest.admittedProject;
    const owner = spatialEditOwner(project, collection, recordId);
    if (!project || !owner || latest.projectInstanceId !== initialProjectId) {
      throw new Error('Spatial record owner no longer exists.');
    }
    const moved = moveNodeInTree(
      owner.record.data.nodes,
      sourcePath,
      targetParentPath,
      targetIndex,
    );
    committedPath = moved.newPath;
    const pathChanged = !pathsEqual(sourcePath, moved.newPath);
    const renamedAnchor =
      moved.movedNode.anchor && moved.movedNode.id !== moved.newPath.at(-1)
        ? { oldId: moved.movedNode.id, newId: moved.newPath.at(-1)! }
        : null;
    const after = pathChanged
      ? rewriteSameRecordReferences(
          owner.record.data,
          moved.nodes,
          sourcePath,
          moved.newPath,
          renamedAnchor,
        )
      : { ...owner.record.data, nodes: moved.nodes };
    const patches = buildRefactorPatches(
      owner,
      project,
      owner.record.data,
      after,
      sourcePath,
      moved.newPath,
      moved.movedNode,
    );
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: patches,
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
  return { result, newPath: committedPath };
}

export async function commitSpatialNodeDuplicate(
  collection: 'stages' | 'compositions',
  recordId: string,
  path: readonly string[],
  label = 'Duplicate Stage node',
) {
  const initialProjectId = useProjectStore.getState().projectInstanceId;
  let newPath: string[] = [];
  const result = await projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, collection, recordId);
    if (!owner || latest.projectInstanceId !== initialProjectId) {
      throw new Error('Spatial record owner no longer exists.');
    }
    const duplicated = duplicateNodeInTree(
      owner.record.data.nodes,
      path,
      owner.record.data.motionTracks,
    );
    newPath = duplicated.newPath;
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: nodeTreePatches(owner, duplicated),
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
  return { result, newPath };
}

export async function commitSpatialNodeDelete(
  collection: 'stages' | 'compositions',
  recordId: string,
  path: readonly string[],
  label = 'Delete Stage node',
) {
  const initialProjectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const owner = spatialEditOwner(latest.admittedProject, collection, recordId);
    if (!owner || latest.projectInstanceId !== initialProjectId || !path.length) {
      throw new Error('Spatial record owner no longer exists.');
    }
    if (owner.record.data.kind === 'stage' && isOutputCameraAncestor(owner.record.data, path)) {
      throw new Error('Camera used by an output cannot be removed.');
    }
    const parent = path.slice(0, -1);
    const id = path.at(-1)!;
    const nextNodes = editSpatialChildren(owner.record.data.nodes, parent, (siblings) =>
      siblings.filter((node) => node.id !== id),
    );
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: nodeTreePatches(
        owner,
        removeNodeTracks(nextNodes, owner.record.data.motionTracks, [path]),
      ),
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
}

export async function commitSpatialNodeVisibility(
  collection: 'stages' | 'compositions',
  recordId: string,
  nodePath: readonly string[],
  visible: boolean,
  label = 'Toggle Stage node visibility',
) {
  const initialProjectId = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(
    recordable(collection, recordId, (project) => {
      const latest = useProjectStore.getState();
      const owner = spatialEditOwner(project, collection, recordId);
      if (!owner || latest.projectInstanceId !== initialProjectId || !nodePath.length) {
        throw new Error('Spatial record owner no longer exists.');
      }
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
      const pointer = buildJsonPointer([...pathParts, 'visible']);
      // Omit `visible` when restoring visibility to keep sparse YAML clean.
      const op: PatchOp = visible
        ? node.visible === undefined
          ? { op: 'add', path: pointer, value: true }
          : { op: 'remove', path: pointer }
        : node.visible === undefined
          ? { op: 'add', path: pointer, value: false }
          : { op: 'replace', path: pointer, value: false };
      return {
        type: 'project.applyPatch' as const,
        label,
        payload: [op],
        originSaveUnitId: owner.saveUnitId,
        persistencePolicy: 'manual-save' as const,
      };
    }),
  );
}

export async function commitSpatialNodeInsert(
  collection: 'stages' | 'compositions',
  recordId: string,
  parentPath: readonly string[],
  insertIndex: number | undefined,
  buildNode: (context: {
    siblingIds: readonly string[];
    allNodes: readonly StageNodeData[];
    project: AuthoringProject;
  }) => StageNodeData,
  label = 'Add Stage node',
) {
  const initialProjectId = useProjectStore.getState().projectInstanceId;
  let newPath: string[] = [];
  const result = await projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const project = latest.admittedProject;
    const owner = spatialEditOwner(project, collection, recordId);
    if (!project || !owner || latest.projectInstanceId !== initialProjectId) {
      throw new Error('Spatial record owner no longer exists.');
    }
    const siblings = spatialChildren(owner.record.data.nodes, parentPath);
    if (!siblings) throw new Error('Parent node no longer exists.');
    const node = buildNode({
      siblingIds: siblings.map((item) => item.id),
      allNodes: owner.record.data.nodes,
      project,
    });
    newPath = [...parentPath, node.id];
    const nextNodes = editSpatialChildren(owner.record.data.nodes, parentPath, (current) => {
      const copy = [...current];
      const index =
        insertIndex === undefined ? copy.length : Math.max(0, Math.min(copy.length, insertIndex));
      copy.splice(index, 0, node);
      return copy;
    });
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: [
        {
          op: 'replace' as const,
          path: buildJsonPointer([...owner.dataPath, 'nodes']),
          value: toJsonValue(nextNodes),
        },
      ],
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
  return { result, newPath };
}
