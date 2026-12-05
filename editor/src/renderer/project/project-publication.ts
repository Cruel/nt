import type {
  ProjectMutationChangeSet,
  ProjectMutationPublication,
} from '../../shared/authoring-dependency-contracts';
import { type StructurallyAdmittedAuthoringProject } from '../../shared/project-schema/structurally-admitted-authoring-project';
import {
  buildJsonPointer,
  getJsonAtPointer,
  hasJsonAtPointer,
  parseJsonPointer,
  type JsonPointer,
} from './json-pointer';
import { cloneJsonValue, isJsonObject, jsonValuesEqual, type JsonValue } from './json-value';

export type ProjectMutationKind = ProjectMutationChangeSet['kind'];

let nextProjectInstanceId = 1;

export function createProjectInstanceId(): string {
  const cryptoObject = globalThis.crypto as Crypto | undefined;
  if (cryptoObject?.randomUUID) return cryptoObject.randomUUID();
  const id = `project-instance:${nextProjectInstanceId}`;
  nextProjectInstanceId += 1;
  return id;
}

export function deepFreeze<T>(value: T): T {
  if (!value || typeof value !== 'object' || Object.isFrozen(value)) return value;
  Object.freeze(value);
  for (const child of Object.values(value as Record<string, unknown>)) deepFreeze(child);
  return value;
}

export function canonicalMutationPaths(paths: readonly JsonPointer[]): readonly JsonPointer[] {
  return Object.freeze(
    [...new Set(paths.map((path) => buildJsonPointer(parseJsonPointer(path))))].sort((a, b) =>
      a.localeCompare(b),
    ),
  );
}

export interface AdmittedProjectCandidate {
  project: StructurallyAdmittedAuthoringProject;
  document: JsonValue;
}

// The content view is a projection of the immutable working document, not
// another authoritative model. Only the root and the editor envelope differ.
function projectContentView(
  document: Record<string, JsonValue>,
  previous?: StructurallyAdmittedAuthoringProject,
  editorTouched = true,
): StructurallyAdmittedAuthoringProject {
  const content = { ...document };
  if (!editorTouched && previous) {
    if (Object.hasOwn(previous, 'editor')) content.editor = previous.editor as unknown as JsonValue;
    else delete content.editor;
  } else if (isJsonObject(document.editor)) {
    const editor = document.editor;
    content.editor = Object.freeze(
      Object.fromEntries(
        ['schema', 'chapters', 'tags', 'recordMetadata']
          .filter((key) => Object.hasOwn(editor, key))
          .map((key) => [key, editor[key]!]),
      ),
    );
  } else {
    delete content.editor;
  }
  return Object.freeze(content) as unknown as StructurallyAdmittedAuthoringProject;
}

export function admitProjectCandidate(
  value: unknown,
  _nativeAcknowledged = false,
): AdmittedProjectCandidate | null {
  const cloned = cloneJsonValue(value as JsonValue);
  // Native replies already own admission. Never repair or normalize their working projection.

  if (!isJsonObject(cloned)) return null;
  const document = deepFreeze(cloned);
  return {
    project: projectContentView(document),
    document,
  };
}

export function admitPatchedProject(
  document: JsonValue,
  previous: StructurallyAdmittedAuthoringProject,
  paths: readonly JsonPointer[],
): AdmittedProjectCandidate | null {
  if (!isJsonObject(document)) return null;
  const editorTouched = paths.some((path) => path === '/editor' || path.startsWith('/editor/'));
  // The patch engine froze the new spine and incoming leaves; all other
  // objects are shared with the already immutable working document.
  return { document, project: projectContentView(document, previous, editorTouched) };
}

export function projectContentEqualAtPaths(
  previous: StructurallyAdmittedAuthoringProject,
  next: StructurallyAdmittedAuthoringProject,
  paths: readonly JsonPointer[],
): boolean {
  const before = previous as unknown as JsonValue;
  const after = next as unknown as JsonValue;
  return paths.every((path) => {
    if (path === '' || path === '/') return jsonValuesEqual(before, after);
    const beforePresent = hasJsonAtPointer(before, path);
    const afterPresent = hasJsonAtPointer(after, path);
    return (
      beforePresent === afterPresent &&
      (!beforePresent ||
        jsonValuesEqual(getJsonAtPointer(before, path), getJsonAtPointer(after, path)))
    );
  });
}

export function createMutationPublication(input: {
  previousProject: StructurallyAdmittedAuthoringProject | null;
  project: StructurallyAdmittedAuthoringProject;
  projectInstanceId: string;
  projectRevision: number;
  kind: ProjectMutationKind;
  affectedPaths: readonly JsonPointer[];
}): ProjectMutationPublication<StructurallyAdmittedAuthoringProject> {
  return Object.freeze({
    previousProject: input.previousProject,
    project: input.project,
    changeSet: Object.freeze({
      projectInstanceId: input.projectInstanceId,
      projectRevision: input.projectRevision,
      kind: input.kind,
      affectedPaths: canonicalMutationPaths(input.affectedPaths),
    }),
  });
}
