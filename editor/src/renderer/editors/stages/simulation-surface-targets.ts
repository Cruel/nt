import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';

import type {
  SurfaceReference,
  SimulationSurfaceTarget,
} from '@/components/materials/simulation-surface-options';

export function simulationSurfaceTargets(project: AuthoringProject, nodes: StageNodeData[]) {
  const targets: SimulationSurfaceTarget[] = [];
  const attachmentCount = (
    nodes: StageNodeData[],
    reference: SurfaceReference,
    seen: readonly string[] = [],
  ): number | undefined => {
    let node: StageNodeData | undefined;
    for (const part of reference.node.split('/')) {
      node = nodes.find((candidate) => candidate.id === part);
      nodes = node?.children ?? [];
    }
    if (reference.export === undefined)
      return node?.simulationSurface ? (node.simulationSurface.attachmentCount ?? 1) : undefined;
    const id = node?.composition?.$ref.id;
    if (!id || seen.includes(id)) return;
    const composition = project.compositions[id]?.data;
    if (composition && Object.hasOwn(composition.surfaces ?? {}, reference.export)) {
      const next = composition.surfaces?.[reference.export];
      if (next) return attachmentCount(composition.nodes, next, [...seen, id]);
    }
  };
  const visit = (nodes: StageNodeData[], parent: string[]) => {
    for (const node of nodes) {
      const path = [...parent, node.id];
      const local = path.join('/');
      if (node.simulationSurface)
        targets.push({
          reference: { node: local },
          label: local,
          attachmentCount: node.simulationSurface.attachmentCount ?? 1,
        });
      const composition = node.composition && project.compositions[node.composition.$ref.id];
      for (const name of Object.keys(composition?.data.surfaces ?? {}).sort()) {
        const reference = { node: local, export: name };
        const count = attachmentCount([node], { ...reference, node: node.id });
        if (count !== undefined)
          targets.push({ reference, label: `${local} · ${name}`, attachmentCount: count });
      }
      if (node.children) visit(node.children, path);
    }
  };
  visit(nodes, []);
  return targets;
}
