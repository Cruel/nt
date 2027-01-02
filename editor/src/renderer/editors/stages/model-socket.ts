import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';

/** What the Project alone can tell about a Model Socket, without inspecting the Model file. */
export function modelSocketIssue(
  node: StageNodeData,
  parent: StageNodeData | undefined,
  project: AuthoringProject | null | undefined,
): 'parent' | 'target' | null {
  const socket = node.modelSocket;
  if (!socket) return null;
  if (!parent?.model) return 'parent';
  if ('bone' in socket) return null;
  const bindings = project?.assets[parent.model.asset.$ref.id]?.data.modelBindings ?? [];
  return bindings.some(({ kind, bindingKey }) => kind === 'node' && bindingKey === socket.binding)
    ? null
    : 'target';
}
