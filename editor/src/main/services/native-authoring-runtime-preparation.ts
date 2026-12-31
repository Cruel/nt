import {
  AUTHORING_PROJECT_SCHEMA,
  authoringCollectionKeys,
} from '../../shared/project-schema/authoring-collections';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import { emptyEditorProjectState } from '../../shared/project-schema/editor-project-state';
import type { NativeAuthoringPreparation } from './native-authoring-worker-contract';

/** Consume every effective native owner without TypeScript schema validation
 * or normalization. The addon owns canonical Project and record semantics;
 * this host boundary only checks transport shape and supplies editor-only
 * local view defaults not stored in tracked editor.yaml. */
export function projectFromNativeCompletePreparation(
  prepared: NativeAuthoringPreparation,
): AuthoringProject {
  if (
    !prepared.accepted ||
    !prepared.completeProject ||
    typeof prepared.completeProject !== 'object' ||
    Array.isArray(prepared.completeProject)
  )
    throw new Error(prepared.error || 'Native complete working Project was not available.');
  const raw = prepared.completeProject as Record<string, unknown>;
  const isObject = (value: unknown): value is Record<string, unknown> =>
    value !== null && typeof value === 'object' && !Array.isArray(value);
  const project = raw.project;
  if (
    raw.schema !== AUTHORING_PROJECT_SCHEMA ||
    !isObject(project) ||
    typeof project.id !== 'string' ||
    typeof project.name !== 'string' ||
    !isObject(raw.settings) ||
    !isObject(raw.export) ||
    !isObject(raw.bootstrapModule) ||
    !Object.hasOwn(raw, 'undefinedInteractionProgram') ||
    !Object.hasOwn(raw, 'entrypoint') ||
    !isObject(raw.prefetchHints) ||
    !isObject(raw.traits) ||
    !isObject(raw.localization) ||
    !Array.isArray(raw.inventories) ||
    !isObject(raw.interactableInstances) ||
    (raw.editor !== undefined && !isObject(raw.editor))
  )
    throw new Error('Native complete Project returned an invalid transport shape.');
  const candidate: Record<string, unknown> = {
    ...raw,
    editor: {
      ...emptyEditorProjectState(),
      ...(raw.editor && typeof raw.editor === 'object' && !Array.isArray(raw.editor)
        ? raw.editor
        : {}),
    },
  };
  for (const family of [...authoringCollectionKeys, 'speech']) {
    if (!(family in candidate)) candidate[family] = {};
    else if (!isObject(candidate[family]))
      throw new Error(`Native complete Project returned malformed ${family} transport.`);
  }
  // Only missing empty collection containers are a wire-format adaptation.
  // Do not invoke Zod or rewrite native record data: C++ generated contracts
  // own all authored schema defaults and semantic checks.
  return candidate as unknown as AuthoringProject;
}
