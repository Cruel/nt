import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../shared/project-schema/authoring-spatial';
import type { StageViewportEditConfig } from '../../shared/preview-protocol';
import { handleEligible } from '@/editors/stages/composition-contract-editing';
import { spatialEditOwner } from '@/project/spatial-edit-owner';

export type InputHandleField = 'position' | 'scale' | 'pivot';
type Tool = NonNullable<StageViewportEditConfig['tool']>;
export const handleField = (tool: Tool): InputHandleField | undefined =>
  tool === 'move' || tool === 'select'
    ? 'position'
    : tool === 'scale'
      ? 'scale'
      : tool === 'pivot'
        ? 'pivot'
        : undefined;
export const handleTool = (field: InputHandleField): Tool =>
  field === 'position' ? 'move' : field;

function findNode(nodes: StageNodeData[], path: readonly string[]): StageNodeData | undefined {
  const node = nodes.find((candidate) => candidate.id === path[0]);
  return path.length === 1 ? node : node && findNode(node.children ?? [], path.slice(1));
}

export function mountedInputHandles(
  project: AuthoringProject | null | undefined,
  stageId: string,
  mountPath: readonly string[],
) {
  const mount = findNode(
    spatialEditOwner(project, 'stages', stageId)?.record.data.nodes ?? [],
    mountPath,
  );
  const composition = mount?.composition && project?.compositions[mount.composition.$ref.id];
  if (!mount || !composition) return [];
  const result: {
    name: string;
    field: InputHandleField;
    nodePath: string[];
    mountPath: string[];
    dimensions: 2 | 3;
    value: [number, number, number];
  }[] = [];
  const visit = (nodes: StageNodeData[], prefix: string[]) => {
    for (const node of nodes) {
      const path = [...prefix, node.id];
      for (const field of ['position', 'scale', 'pivot'] as const) {
        const binding = node.bindings?.['transform.' + field];
        const name = typeof binding === 'string' ? binding : undefined;
        const declaration = name && composition.data.inputs?.[name];
        if (
          name &&
          declaration &&
          declaration.viewportHandle &&
          handleEligible(composition.data, name, declaration)
        ) {
          const effective = mount.inputs?.[name] ?? declaration.default;
          if (
            !Array.isArray(effective) ||
            effective.length !== (declaration.type === 'vec2' ? 2 : 3)
          )
            continue;
          const fallbackZ = node.transform?.[field]?.[2] ?? (field === 'scale' ? 1 : 0);
          result.push({
            name,
            field,
            nodePath: [...mountPath, 'composition:', ...path],
            mountPath: [...mountPath],
            dimensions: declaration.type === 'vec2' ? 2 : 3,
            value: [effective[0], effective[1], effective[2] ?? fallbackZ],
          });
        }
      }
      visit(node.children ?? [], path);
    }
  };
  visit(composition.data.nodes, []);
  return result;
}

export function resolveMountedInputHandle(
  project: AuthoringProject | null | undefined,
  stageId: string,
  nodePath: readonly string[],
  field: InputHandleField | undefined,
) {
  const boundary = nodePath.indexOf('composition:');
  if (
    !field ||
    boundary <= 0 ||
    boundary === nodePath.length - 1 ||
    nodePath.lastIndexOf('composition:') !== boundary
  )
    return undefined;
  return mountedInputHandles(project, stageId, nodePath.slice(0, boundary)).find(
    (handle) =>
      handle.field === field &&
      handle.nodePath.length === nodePath.length &&
      handle.nodePath.every((id, index) => nodePath[index] === id),
  );
}
