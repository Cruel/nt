import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import { useProjectStore } from '@/project/project-store';
import { buildJsonPointer } from '@/project/json-pointer';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import type { StageData, StageNodeData } from '../../../shared/project-schema/authoring-spatial';

export function uniqueSpatialId(base: string, ids: readonly string[]): string {
  if (!ids.includes(base)) return base;
  let suffix = 2;
  while (ids.includes(`${base}-${suffix}`)) suffix++;
  return `${base}-${suffix}`;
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
  const initialRecord = initial.admittedProject?.[collection][id];
  const baseline = toJsonValue(structuralBaseline(before));
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const record = latest.admittedProject?.[collection][id];
    if (
      latest.projectInstanceId !== initial.projectInstanceId ||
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
        path: buildJsonPointer([collection, id, 'data', 'nodes']),
        saveUnitId: recordSaveUnitId(collection, id),
        label,
      },
      toJsonValue(edit(record.data.nodes)),
    );
  });
}
