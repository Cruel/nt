import {
  getJsonAtPointer,
  hasJsonAtPointer,
  buildJsonPointer,
  type JsonPointer,
} from '@/project/json-pointer';
import { cloneJsonValue, jsonValuesEqual, type JsonValue } from '@/project/json-value';
import type { JsonPatchOperation } from '@/project/json-patch';
import { nativePathIsDirty, type NativeDirtyIndex } from '@/project/native-dirty-index';
import { resolveSaveUnitForResource, resolveSaveUnitForTab } from '@/project/save-unit-registry';
import type { SaveUnitDescriptor, SaveUnitId } from '@/project/save-unit-types';
import type { WorkbenchResource, WorkbenchTab } from './workbench-types';

export interface ResourceDirtyState {
  dirty: boolean;
  path: JsonPointer | null;
  paths: JsonPointer[];
  saveUnitId: SaveUnitId | null;
  currentExists: boolean;
  savedExists: boolean;
}

export interface TabDirtyState {
  dirty: boolean;
  persistentDirty: boolean;
  recoveryDirty: boolean;
  draftDirty: boolean;
  pendingInputDirty: boolean;
  resourcePath: JsonPointer | null;
  resourcePaths: JsonPointer[];
  saveUnitId: SaveUnitId | null;
}

export function jsonDeepEqual(left: JsonValue | undefined, right: JsonValue | undefined): boolean {
  return jsonValuesEqual(left, right);
}

export function resourcePathForDirtyCheck(resource?: WorkbenchResource): JsonPointer | null {
  if (!resource || !resource.collection || !resource.entityId) return null;
  if (resource.kind !== 'record' && resource.kind !== 'raw') return null;
  return buildJsonPointer([resource.collection, resource.entityId]);
}

function readOptionalJson(
  document: JsonValue | null,
  path: JsonPointer | null,
): { exists: boolean; value?: JsonValue } {
  if (!document || path === null || !hasJsonAtPointer(document, path)) return { exists: false };
  return { exists: true, value: getJsonAtPointer(document, path) };
}

export function getResourceDirtyState(
  resource: WorkbenchResource | undefined,
  currentDocument: JsonValue | null,
  savedDocument: JsonValue | null,
  editorType = 'placeholder-entity',
  nativeDirtyIndex: NativeDirtyIndex | null = null,
): ResourceDirtyState {
  const resolution = resolveSaveUnitForResource(resource, editorType, currentDocument);
  if (resolution.status !== 'savable') {
    return {
      dirty: false,
      path: null,
      paths: [],
      saveUnitId: null,
      currentExists: false,
      savedExists: false,
    };
  }
  return getSaveUnitDirtyState(
    resolution.descriptor,
    currentDocument,
    savedDocument,
    resourcePathForDirtyCheck(resource),
    nativeDirtyIndex,
  );
}

export function getSaveUnitDirtyState(
  descriptor: SaveUnitDescriptor,
  currentDocument: JsonValue | null,
  savedDocument: JsonValue | null,
  primaryPath: JsonPointer | null = null,
  nativeDirtyIndex: NativeDirtyIndex | null = null,
): ResourceDirtyState {
  const states = descriptor.ownedPaths.map((path) => ({
    path,
    current: readOptionalJson(currentDocument, path),
    saved: readOptionalJson(savedDocument, path),
  }));
  const first = states.find(({ path }) => path === primaryPath) ?? states[0];
  return {
    dirty: nativeDirtyIndex
      ? descriptor.ownedPaths.some((path) => nativePathIsDirty(nativeDirtyIndex, path))
      : states.some(
          ({ current, saved }) =>
            current.exists !== saved.exists || !jsonDeepEqual(current.value, saved.value),
        ),
    path: first?.path ?? null,
    paths: descriptor.ownedPaths,
    saveUnitId: descriptor.id,
    currentExists: first?.current.exists ?? false,
    savedExists: first?.saved.exists ?? false,
  };
}

