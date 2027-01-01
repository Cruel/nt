import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';

export type ControllerAttachment = NonNullable<StageNodeData['controller']>;
export type ActivityContract = NonNullable<ControllerAttachment['activityContract']>;

export function stageActivityContracts(nodes: readonly StageNodeData[]): ActivityContract[] {
  return nodes.flatMap((node) => [
    ...(node.controller?.activityContract ? [node.controller.activityContract] : []),
    ...stageActivityContracts(node.children ?? []),
  ]);
}

export function stageActivityController(
  nodes: readonly StageNodeData[],
): ControllerAttachment | undefined {
  for (const node of nodes) {
    if (node.controller?.activityContract) return node.controller;
    const nested = stageActivityController(node.children ?? []);
    if (nested) return nested;
  }
  return undefined;
}

export function activityStages(project: AuthoringProject): AuthoringProject['stages'] {
  return Object.fromEntries(
    Object.entries(project.stages).filter(
      ([, stage]) => stageActivityContracts(stage.data.nodes).length === 1,
    ),
  );
}
