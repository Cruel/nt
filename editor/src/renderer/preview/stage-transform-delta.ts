import type { NativeSemanticGraph } from '../../main/services/native-authoring-worker-contract';
import type { StageTransformDelta } from '../../shared/focused-preview-contracts';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  spatialTransformSchema,
  type StageNodeData,
} from '../../shared/project-schema/authoring-spatial';

// The legacy graph request generation is NOT a semantic graph certificate.
// Only the native semantic generation introduced by incremental graph publication
// may authorize a delta. Missing evidence intentionally selects full replacement.
export function certifiedGraphGeneration(graph: NativeSemanticGraph | null): number | null {
  if (!graph?.complete || graph.incompleteOwners.length !== 0) return null;
  const generation = graph.graphGeneration;
  return typeof generation === 'number' && Number.isSafeInteger(generation) && generation >= 0
    ? generation
    : null;
}

export function directStageTransforms(
  project: AuthoringProject,
  recordId: string,
  affectedPaths: readonly string[],
): StageTransformDelta['transforms'] | null {
  if (!affectedPaths.length) return null;
  const stage = project.stages[recordId];
  if (!stage) return null;
  const prefix = `/stages/${recordId}/data/nodes/`;
  const transforms = new Map<string, StageTransformDelta['transforms'][number]>();
  for (const path of affectedPaths) {
    if (!path.startsWith(prefix)) return null;
    const match =
      /^(0|[1-9]\d*)((?:\/children\/(?:0|[1-9]\d*))*)\/transform(?:\/(?:position|rotationDeg|scale|pivot)(?:\/[012])?|\/billboard)?$/.exec(
        path.slice(prefix.length),
      );
    if (!match) return null;
    const indices = [match[1], ...match[2].split('/children/').slice(1)];
    if (indices.length > 128) return null;
    let nodes: readonly StageNodeData[] = stage.data.nodes;
    let node: StageNodeData | undefined;
    const terminal: string[] = [];
    for (const index of indices) {
      const i = Number(index);
      if (!Number.isSafeInteger(i) || i >= nodes.length) return null;
      node = nodes[i];
      if (!node) return null;
      terminal.push(node.id);
      nodes = node.children ?? [];
    }
    if (!node) return null;
    const transform = spatialTransformSchema.safeParse(node.transform ?? {});
    if (!transform.success) return null;
    transforms.set(JSON.stringify(terminal), {
      nodeAddress: { compositionInstances: [], terminal },
      transform: transform.data,
    });
  }
  return [...transforms.values()];
}
