import { useCommandStore } from '@/commands/command-store';
import { getJsonAtPointer, hasJsonAtPointer, parseJsonPointer } from '@/project/json-pointer';
import { applyJsonPatch, type JsonPatchOperation } from '@/project/json-patch';
import { diffJsonDocuments } from '@/project/project-external-reconciliation';
import { nativeExternalOwnerPath, nativeOwnerDiskPath } from '@/project/native-external-projection';
import { cloneJsonValue, jsonValuesEqual, toJsonValue, type JsonValue } from '@/project/json-value';
import {
  PROJECT_SETTINGS_SAVE_UNIT_ID,
  SAVE_UNIT_IDS,
  recordSaveUnitId,
  resolveSaveUnitForTab,
  speechSaveUnitId,
} from '@/project/save-unit-registry';
import { useProjectStore } from '@/project/project-store';
import { nativePathIsDirty } from '@/project/native-dirty-index';
import { useProjectSourceStore } from '@/project/project-source-store';
import { useDraftDirtyStore, serializeDraftDirtyState } from './draft-dirty-store';
import { serializePendingInputs, usePendingInputStore } from './pending-input-store';
import { useBottomPanelStore } from './bottom-panel-store';
import { useLocalEditorSessionStore } from './local-editor-session-store';
import { useProjectExplorerStore } from '../workspace/project-explorer-store';
import { createInitialWorkbenchState } from './workbench-model';
import { useWorkbenchStore } from './workbench-store';
import {
  restoreSerializedWorkbenchTabStates,
  serializeWorkbenchTabStates,
} from './workbench-tab-state';
import {
  emptyEditorProjectState,
  isTrackedEditorProjectStatePath,
  parseEditorProjectState,
  type EditorProjectState,
  type EditorRecoveryExternalConflict,
  type EditorRecoveryPatch,
  type EditorRecoverySaveUnit,
  type EditorRecoveryState,
} from '../../shared/project-schema/editor-project-state';
type AuthoringEnumRepair = never;
import { isAuthoringCollectionKey } from '../../shared/project-schema/authoring-collections';
import type { NativeRecoveredInvalidDrafts } from '../../shared/editor-tooling';
import {
  createProjectValidationDiagnostic,
  type ProjectValidationDiagnostic,
} from '../../shared/project-schema/project-diagnostic-projection';

interface RecoveryContext {
  editorState: EditorProjectState;
  repairs: AuthoringEnumRepair[];
}

export interface ReconstructedEditorProject {
  savedDocument: JsonValue;
  workingDocument: JsonValue;
  editorState: EditorProjectState;
  diagnostics: ProjectValidationDiagnostic[];
}

export interface ReconstructEditorProjectOptions {
  currentFileRevisions?: Readonly<Record<string, `xxh3-128:${string}` | 'absent'>>;
}

let recoveryContext: RecoveryContext = {
  editorState: emptyEditorProjectState(),
  repairs: [],
};

function cloneSerializable<T>(value: T): T {
  return JSON.parse(JSON.stringify(value)) as T;
}

