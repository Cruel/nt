import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageData, StageNodeData } from '../../../shared/project-schema/authoring-spatial';

export type StageCastEntryData = NonNullable<StageData['cast']>[number];

export function castEntriesAtPath(
  stage: StageData | null | undefined,
  parentPath: readonly string[] | undefined,
): StageCastEntryData[] {
  if (!stage?.cast || !parentPath || parentPath.length === 0) return [];
  return stage.cast.filter(
    (entry) =>
      entry.node.length === parentPath.length &&
      entry.node.every((segment, index) => segment === parentPath[index]),
  );
}

export interface CastProfileModelInfo {
  entry: StageCastEntryData;
  profileId: string;
  suppressed2D: boolean;
  asset: string;
  scene?: string;
  roots?: string[];
}

export function resolveCastProfileModel(
  entry: StageCastEntryData,
  project: AuthoringProject | null | undefined,
): CastProfileModelInfo | null {
  const character = project?.characters[entry.character.$ref.id]?.data;
  if (!character) return null;
  const profileId = entry.profileId ?? character.defaults.profileId;
  const profile = character.profiles.find((item) => item.id === profileId);
  if (!profile) return null;
  if (profile.kind !== 'model-3d') {
    return { entry, profileId, suppressed2D: true, asset: '' };
  }
  return {
    entry,
    profileId,
    suppressed2D: false,
    asset: profile.asset.$ref.id,
    scene: profile.scene,
    roots: profile.roots,
  };
}

/** What the Project alone can tell about a Model Socket, without inspecting the Model file. */
export function modelSocketIssue(
  node: StageNodeData,
  parent: StageNodeData | undefined,
  project: AuthoringProject | null | undefined,
  stage?: StageData | null,
  parentPath?: readonly string[],
): 'parent' | 'cast' | 'target' | null {
  const socket = node.modelSocket;
  if (!socket) return null;
  if (socket.cast !== undefined) {
    if (!stage || stage.space !== 'world-3d') return 'cast';
    const entry = castEntriesAtPath(stage, parentPath).find((item) => item.id === socket.cast);
    if (!entry) return 'cast';
    const info = resolveCastProfileModel(entry, project);
    if (!info) return 'cast';
    if (info.suppressed2D) return null;
    if ('bone' in socket) return null;
    const bindings = project?.assets[info.asset]?.data.modelBindings ?? [];
    return bindings.some(({ kind, bindingKey }) => kind === 'node' && bindingKey === socket.binding)
      ? null
      : 'target';
  }
  if (!parent?.model) return 'parent';
  if ('bone' in socket) return null;
  const bindings = project?.assets[parent.model.asset.$ref.id]?.data.modelBindings ?? [];
  return bindings.some(({ kind, bindingKey }) => kind === 'node' && bindingKey === socket.binding)
    ? null
    : 'target';
}

export function modelSocketSuppressed2D(
  node: StageNodeData,
  project: AuthoringProject | null | undefined,
  stage?: StageData | null,
  parentPath?: readonly string[],
): boolean {
  const castId = node.modelSocket?.cast;
  if (castId === undefined) return false;
  const entry = castEntriesAtPath(stage, parentPath).find((item) => item.id === castId);
  return entry ? Boolean(resolveCastProfileModel(entry, project)?.suppressed2D) : false;
}