export function getTabDirtyState(
  tab: WorkbenchTab,
  currentDocument: JsonValue | null,
  savedDocument: JsonValue | null,
  draftDirtyByTabId: Record<string, boolean>,
  pendingSaveUnitIds: ReadonlySet<SaveUnitId> = new Set(),
  recoveryDirtySaveUnitIds: ReadonlySet<SaveUnitId> = new Set(),
  unresolvedFieldSaveUnitIds: ReadonlySet<SaveUnitId> = new Set(),
  nativeDirtyIndex: NativeDirtyIndex | null = null,
): TabDirtyState {
  const resolution = resolveSaveUnitForTab(tab, currentDocument);
  const resource =
    resolution.status === 'savable'
      ? getSaveUnitDirtyState(
          resolution.descriptor,
          currentDocument,
          savedDocument,
          resourcePathForDirtyCheck(tab.resource),
          nativeDirtyIndex,
        )
      : {
          dirty: false,
          path: null,
          paths: [],
          saveUnitId: null,
          currentExists: false,
          savedExists: false,
        };
  const draftDirty =
    Boolean(draftDirtyByTabId[tab.id]) ||
    Boolean(resource.saveUnitId && unresolvedFieldSaveUnitIds.has(resource.saveUnitId));
  const recoveryDirty = Boolean(
    resource.saveUnitId && recoveryDirtySaveUnitIds.has(resource.saveUnitId),
  );
  const persistentDirty = resource.dirty || recoveryDirty || Boolean(tab.dirty);
  const pendingInputDirty = Boolean(
    resource.saveUnitId && pendingSaveUnitIds.has(resource.saveUnitId),
  );
  return {
    dirty: persistentDirty || draftDirty || pendingInputDirty,
    persistentDirty,
    recoveryDirty,
    draftDirty,
    pendingInputDirty,
    resourcePath: resource.path,
    resourcePaths: resource.paths,
    saveUnitId: resource.saveUnitId,
  };
}

export function restoreSaveUnitPatchesFromSaved(
  tab: WorkbenchTab,
  currentDocument: JsonValue | null,
  savedDocument: JsonValue | null,
  additionalOwnedPaths: readonly JsonPointer[] = [],
): JsonPatchOperation[] {
  const resolution = resolveSaveUnitForTab(tab, currentDocument);
  if (resolution.status !== 'savable' || !currentDocument) return [];
  const primaryPath = resourcePathForDirtyCheck(tab.resource);
  const restorePaths = [
    ...(primaryPath && resolution.descriptor.ownedPaths.includes(primaryPath) ? [primaryPath] : []),
    ...resolution.descriptor.ownedPaths.filter((path) => path !== primaryPath),
    ...additionalOwnedPaths,
  ].filter(
    (path, index, paths) =>
      paths.findIndex((candidate) => candidate === path || path.startsWith(`${candidate}/`)) ===
      index,
  );
  return restorePaths.flatMap((path) =>
    restorePathPatchesFromSaved(path, currentDocument, savedDocument),
  );
}

export function restorePathPatchesFromSaved(
  path: JsonPointer,
  currentDocument: JsonValue,
  savedDocument: JsonValue | null,
): JsonPatchOperation[] {
  const currentExists = hasJsonAtPointer(currentDocument, path);
  const savedExists = savedDocument ? hasJsonAtPointer(savedDocument, path) : false;
  if (!currentExists && !savedExists) return [];
  if (savedExists && savedDocument) {
    const savedValue = cloneJsonValue(getJsonAtPointer(savedDocument, path));
    return currentExists
      ? [{ op: 'replace', path, value: savedValue }]
      : [{ op: 'add', path, value: savedValue }];
  }
  return currentExists ? [{ op: 'remove', path }] : [];
}

export function restoreResourcePatchesFromSaved(
  resource: WorkbenchResource | undefined,
  currentDocument: JsonValue | null,
  savedDocument: JsonValue | null,
): JsonPatchOperation[] {
  const path = resourcePathForDirtyCheck(resource);
  if (!path || !currentDocument) return [];
  return restorePathPatchesFromSaved(path, currentDocument, savedDocument);
}