function isObject(value: JsonValue): value is { [key: string]: JsonValue } {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function contentSaveUnitForPath(path: string): string {
  const segments = parseJsonPointer(path);
  const root = segments[0] ?? '';
  if (['project', 'settings', 'bootstrapModule', 'entrypoint'].includes(root))
    return PROJECT_SETTINGS_SAVE_UNIT_ID;
  if (root === 'properties') return 'project:properties';
  if (root === 'localization') return SAVE_UNIT_IDS.localization;
  if (root === 'speech' && segments[1]) return speechSaveUnitId(segments[1]);
  if (root === 'editor') {
    if (segments[1] === 'chapters') return SAVE_UNIT_IDS.projectChapters;
    if (segments[1] === 'tags') return SAVE_UNIT_IDS.projectTags;
    if (segments[1] === 'recordMetadata' && segments[2])
      return segments[3] ? recordSaveUnitId(segments[2], segments[3]) : `collection:${segments[2]}`;
    return `project:path:${segments.slice(0, 2).join(':')}`;
  }
  if (isAuthoringCollectionKey(root))
    return segments[1] ? recordSaveUnitId(root, segments[1]) : `collection:${root}`;
  return `project:path:${root || 'root'}`;
}

function manualSaveUnitForHistoryPath(originSaveUnitId: string, path: string): string {
  if (originSaveUnitId.startsWith('workflow:')) return originSaveUnitId;
  const segments = parseJsonPointer(path);
  const recordMatch = originSaveUnitId.match(/^record:([^:]+):(.+)$/);
  if (recordMatch) {
    const [, collection, entityId] = recordMatch;
    if (
      (segments[0] === collection && segments[1] === entityId) ||
      (segments[0] === 'editor' &&
        segments[1] === 'recordMetadata' &&
        segments[2] === collection &&
        segments[3] === entityId)
    )
      return originSaveUnitId;
  }
  if (
    originSaveUnitId === SAVE_UNIT_IDS.platformExportProfiles &&
    segments[0] === 'settings' &&
    segments[1] === 'platformExport'
  )
    return originSaveUnitId;

  const collectionMatch = originSaveUnitId.match(/^collection:([^:]+)$/);
  if (collectionMatch) {
    const collection = collectionMatch[1]!;
    if (
      segments[0] === collection ||
      (segments[0] === 'editor' && segments[1] === 'recordMetadata' && segments[2] === collection)
    )
      return originSaveUnitId;
  }
  const mapped = contentSaveUnitForPath(path);
  return mapped.startsWith('project:path:') ? originSaveUnitId : mapped;
}

function recoveryApplyDiagnostic(saveUnitId: string, message: string): ProjectValidationDiagnostic {
  const escaped = saveUnitId.replaceAll('~', '~0').replaceAll('/', '~1');
  const path = `/editor/recovery/saveUnitsById/${escaped}`;
  return createProjectValidationDiagnostic({
    code: 'editor.recovery.patch.failed',
    severity: 'warning',
    category: 'Project recovery',
    path,
    message,
    boundaries: ['authoring'],
    ownerPaths: [path],
  });
}

function staleRecoveryDiagnostic(paths: readonly string[]): ProjectValidationDiagnostic {
  const path = paths[0] ?? '/';
  return createProjectValidationDiagnostic({
    code: 'editor.recovery.baseline-changed',
    severity: 'warning',
    category: 'Project recovery',
    path,
    message:
      'Recovered unsaved edits were created against older source bytes. Choose Use Disk or Keep Mine before saving the affected item.',
    boundaries: ['authoring'],
    ownerPaths: paths.length > 0 ? [...paths] : ['/'],
  });
}

function mergeContentAndEditorState(
  content: JsonValue,
  editorState: EditorProjectState,
): JsonValue {
  const cloned = cloneJsonValue(content);
  if (!isObject(cloned)) return cloned;
  return { ...cloned, editor: cloneSerializable(editorState) as JsonValue };
}

export function reconstructEditorProject(
  savedContentProject: JsonValue,
  decodedContentProject: JsonValue,
  editorState: EditorProjectState,
  repairs: readonly AuthoringEnumRepair[],
  options: ReconstructEditorProjectOptions = {},
): ReconstructedEditorProject {
  let savedDocument = mergeContentAndEditorState(savedContentProject, editorState);
  let workingDocument = mergeContentAndEditorState(decodedContentProject, editorState);
  const diagnostics: ProjectValidationDiagnostic[] = [];
  const entries = Object.entries(editorState.recovery.saveUnitsById).sort(
    ([leftId, left], [rightId, right]) =>
      left.sequence - right.sequence || leftId.localeCompare(rightId),
  );
  const appliedSaveUnitIds = new Set<string>();
  for (const [saveUnitId, entry] of entries) {
    try {
      workingDocument = applyJsonPatch(
        workingDocument,
        entry.patches as JsonPatchOperation[],
      ).document;
      appliedSaveUnitIds.add(saveUnitId);
    } catch (error) {
      diagnostics.push(
        recoveryApplyDiagnostic(
          saveUnitId,
          error instanceof Error ? error.message : 'Recovery patch could not be applied.',
        ),
      );
    }
  }

  const effectiveRecovery = cloneSerializable(editorState.recovery);
  const stalePaths = new Set<string>();
  for (const [saveUnitId, entry] of Object.entries(effectiveRecovery.saveUnitsById)) {
    if (!appliedSaveUnitIds.has(saveUnitId) || entry.patches.length === 0 || entry.externalConflict)
      continue;
    const baselineEntries = Object.entries(entry.baselineFileRevisions ?? {});
    const baselineChanged = baselineEntries.some(
      ([file, revision]) => (options.currentFileRevisions?.[file] ?? 'absent') !== revision,
    );
    if (baselineChanged) {
      const paths = canonicalRecoveryRoots([
        ...entry.affectedPaths,
        ...entry.patches.map((patch) => patch.path),
      ]);
      if (paths.length === 0) continue;
      paths.forEach((path) => stalePaths.add(path));
      const baseValueByPath: EditorRecoveryExternalConflict['baseValueByPath'] = {};
      const localValueByPath: EditorRecoveryExternalConflict['localValueByPath'] = {};
      const externalValueByPath: EditorRecoveryExternalConflict['externalValueByPath'] = {};
      for (const path of paths) {
        const disk = readOptional(savedDocument, path);
        const local = readOptional(workingDocument, path);
        baseValueByPath[path] = disk.exists
          ? { exists: true, value: disk.value }
          : { exists: false };
        externalValueByPath[path] = disk.exists
          ? { exists: true, value: disk.value }
          : { exists: false };
        localValueByPath[path] = local.exists
          ? { exists: true, value: local.value }
          : { exists: false };
      }
      entry.externalConflict = {
        baseValueByPath,
        localValueByPath,
        externalValueByPath,
        conflictingPaths: paths,
        externalFileRevisions: Object.fromEntries(
          baselineEntries.map(([file]) => [file, options.currentFileRevisions?.[file] ?? 'absent']),
        ),
      };
    }
  }
  if (stalePaths.size > 0) diagnostics.push(staleRecoveryDiagnostic([...stalePaths].sort()));

  const effectiveEditorState: EditorProjectState = {
    ...editorState,
    recovery: effectiveRecovery,
  };
  const savedTracked = parseEditorProjectState(
    isObject(savedDocument) ? savedDocument.editor : undefined,
  );
  const workingTracked = parseEditorProjectState(
    isObject(workingDocument) ? workingDocument.editor : undefined,
  );
  const savedEditorState: EditorProjectState = {
    ...effectiveEditorState,
    chapters: savedTracked.chapters,
    tags: savedTracked.tags,
    recordMetadata: savedTracked.recordMetadata,
  };
  const workingEditorState: EditorProjectState = {
    ...effectiveEditorState,
    chapters: workingTracked.chapters,
    tags: workingTracked.tags,
    recordMetadata: workingTracked.recordMetadata,
  };
  savedDocument = mergeContentAndEditorState(savedDocument, savedEditorState);
  workingDocument = mergeContentAndEditorState(workingDocument, workingEditorState);
  recoveryContext = {
    editorState: cloneSerializable(workingEditorState),
    repairs: [...repairs],
  };
  usePendingInputStore.getState().hydratePendingInputs(effectiveRecovery);
  return { savedDocument, workingDocument, editorState: workingEditorState, diagnostics };
}

/** The native journal, not a potentially older renderer metadata debounce, is
 * authoritative for recovered content. Rebuild UI Save-unit attribution from
 * that content while retaining independently persisted pending input. */
export function adoptNativeRecoveredProject(
  reconstructed: ReconstructedEditorProject,
  nativeContent: JsonValue,
  nativeConflicts: Record<string, { paths: string[]; revision: string }> = {},
  invalidDrafts: NativeRecoveredInvalidDrafts = {},
): ReconstructedEditorProject {
  const saved = reconstructed.savedDocument;
  // A saved/normalized baseline can have defaults that are absent from the
  // native source (e.g. Room description.markup). Replaying source-diff 'add'
  // commands onto that baseline is unsafe: it can fail on existing defaults or
  // silently change the user's draft. The native working snapshot already has
  // the exact effective source. Publish it only to the editable renderer view;
  // native authority still owns every Save, validation and recovery checkpoint.
  let visibleContent = nativeContent;
  for (const [owner, source] of Object.entries(invalidDrafts)) {
    const [collection, id, extra] = owner.split('/');
    if (
      extra ||
      !collection ||
      !id ||
      !isAuthoringCollectionKey(collection) ||
      !/^[A-Za-z0-9_-]+$/u.test(id) ||
      !source ||
      typeof source !== 'object' ||
      Array.isArray(source)
    )
      // An unrenderable invalid source stays safely in the native journal;
      // never turn its projection into a second Project admission failure.
      continue;
    const ownerPath = `/${collection}/${id}`;
    const operation: JsonPatchOperation = {
      op: hasJsonAtPointer(visibleContent, ownerPath) ? 'replace' : 'add',
      path: ownerPath,
      value: toJsonValue(source),
    };
    visibleContent = applyJsonPatch(visibleContent, [operation]).document;
  }
  const nativeTracked = parseEditorProjectState(
    isObject(visibleContent) ? visibleContent.editor : undefined,
  );
  const recovery = reconstructed.editorState.recovery;
  const workingState = {
    ...reconstructed.editorState,
    chapters: nativeTracked.chapters,
    tags: nativeTracked.tags,
    recordMetadata: nativeTracked.recordMetadata,
  };
  const working = mergeContentAndEditorState(visibleContent, workingState);
  const entries: EditorRecoveryState['saveUnitsById'] = {};
  for (const [id, entry] of Object.entries(recovery.saveUnitsById)) {
    if (Object.keys(entry.pendingRawInputByPath).length || entry.externalConflict)
      entries[id] = { ...entry, patches: [], affectedPaths: [] };
  }
  let sequence = recovery.sequence;
  for (const patch of diffJsonDocuments(saved, working)) {
    if (patch.path.startsWith('/editor/') && !isTrackedEditorProjectStatePath(patch.path)) continue;
    const previous = Object.entries(recovery.saveUnitsById).find(([, entry]) =>
      entry.affectedPaths.some((path) => recoveryPathsOverlap(path, patch.path)),
    );
    const saveUnitId = previous?.[0] ?? contentSaveUnitForPath(patch.path);
    const entry = entries[saveUnitId] ?? {
      sequence: ++sequence,
      patches: [],
      affectedPaths: [],
      pendingRawInputByPath: {},
      atomicTransactionGroupIds: previous?.[1].atomicTransactionGroupIds ?? [],
      baselineFileRevisions: previous?.[1].baselineFileRevisions ?? {},
      ...(previous?.[1].externalConflict ? { externalConflict: previous[1].externalConflict } : {}),
    };
    entry.patches.push(patch);
    entry.affectedPaths.push(patch.path);
    entries[saveUnitId] = entry;
  }
  for (const [owner, conflict] of Object.entries(nativeConflicts)) {
    const prefix = nativeExternalOwnerPath(owner);
    const file = nativeOwnerDiskPath(owner);
    for (const relative of conflict.paths) {
      const path = relative === '/' ? prefix || '/' : `${prefix}${relative}`;
      const unit =
        Object.keys(entries).find((id) =>
          entries[id]?.affectedPaths.some((affected) => recoveryPathsOverlap(affected, path)),
        ) ?? contentSaveUnitForPath(path);
      const entry = entries[unit] ?? {
        sequence: ++sequence,
        patches: [],
        affectedPaths: [],
        pendingRawInputByPath: {},
        atomicTransactionGroupIds: [],
      };
      const previous = entry.externalConflict;
      const disk = readOptional(saved, path);
      const local = readOptional(working, path);
      entry.externalConflict = {
        baseValueByPath: { ...previous?.baseValueByPath, [path]: disk },
        externalValueByPath: { ...previous?.externalValueByPath, [path]: disk },
        localValueByPath: { ...previous?.localValueByPath, [path]: local },
        conflictingPaths: [...new Set([...(previous?.conflictingPaths ?? []), path])].sort(),
        externalFileRevisions: {
          ...previous?.externalFileRevisions,
          [file]: conflict.revision as `xxh3-128:${string}` | 'absent',
        },
      };
      if (!entry.affectedPaths.includes(path)) entry.affectedPaths.push(path);
      entries[unit] = entry;
    }
  }
  const editorState: EditorProjectState = {
    ...workingState,
    recovery: { sequence, saveUnitsById: entries },
  };
  const savedState: EditorProjectState = {
    ...editorState,
    chapters: parseEditorProjectState(isObject(saved) ? saved.editor : undefined).chapters,
    tags: parseEditorProjectState(isObject(saved) ? saved.editor : undefined).tags,
    recordMetadata: parseEditorProjectState(isObject(saved) ? saved.editor : undefined)
      .recordMetadata,
  };
  recoveryContext = { editorState: cloneSerializable(editorState), repairs: [] };
  usePendingInputStore.getState().hydratePendingInputs(editorState.recovery);
  return {
    savedDocument: mergeContentAndEditorState(saved, savedState),
    workingDocument: mergeContentAndEditorState(visibleContent, editorState),
    editorState,
    diagnostics: reconstructed.diagnostics.filter(
      (entry) =>
        entry.code !== 'editor.recovery.patch.failed' &&
        entry.code !== 'editor.recovery.baseline-changed',
    ),
  };
}

function readOptional(document: JsonValue, path: string) {
  if (!hasJsonAtPointer(document, path)) return { exists: false as const };
  return { exists: true as const, value: cloneJsonValue(getJsonAtPointer(document, path)) };
}

function patchForPath(
  saved: JsonValue,
  current: JsonValue,
  path: string,
): EditorRecoveryPatch | null {
  const before = readOptional(saved, path);
  const after = readOptional(current, path);
  if (!before.exists && !after.exists) return null;
  if (before.exists && after.exists && jsonValuesEqual(before.value, after.value)) return null;
  if (!after.exists) return { op: 'remove', path };
  if (!before.exists) return { op: 'add', path, value: after.value };
  return { op: 'replace', path, value: after.value };
}

function recoveryPathsOverlap(left: string, right: string): boolean {
  return left === right || left.startsWith(`${right}/`) || right.startsWith(`${left}/`);
}

function canonicalRecoveryRoots(paths: readonly string[]): string[] {
  const canonical = [...new Set(paths)]
    .filter(
      (path) =>
        path.startsWith('/') &&
        path !== '/editor' &&
        (!path.startsWith('/editor/') || isTrackedEditorProjectStatePath(path)),
    )
    .sort((left, right) => left.length - right.length || left.localeCompare(right));
  const roots: string[] = [];
  for (const path of canonical) {
    if (roots.some((root) => path === root || path.startsWith(`${root}/`))) continue;
    roots.push(path);
  }
  return roots;
}

type AtomicGroupPaths = Map<string, Set<string>>;

/** Atomic groups whose effect the files contain. History alone cannot tell: a saved group no longer
 * binds later edits of its units, and an undone one still has to be saved as a whole. */
let savedAtomicGroups: { projectInstanceId: string | null; groups: Map<string, AtomicGroupPaths> } =
  { projectInstanceId: null, groups: new Map() };

function currentSavedAtomicGroups(): ReadonlyMap<string, AtomicGroupPaths> {
  const { projectInstanceId } = useProjectStore.getState();
  if (savedAtomicGroups.projectInstanceId !== projectInstanceId)
    savedAtomicGroups = { projectInstanceId, groups: new Map() };
  return savedAtomicGroups.groups;
}

function appliedAtomicGroups(): Map<string, AtomicGroupPaths> {
  const { history } = useCommandStore.getState();
  const result = new Map<string, AtomicGroupPaths>();
  for (const entry of history.entries.slice(0, history.cursor + 1)) {
    if (!entry.atomicTransactionGroupId || entry.persistencePolicy === 'auto-commit') continue;
    const units = result.get(entry.atomicTransactionGroupId) ?? new Map<string, Set<string>>();
    for (const path of entry.affectedPaths) {
      const unit = manualSaveUnitForHistoryPath(entry.originSaveUnitId, path);
      units.set(unit, (units.get(unit) ?? new Set<string>()).add(path));
    }
    result.set(entry.atomicTransactionGroupId, units);
  }
  return result;
}

/** Record which atomic groups the files now contain. Call when a Save of these units succeeded. */
export function acknowledgeSavedHistory(saveUnitIds: ReadonlySet<string>): void {
  const applied = appliedAtomicGroups();
  const groups = new Map(currentSavedAtomicGroups());
  const selected = (units: AtomicGroupPaths) => [...units.keys()].some((id) => saveUnitIds.has(id));
  for (const [groupId, units] of groups)
    if (!applied.has(groupId) && selected(units)) groups.delete(groupId);
  for (const [groupId, units] of applied) if (selected(units)) groups.set(groupId, units);
  savedAtomicGroups = { projectInstanceId: savedAtomicGroups.projectInstanceId, groups };
}

function buildRecoveryEntries(): EditorProjectState['recovery'] {
  const projectState = useProjectStore.getState();
  const current = projectState.document;
  const saved = projectState.savedDocument;
  if (!current || !saved) return { sequence: 0, saveUnitsById: {} };

  const pathsByUnit = new Map<string, Set<string>>();
  const atomicGroupsByUnit = new Map<string, Set<string>>();
  const sequenceByUnit = new Map<string, number>();
  let sequence = recoveryContext.editorState.recovery.sequence;
  for (const [saveUnitId, entry] of Object.entries(
    recoveryContext.editorState.recovery.saveUnitsById,
  )) {
    pathsByUnit.set(saveUnitId, new Set(entry.affectedPaths));
    atomicGroupsByUnit.set(saveUnitId, new Set(entry.atomicTransactionGroupIds));
    sequenceByUnit.set(saveUnitId, entry.sequence);
    sequence = Math.max(sequence, entry.sequence);
  }

  const pendingInputsBySaveUnitId = serializePendingInputs(usePendingInputStore.getState());
  for (const [saveUnitId, pendingByPath] of Object.entries(pendingInputsBySaveUnitId)) {
    const paths = pathsByUnit.get(saveUnitId) ?? new Set<string>();
    for (const path of Object.keys(pendingByPath)) paths.add(path);
    pathsByUnit.set(saveUnitId, paths);
    if (!sequenceByUnit.has(saveUnitId)) sequenceByUnit.set(saveUnitId, ++sequence);
  }

  const history = useCommandStore.getState().history;
  const savedGroups = currentSavedAtomicGroups();
  const autoCommitOwnedPaths = new Set<string>();
  for (const [index, entry] of history.entries.slice(0, history.cursor + 1).entries()) {
    // Auto-commit history is already reflected in savedDocument once persistence succeeds.
    // If an auto-commit is intentionally converted to manual save, command-store rewrites its
    // persistencePolicy before recovery is serialized, so only those converted entries belong here.
    if (entry.persistencePolicy === 'auto-commit') {
      entry.affectedPaths.forEach((path) => autoCommitOwnedPaths.add(path));
      continue;
    }
    const attributedSaveUnitIds = new Set<string>();
    for (const path of entry.affectedPaths) {
      const saveUnitId = manualSaveUnitForHistoryPath(entry.originSaveUnitId, path);
      const paths = pathsByUnit.get(saveUnitId) ?? new Set<string>();
      paths.add(path);
      pathsByUnit.set(saveUnitId, paths);
      attributedSaveUnitIds.add(saveUnitId);
    }
    for (const saveUnitId of attributedSaveUnitIds) {
      if (entry.atomicTransactionGroupId && !savedGroups.has(entry.atomicTransactionGroupId)) {
        const groups = atomicGroupsByUnit.get(saveUnitId) ?? new Set<string>();
        groups.add(entry.atomicTransactionGroupId);
        atomicGroupsByUnit.set(saveUnitId, groups);
      }
      sequenceByUnit.set(
        saveUnitId,
        Math.max(sequenceByUnit.get(saveUnitId) ?? 0, sequence + index + 1),
      );
    }
  }
  sequence += Math.max(0, history.cursor + 1);
  const applied = appliedAtomicGroups();
  for (const [groupId, unitPaths] of savedGroups) {
    if (applied.has(groupId)) continue;
    // Undone after its Save, so the files still hold the whole group and it must revert together.
    for (const [saveUnitId, paths] of unitPaths) {
      const owned = pathsByUnit.get(saveUnitId) ?? new Set<string>();
      for (const path of paths) owned.add(path);
      pathsByUnit.set(saveUnitId, owned);
      const groups = atomicGroupsByUnit.get(saveUnitId) ?? new Set<string>();
      groups.add(groupId);
      atomicGroupsByUnit.set(saveUnitId, groups);
    }
  }

  const workbench = useWorkbenchStore.getState();
  for (const tab of Object.values(workbench.tabsById)) {
    const resolution = resolveSaveUnitForTab(tab, current);
    if (resolution.status !== 'savable') continue;
    const paths = pathsByUnit.get(resolution.descriptor.id) ?? new Set<string>();
    for (const path of resolution.descriptor.ownedPaths) {
      const ownedByAnotherUnit = [...pathsByUnit.entries()].some(
        ([saveUnitId, ownedPaths]) =>
          saveUnitId !== resolution.descriptor.id &&
          [...ownedPaths].some((ownedPath) => recoveryPathsOverlap(path, ownedPath)),
      );
      const ownedByAutoCommit = [...autoCommitOwnedPaths].some((ownedPath) =>
        recoveryPathsOverlap(path, ownedPath),
      );
      if (!ownedByAnotherUnit && !ownedByAutoCommit) paths.add(path);
    }
    if (paths.size > 0) pathsByUnit.set(resolution.descriptor.id, paths);
  }

  const saveUnitsById: Record<string, EditorRecoverySaveUnit> = {};
  for (const [saveUnitId, affectedPathSet] of [...pathsByUnit.entries()].sort(([a], [b]) =>
    a.localeCompare(b),
  )) {
    const affectedPaths = [...affectedPathSet]
      .filter(
        (path) =>
          path.startsWith('/') &&
          path !== '/editor' &&
          (!path.startsWith('/editor/') || isTrackedEditorProjectStatePath(path)),
      )
      .sort();
    const patches = canonicalRecoveryRoots(affectedPaths)
      .map((path) => patchForPath(saved, current, path))
      .filter((patch): patch is EditorRecoveryPatch => patch !== null);
    const pendingRawInputByPath = pendingInputsBySaveUnitId[saveUnitId] ?? {};
    if (patches.length === 0 && Object.keys(pendingRawInputByPath).length === 0) continue;
    saveUnitsById[saveUnitId] = {
      sequence: sequenceByUnit.get(saveUnitId) ?? ++sequence,
      patches,
      affectedPaths,
      pendingRawInputByPath,
      atomicTransactionGroupIds: [...(atomicGroupsByUnit.get(saveUnitId) ?? [])].sort(),
      baselineFileRevisions: {
        ...recoveryContext.editorState.recovery.saveUnitsById[saveUnitId]?.baselineFileRevisions,
      },
      ...(recoveryContext.editorState.recovery.saveUnitsById[saveUnitId]?.externalConflict
        ? {
            externalConflict:
              recoveryContext.editorState.recovery.saveUnitsById[saveUnitId]!.externalConflict,
          }
        : {}),
    };
  }
  return { sequence, saveUnitsById };
}

export function buildCurrentEditorRecoveryState(): EditorRecoveryState {
  return buildRecoveryEntries();
}

/** Lightweight attribution only. Do not clone dirty recovery patch values
 * merely to display tab indicators or classify an Instance's Save unit. */
export function currentRecoveryDirtyPathsBySaveUnit(): Map<string, Set<string>> {
  const projectState = useProjectStore.getState();
  const current = projectState.document;
  const saved = projectState.savedDocument;
  if (!current || !saved) return new Map();

  const dirty = new Map<string, Set<string>>();
  const markIfChanged = (saveUnitId: string, path: string) => {
    if (
      projectState.nativeDirtyIndex
        ? nativePathIsDirty(projectState.nativeDirtyIndex, path)
        : patchForPath(saved, current, path)
    ) {
      const paths = dirty.get(saveUnitId) ?? new Set<string>();
      paths.add(path);
      dirty.set(saveUnitId, paths);
    }
  };

  for (const [saveUnitId, entry] of Object.entries(
    recoveryContext.editorState.recovery.saveUnitsById,
  )) {
    for (const path of entry.affectedPaths) markIfChanged(saveUnitId, path);
  }

  const history = useCommandStore.getState().history;
  for (const entry of history.entries.slice(0, history.cursor + 1)) {
    if (entry.persistencePolicy === 'auto-commit') continue;
    for (const path of entry.affectedPaths) {
      markIfChanged(manualSaveUnitForHistoryPath(entry.originSaveUnitId, path), path);
    }
  }

  return dirty;
}

export function currentRecoveryDirtySaveUnitIds(): Set<string> {
  return new Set(currentRecoveryDirtyPathsBySaveUnit().keys());
}

const noCrossOwnerDirtyUnits: ReadonlySet<string> = new Set();

/** Native paths already cover every static tab descriptor. Only exact
 * Interactable Instances have dynamic cross-owner attribution; do not walk
 * the recovery journal or command history for ordinary record edits. */
export function currentTabRecoveryDirtySaveUnitIds(): ReadonlySet<string> {
  const index = useProjectStore.getState().nativeDirtyIndex;
  if (!index) return currentRecoveryDirtySaveUnitIds();
  if (!index.instancePaths.size) return noCrossOwnerDirtyUnits;
  return new Set(
    [...currentRecoveryDirtyPathsBySaveUnit()]
      .filter(([, paths]) =>
        [...paths].some(
          (path) => path === '/interactableInstances' || path.startsWith('/interactableInstances/'),
        ),
      )
      .map(([id]) => id),
  );
}

export function buildEditorProjectStateSnapshot(
  options: { includeRecovery?: boolean } = {},
): EditorProjectState {
  const workbench = useWorkbenchStore.getState().serializeProjectWorkbench();
  const draftsByKey = serializeDraftDirtyState(useDraftDirtyStore.getState());
  const explorerStore = useProjectExplorerStore.getState();
  const currentEditorState = editorProjectStateFromProject(useProjectStore.getState().document);
  const tabStatesById = serializeWorkbenchTabStates(Object.keys(workbench?.tabsById ?? {}));
  const sourceState = useProjectSourceStore.getState();
  const sourceRecoveryById = Object.fromEntries(
    Object.entries(sourceState.buffersById).flatMap(([sourceId, buffer]) => {
      if (!buffer.dirty) return [];
      const file = sourceState.files.find((candidate) => candidate.id === sourceId);
      if (!file) return [];
      return [
        [
          sourceId,
          {
            file: {
              id: file.id,
              displayPath: file.displayPath,
              projectRelativePath: file.projectRelativePath,
              kind: file.kind,
            },
            text: buffer.text,
            baseText: buffer.baseText,
            baseContentHash: buffer.baseContentHash,
          },
        ] as const,
      ];
    }),
  );
  return {
    ...emptyEditorProjectState(),
    recovery:
      options.includeRecovery === false
        ? { sequence: 0, saveUnitsById: {} }
        : buildRecoveryEntries(),
    sourceRecoveryById,
    previewLocale: currentEditorState.previewLocale,
    ...((currentEditorState.lastSuccessfulPlatformExportIdentity ??
    recoveryContext.editorState.lastSuccessfulPlatformExportIdentity)
      ? {
          lastSuccessfulPlatformExportIdentity:
            currentEditorState.lastSuccessfulPlatformExportIdentity ??
            recoveryContext.editorState.lastSuccessfulPlatformExportIdentity,
        }
      : {}),
    workbench: workbench ?? undefined,
    explorer: explorerStore.serializeExplorer(),
    chapters: explorerStore.serializeChapters(),
    tags: currentEditorState.tags,
    recordMetadata: currentEditorState.recordMetadata,
    bottomPanel: useBottomPanelStore.getState().serialize(),
    tabStatesById,
    draftsByKey,
  };
}

export function mergeEditorProjectState(
  project: JsonValue,
  editorState: EditorProjectState,
): JsonValue {
  return mergeContentAndEditorState(project, editorState);
}

export function editorProjectStateFromProject(project: unknown): EditorProjectState {
  if (typeof project !== 'object' || project === null || Array.isArray(project))
    return emptyEditorProjectState();
  return parseEditorProjectState((project as Record<string, unknown>).editor);
}

export function setLoadedEditorProjectState(
  editorState: EditorProjectState,
  repairs: readonly AuthoringEnumRepair[] = [],
) {
  recoveryContext = { editorState: cloneSerializable(editorState), repairs: [...repairs] };
  usePendingInputStore.getState().hydratePendingInputs(editorState.recovery);
}

export function discardLoadedRecoverySaveUnits(saveUnitIds: Iterable<string>) {
  const discarded = new Set(saveUnitIds);
  if (discarded.size === 0) return;
  for (const saveUnitId of discarded)
    usePendingInputStore.getState().clearPendingInputsForSaveUnit(saveUnitId);
  recoveryContext = {
    ...recoveryContext,
    editorState: {
      ...recoveryContext.editorState,
      recovery: {
        ...recoveryContext.editorState.recovery,
        saveUnitsById: Object.fromEntries(
          Object.entries(recoveryContext.editorState.recovery.saveUnitsById).filter(
            ([saveUnitId]) => !discarded.has(saveUnitId),
          ),
        ),
      },
    },
  };
}

export function markEditorRecoveryCommitted() {
  usePendingInputStore.getState().resetPendingInputs();
  recoveryContext = {
    editorState: {
      ...recoveryContext.editorState,
      recovery: { sequence: 0, saveUnitsById: {} },
    },
    repairs: [],
  };
}

export function saveLocalEditorSessionSnapshot(projectFilePath: string | null) {
  useLocalEditorSessionStore
    .getState()
    .saveShellWorkbench(projectFilePath, useWorkbenchStore.getState().serializeShellWorkbench());
}

export function clearLocalEditorSessionSnapshot() {
  useLocalEditorSessionStore.getState().clearShellWorkbench();
}

export function restoreNoProjectEditorSession() {
  const localShellSession = useLocalEditorSessionStore.getState().shellSession;
  if (localShellSession?.projectFilePath !== null) return;
  useWorkbenchStore
    .getState()
    .restoreShellWorkbench(localShellSession.shellWorkbench, {}, createInitialWorkbenchState());
}

export function restoreEditorProjectState(
  project: JsonValue,
  projectFilePath: string | null,
  editorStateOverride?: EditorProjectState,
) {
  const editorState = editorStateOverride ?? editorProjectStateFromProject(project);
  usePendingInputStore.getState().hydratePendingInputs(editorState.recovery);
  const projectWorkbench = useWorkbenchStore
    .getState()
    .restoreProjectWorkbench(editorState.workbench, project);
  useProjectExplorerStore.getState().hydrate(editorState.explorer, editorState.chapters);
  useBottomPanelStore.getState().hydrate(editorState.bottomPanel);
  useDraftDirtyStore.getState().restoreSerializedDrafts(editorState.draftsByKey ?? {});
  const localShellSession = useLocalEditorSessionStore.getState().shellSession;
  if (localShellSession?.projectFilePath === projectFilePath) {
    useWorkbenchStore
      .getState()
      .restoreShellWorkbench(localShellSession.shellWorkbench, project, projectWorkbench);
  }
  const restoredWorkbench = useWorkbenchStore.getState();
  restoreSerializedWorkbenchTabStates(
    Object.fromEntries(
      Object.entries(editorState.tabStatesById ?? {}).filter(
        ([tabId]) => !!restoredWorkbench.tabsById[tabId],
      ),
    ),
  );
}
