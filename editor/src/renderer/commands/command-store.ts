import {
  currentAuthoringDeletionGraphSnapshot,
  currentAuthoringGraphSnapshot,
  isAuthoringDependencyGraphServiceStarted,
} from '@/project/authoring-dependency-graph-runtime';
import { applyJsonPatch, type JsonPatchOperation } from '@/project/json-patch';
import { flushNativeFields } from './native-field-drafts';
import {
  cancelSpeculativeGesture,
  clearSpeculativeGestures,
  flushSpeculativeGestures,
} from './speculative-gesture';
import { measureProjectEdit } from './project-edit-timings';
import { capturePendingInputCommit, usePendingInputStore } from '@/workbench/pending-input-store';
import {
  buildJsonPointer,
  getJsonAtPointer,
  hasJsonAtPointer,
  parseJsonPointer,
} from '@/project/json-pointer';
import type { JsonValue } from '@/project/json-value';
import { cloneJsonValue, jsonValuesEqual } from '@/project/json-value';
import { confirmProjectComments } from '@/project/project-comment-confirmation';
import { useProjectStore } from '@/project/project-store';
import {
  createNativeDirtyIndex,
  updateNativeDirtyIndex,
  type NativeDirtyIndex,
} from '@/project/native-dirty-index';
import { isAuthoringCollectionKey } from '../../shared/project-schema/authoring-collections';
import type { NativeDirtyOwnerPaths } from '../../shared/native-dirty-owner-paths';
import type { PatchAck } from '../../main/services/native-authoring-worker-contract';
import { useProjectSourceStore } from '@/project/project-source-store';
import { nativeSaveUnitForPath } from '@/project/native-external-projection';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { remapRecoveryForAutoCommit } from '@/project/structural-command-persistence';
import {
  buildEditorProjectStateSnapshot,
  setLoadedEditorProjectState,
} from '@/workbench/project-editor-state';
import { create } from 'zustand';
import {
  beginTransaction as beginTransactionCore,
  commitTransaction as commitTransactionCore,
  createInitialCommandHistoryState,
  executeCommand as executeCommandCore,
  redoCommand as redoCommandCore,
  undoCommand as undoCommandCore,
  type CommandBusState,
  type CommandBusResult,
} from './command-bus';
import type {
  CommandDiagnostic,
  CommandExecutionResult,
  CommandHistoryEntry,
  CommandHistoryState,
  CommandRequest,
  CommandBatchRequests,
  CommandTransactionRequest,
} from './command-types';
import {
  assertNativeProjection,
  confirmNativeCommand,
  nativeLocalizationTarget,
} from './native-command-execution';

interface CommandStoreState {
  history: CommandHistoryState;
  lastDiagnostics: CommandDiagnostic[];
  persistencePending: boolean;
  nativeWorkingRevision: number | null;
  nativeProjectSessionId: string | null;
  nativeProjectionRevision: number | null;
  nativeGraphPatchProof: {
    sessionId: string;
    instanceId: string;
    projectRevision: number;
    baseWorkingRevision: number;
    workingRevision: number;
    proof: PatchAck['graphProof'];
  } | null;
  nativeMutationPending: boolean;
  // The working-file watcher also observes the editor's own published mirror.
  // An exact import probe is serialized with commands but is not yet proof of
  // an external mutation. Do not invalidate released viewport intents until
  // the native result establishes an actual change or uncertainty.
  nativeWorkingSourceProbePending: boolean;
  // Scoped Save persists the already-admitted working state without altering
  // Project content, so focused previews can keep their working revision live.
  nativeSavePending: boolean;
  nativeMutationFailure: string | null;
  reconcileNativeExternalAsync: (
    owners: readonly string[],
    onAcknowledged: (
      result: import('../../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult,
    ) => void,
  ) => Promise<CommandExecutionResult>;
  importNativeWorkingSourcesAsync: (
    onAcknowledged: (
      result: import('../../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult,
    ) => void,
  ) => Promise<
    CommandExecutionResult & {
      warnings?: { sourcePath: string; message: string }[];
    }
  >;
  useNativeDiskUnitAsync: (
    saveUnitId: string,
    onAcknowledged: (
      result: import('../../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult,
    ) => void,
    mode?: 'conflicts' | 'discard',
  ) => Promise<CommandExecutionResult>;
  enableNativeCommandMode: (workingRevision: number) => void;
  executeCommandAsync: (
    request: CommandRequest | (() => CommandRequest),
    options?: {
      bufferedField?: boolean;
      onPublishing?: (workingRevision: number, projectRevision: number) => void;
    },
  ) => Promise<CommandExecutionResult>;
  saveNativeUnitAsync: (
    saveUnitIds: string | string[],
    expectedProjectRevision: number,
    options: {
      keepMine?: boolean;
      comments?: 'keep' | 'remove' | 'cancel' | 'perEdit';
      textPaths?: string[];
      textContents?: Record<string, string>;
      saveMode?: 'journaled' | 'explicit-single-file';
    },
    onAcknowledged?: (
      result: import('../../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult,
    ) => void,
  ) => Promise<
    CommandExecutionResult & {
      commentImpacts?: import('../../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult['commentImpacts'];
    }
  >;
  saveNativeTextAsync: (
    path: string,
    text: string,
    diskRevision: string,
    expectedProjectRevision: number,
    keepMine?: boolean,
  ) => Promise<{ ok: boolean; contentHash?: string; error?: string }>;
  stageNativeTextAsync: (
    path: string,
    text: string,
    diskRevision: string,
    expectedProjectRevision: number,
  ) => Promise<CommandExecutionResult>;
  executeCommandBatchAsync: (
    transaction: CommandTransactionRequest,
    requests: CommandBatchRequests,
  ) => Promise<CommandExecutionResult>;
  undoAsync: () => Promise<CommandExecutionResult>;
  redoAsync: () => Promise<CommandExecutionResult>;
  executeCommand: (request: CommandRequest) => CommandExecutionResult;
  undo: () => CommandExecutionResult;
  redo: () => CommandExecutionResult;
  beginTransaction: (request: CommandTransactionRequest) => void;
  commitTransaction: () => CommandExecutionResult;
  cancelTransaction: () => void;
  resetCommandHistory: () => void;
  invalidateHistoryAfterCommittedFileMove: () => void;
  discardSaveUnitHistory: (saveUnitId: string) => void;
}

function nativeOnlyResult(message: string): CommandExecutionResult {
  return {
    ok: false,
    projectChanged: false,
    diagnostics: [{ severity: 'error', message }],
  };
}

function hasUnresolvedRawInput(
  saveUnitId?: string,
  resolving?: ReturnType<typeof capturePendingInputCommit>,
): boolean {
  const entries = usePendingInputStore.getState().entriesBySaveUnitId;
  return Object.entries(entries).some(
    ([owner, byPath]) =>
      (!saveUnitId || owner === saveUnitId) &&
      Object.entries(byPath).some(
        ([path, pending]) =>
          !resolving ||
          owner !== resolving.saveUnitId ||
          path !== resolving.path ||
          pending.value !== resolving.raw,
      ),
  );
}

function syncNativeDirtyOwners(result: {
  accepted: boolean;
  dirtyOwnerPaths?: NativeDirtyOwnerPaths;
}) {
  if (result.accepted && result.dirtyOwnerPaths !== undefined)
    useProjectStore.getState().syncNativeDirtyOwners(result.dirtyOwnerPaths);
}

/** Physical trash identity is returned by the committed native journal.
 * Never synthesize a restore destination from a record ID or disk state. */
const nativeAssetTrashByCommandId = new Map<
  string,
  import('../../shared/project-asset-audit').ProjectAssetTrashMove[]
>();
const nativeLayoutCopyByCommandId = new Map<string, Record<string, string>>();

function layoutSourceFromRequest(request: CommandRequest): Record<string, string> {
  if (
    request.type !== 'entity.duplicateRecord' ||
    !request.payload ||
    typeof request.payload !== 'object' ||
    Array.isArray(request.payload)
  )
    return {};
  const data = request.payload as Record<string, unknown>;
  if (
    data.collection !== 'layouts' ||
    typeof data.sourceId !== 'string' ||
    typeof data.targetId !== 'string'
  )
    return {};
  return { [`layouts/${data.targetId}`]: `layouts/${data.sourceId}` };
}

function nativeAssetTransition(
  entry: CommandHistoryEntry | undefined,
  direction: 'command' | 'undo' | 'redo',
): import('../../shared/editor-tooling').ProjectWorkspaceCommitOptions['assetTransition'] {
  const operations = entry?.autoCommitPlan?.filesystemOperations.filter(
    (operation) => operation.kind !== 'preexisting-project-assets',
  );
  if (!operations?.length) return undefined;
  if (operations.length !== 1)
    throw new Error('Native structural Save requires one coherent Asset transition.');
  const operation = operations[0]!;
  const trash =
    operation.kind === 'trash-project-assets' ? direction !== 'undo' : direction === 'undo';
  if (trash) return { kind: 'trash', projectRelativePaths: operation.projectRelativePaths };
  if (direction === 'command' && operation.kind === 'staged-project-assets')
    return { kind: 'publish', projectRelativePaths: operation.projectRelativePaths };
  const moves = nativeAssetTrashByCommandId.get(entry!.id);
  if (!moves?.length || moves.length !== operation.projectRelativePaths.length)
    throw new Error('Native structural Asset restoration has no committed trash identity.');
  return { kind: 'restore', moves };
}

/** Derive the physical YAML owner selection from the accepted generic patches,
 * not the command name or a renderer-provided filesystem path. All owners
 * commit in one native journal, including reference and editor metadata edits. */
function nativeStructuralOwners(patches: readonly JsonPatchOperation[]): Record<string, string[]> {
  const paths: Record<string, string[]> = {};
  for (const patch of patches) {
    const segments = parseJsonPointer(patch.path);
    const family = segments[0];
    let owner = 'project';
    let relative = patch.path;
    if (family === 'localization') {
      const target = nativeLocalizationTarget(patch.path);
      if (!target) throw new Error(`Unsupported native localization owner: ${patch.path}`);
      owner = target.owner;
      relative = target.relative;
    } else if ((family === 'speech' || isAuthoringCollectionKey(family)) && segments.length >= 2) {
      owner = `${family}/${segments[1]}`;
      relative = segments.length === 2 ? '/' : buildJsonPointer(segments.slice(2));
    } else if (family === 'editor' || family === 'traits' || family === 'typography') {
      owner = family;
      relative = segments.length === 1 ? '/' : buildJsonPointer(segments.slice(1));
    }
    (paths[owner] ??= []).push(relative);
  }
  return Object.fromEntries(
    Object.entries(paths).map(([owner, values]) => [
      owner,
      values.includes('/') ? ['/'] : [...new Set(values)].sort(),
    ]),
  );
}

/** One logical translation collection spans independently revisioned YAML
 * fragments. Expand a whole-collection edit to a *single batch* of physical
 * locale-owner patches rather than routing it into project.yaml or saving
 * fragments separately. Preserve the original editor undo/redo intent. */
export function nativeLocalizationFragmentPatches(
  patches: readonly JsonPatchOperation[],
  before: JsonValue,
  after: JsonValue,
): JsonPatchOperation[] {
  const result: JsonPatchOperation[] = [];
  for (const patch of patches) {
    if (patch.path !== '/localization/translations' && patch.path !== '/localization/assets') {
      result.push(patch);
      continue;
    }
    const collection = patch.path;
    const previous = hasJsonAtPointer(before, collection)
      ? getJsonAtPointer(before, collection)
      : {};
    const proposed = hasJsonAtPointer(after, collection) ? getJsonAtPointer(after, collection) : {};
    if (
      !previous ||
      typeof previous !== 'object' ||
      Array.isArray(previous) ||
      !proposed ||
      typeof proposed !== 'object' ||
      Array.isArray(proposed)
    )
      throw new Error('Localization collection must be an object of locale fragments.');
    const oldFragments = previous as Record<string, JsonValue>;
    const newFragments = proposed as Record<string, JsonValue>;
    for (const locale of [
      ...new Set([...Object.keys(oldFragments), ...Object.keys(newFragments)]),
    ].sort()) {
      const path = `${collection}/${locale.replace(/~/g, '~0').replace(/\//g, '~1')}`;
      if (!Object.hasOwn(newFragments, locale)) {
        result.push({ op: 'remove', path });
      } else if (!Object.hasOwn(oldFragments, locale)) {
        result.push({ op: 'add', path, value: newFragments[locale]! });
      } else if (!jsonValuesEqual(oldFragments[locale]!, newFragments[locale]!)) {
        result.push({ op: 'replace', path, value: newFragments[locale]! });
      }
    }
  }
  return result;
}

/** Group one author interaction after native CAS acceptance, never before.
 * The worker receives only the latest transport batch; Undo/Redo receives the
 * combined acknowledged patch/inverse sequence. */
function groupAcknowledgedEditSession(result: CommandBusResult): CommandBusResult {
  const entry = result.historyEntry;
  const history = result.state.history;
  if (
    !entry?.editSessionId ||
    entry.autoCommitPlan ||
    history.cursor < 1 ||
    history.cursor !== history.entries.length - 1
  )
    return result;
  const previous = history.entries[history.cursor - 1];
  if (
    !previous ||
    previous.editSessionId !== entry.editSessionId ||
    previous.originSaveUnitId !== entry.originSaveUnitId ||
    previous.persistencePolicy !== 'manual-save' ||
    entry.persistencePolicy !== 'manual-save' ||
    previous.autoCommitPlan ||
    previous.transactionId ||
    entry.transactionId ||
    previous.atomicTransactionGroupId ||
    entry.atomicTransactionGroupId
  )
    return result;
  const combined: CommandHistoryEntry = {
    ...previous,
    timestamp: entry.timestamp,
    patches: [...previous.patches, ...entry.patches],
    inversePatches: [...entry.inversePatches, ...previous.inversePatches],
    affectedPaths: [...new Set([...previous.affectedPaths, ...entry.affectedPaths])].sort(),
    diagnostics: [...previous.diagnostics, ...entry.diagnostics],
  };
  const cursor = history.cursor - 1;
  return {
    ...result,
    commandId: combined.id,
    historyEntry: combined,
    cursor,
    state: {
      ...result.state,
      history: { ...history, entries: [...history.entries.slice(0, -2), combined], cursor },
    },
  };
}

/** This is the asynchronous production command boundary, not speculative
 * publication followed by an optional worker check. A candidate command,
 * undo or redo remains invisible until native acceptance and value parity. */
async function submitNativeCommand(
  proposal: ReturnType<typeof executeCommandCore>,
  patches: readonly import('@/project/json-patch').JsonPatchOperation[],
  kind: 'command' | 'undo' | 'redo',
  layoutCopySources?: Record<string, string>,
  onPublishing?: (workingRevision: number, projectRevision: number) => void,
  proposalStartedAt?: number,
): Promise<CommandExecutionResult> {
  const preflightStarted = performance.now();
  const state = useCommandStore.getState();
  const revision = state.nativeWorkingRevision;
  const project = useProjectStore.getState();
  const projectSessionId = project.projectSessionId;
  if (revision === null || !projectSessionId || !project.projectInstanceId)
    return nativeOnlyResult('Native Project session is not ready.');
  if (project.projectRevision !== state.nativeProjectionRevision) {
    const message = 'Renderer Project changed without a native acknowledgment.';
    useCommandStore.setState({ nativeMutationFailure: message });
    return nativeOnlyResult(message);
  }
  if (state.nativeMutationPending || state.nativeMutationFailure)
    return nativeOnlyResult(state.nativeMutationFailure || 'A native Project command is pending.');
  if (!proposal.ok || !proposal.projectChanged) return proposal;
  try {
    patches = nativeLocalizationFragmentPatches(patches, project.document!, proposal.document!);
  } catch (error) {
    return nativeOnlyResult(
      error instanceof Error ? error.message : 'Invalid localization patches.',
    );
  }
  let effectiveProposal = proposal;
  let plan = proposal.historyEntry?.autoCommitPlan;
  const originalPlan = plan;
  const convertToManual = (reason: string): boolean => {
    if (
      kind !== 'command' ||
      plan?.unsafeRebasePolicy !== 'convert-to-manual-save' ||
      !effectiveProposal.historyEntry
    )
      return false;
    // Staged imports must publish their bytes and metadata together; an
    // ordinary later Save cannot safely publish unowned binary files.
    if (plan.filesystemOperations.some((operation) => operation.kind === 'staged-project-assets'))
      return false;
    const entry = {
      ...effectiveProposal.historyEntry,
      persistencePolicy: 'manual-save' as const,
      autoCommitPlan: undefined,
    };
    effectiveProposal = {
      ...effectiveProposal,
      historyEntry: entry,
      diagnostics: [
        ...effectiveProposal.diagnostics,
        {
          severity: 'warning' as const,
          message: `Native auto-commit converted to manual Save: ${reason}`,
        },
      ],
      state: {
        ...effectiveProposal.state,
        history: {
          ...effectiveProposal.state.history,
          entries: effectiveProposal.state.history.entries.map((candidate) =>
            candidate.id === entry.id ? entry : candidate,
          ),
        },
      },
    };
    plan = undefined;
    return true;
  };
  let savedBaseline: JsonValue | null = null;
  if (plan) {
    if (!project.savedDocument)
      return nativeOnlyResult('Native structural Save requires a saved Project baseline.');
    // Whole-owner structural Saves must not silently persist earlier manual
    // edits in the same record. Preserve the owner's saved baseline rather
    // than letting an auto-commit absorb an unrelated dirty buffer.
    let overlap: string | null = null;
    const discardedRecordValues = new Map<string, JsonValue>();
    for (const patch of patches) {
      // Deleting a record intentionally discards its unsaved working value.
      // The saved baseline supplies the inverse for disk/Undo; no other
      // overlapping Save unit is exempt from this guard.
      const deletedRecord =
        kind === 'command' &&
        plan.commandType === 'entity.deleteRecord' &&
        patch.op === 'remove' &&
        /^\/([a-z][a-z0-9-]*)\/([a-z][a-z0-9-]*)$/u.exec(patch.path);
      if (
        deletedRecord &&
        plan.discardRecoverySaveUnitIds.includes(
          recordSaveUnitId(deletedRecord[1]!, deletedRecord[2]!),
        )
      ) {
        const savedValue = getJsonAtPointer(project.savedDocument, patch.path);
        if (!jsonValuesEqual(getJsonAtPointer(project.document!, patch.path), savedValue))
          discardedRecordValues.set(patch.path, cloneJsonValue(savedValue));
        continue;
      }
      const full =
        plan.commandType === 'room.extractInlineStage' &&
        /^\/rooms\/[^/]+\/data\/stages$/.test(patch.path)
          ? patch.path.slice(0, -'/data/stages'.length)
          : patch.path.endsWith('/-')
            ? patch.path.slice(0, -2)
            : patch.path;
      const workingHas = hasJsonAtPointer(project.document!, full);
      const savedHas = hasJsonAtPointer(project.savedDocument, full);
      if (
        workingHas !== savedHas ||
        (workingHas &&
          !jsonValuesEqual(
            getJsonAtPointer(project.document!, full),
            getJsonAtPointer(project.savedDocument, full),
          ))
      )
        overlap = full;
    }
    if (overlap && !convertToManual(`Overlapping unsaved edits at ${overlap}`))
      return nativeOnlyResult(
        `Native structural auto-commit overlaps unsaved edits at ${overlap}.`,
      );
    if (discardedRecordValues.size && effectiveProposal.historyEntry) {
      // Undo re-creates the last saved record, not the invalid/unsaved value
      // deliberately discarded by Delete. Otherwise Undo's auto-commit could
      // write that invalid working value into the physical YAML source.
      const entry = effectiveProposal.historyEntry;
      const revisedEntry = {
        ...entry,
        inversePatches: entry.inversePatches.map((inverse) =>
          inverse.op === 'add' && discardedRecordValues.has(inverse.path)
            ? { ...inverse, value: cloneJsonValue(discardedRecordValues.get(inverse.path)!) }
            : inverse,
        ),
      };
      effectiveProposal = {
        ...effectiveProposal,
        historyEntry: revisedEntry,
        state: {
          ...effectiveProposal.state,
          history: {
            ...effectiveProposal.state.history,
            entries: effectiveProposal.state.history.entries.map((candidate) =>
              candidate.id === revisedEntry.id ? revisedEntry : candidate,
            ),
          },
        },
      };
    }
  }
  if (plan) {
    try {
      savedBaseline = applyJsonPatch(
        project.savedDocument,
        kind === 'undo' ? plan.inverseBaselinePatches : plan.forwardBaselinePatches,
      ).document;
    } catch (error) {
      return nativeOnlyResult(
        error instanceof Error ? error.message : 'Native baseline cannot be updated.',
      );
    }
  }
  // Resolve physical paths and restore identity before staging a generic
  // patch. No unsupported Asset transition may strand a dirty native session.
  let structuralPathsByOwner: Record<string, string[]> | undefined;
  let assetTransition:
    | import('../../shared/editor-tooling').ProjectWorkspaceCommitOptions['assetTransition']
    | undefined;
  if (plan) {
    try {
      structuralPathsByOwner = nativeStructuralOwners(patches);
      if (!Object.keys(structuralPathsByOwner).length)
        throw new Error('Native structural Save has no changed YAML owners.');
      assetTransition = nativeAssetTransition(effectiveProposal.historyEntry, kind);
      if (effectiveProposal.historyEntry) {
        const planHints = Object.fromEntries(
          plan.identityRemap.flatMap(({ fromPath, toPath }) => {
            const from = (kind === 'undo' ? toPath : fromPath).match(
              /^\/layouts\/([a-z][a-z0-9-]*)$/u,
            );
            const to = (kind === 'undo' ? fromPath : toPath).match(
              /^\/layouts\/([a-z][a-z0-9-]*)$/u,
            );
            return from && to ? [[`layouts/${to[1]}`, `layouts/${from[1]}`]] : [];
          }),
        );
        layoutCopySources = {
          ...planHints,
          ...nativeLayoutCopyByCommandId.get(effectiveProposal.historyEntry.id),
          ...layoutCopySources,
        };
        if (kind === 'undo') {
          for (const patch of patches) {
            const match =
              patch.op === 'add' ? patch.path.match(/^\/layouts\/([a-z][a-z0-9-]*)$/u) : null;
            if (match) {
              const owner = `layouts/${match[1]}`;
              layoutCopySources[owner] ??= owner;
            }
          }
        }
        layoutCopySources = Object.fromEntries(
          Object.entries(layoutCopySources).filter(([owner]) =>
            patches.some((patch) => patch.op === 'add' && patch.path === `/${owner}`),
          ),
        );
      }
    } catch (error) {
      return nativeOnlyResult(
        error instanceof Error ? error.message : 'Invalid native structural Save.',
      );
    }
  }
  if (!plan && originalPlan && kind === 'command') {
    // Manual Save postpones persistence, not the provenance of copied Layout
    // source files that the working native patch will still need to validate.
    layoutCopySources = {
      ...Object.fromEntries(
        originalPlan.identityRemap.flatMap(({ fromPath, toPath }) => {
          const from = fromPath.match(/^\/layouts\/([a-z][a-z0-9-]*)$/u);
          const to = toPath.match(/^\/layouts\/([a-z][a-z0-9-]*)$/u);
          return from && to ? [[`layouts/${to[1]}`, `layouts/${from[1]}`]] : [];
        }),
      ),
      ...layoutCopySources,
    };
  }
  const generation = project.projectRevision;
  const instanceId = project.projectInstanceId;
  const historyAtSubmission = state.history;
  const pendingStarted = performance.now();
  const preflightDetail = { path: patches[0]?.path ?? '', sequence: revision };
  measureProjectEdit('native-command-preflight', preflightStarted, preflightDetail);
  useCommandStore.setState({ nativeMutationPending: true, nativeGraphPatchProof: null });
  measureProjectEdit('native-command-pending-publication', pendingStarted, preflightDetail);
  try {
    const ipcStarted = performance.now();
    const confirmed = await confirmNativeCommand(
      busStateFromStores(state.history),
      effectiveProposal,
      patches,
      projectSessionId,
      revision,
      (sessionId, expected, next) =>
        window.noveltea.nativeProjectPatch(
          sessionId,
          expected,
          next,
          layoutCopySources && Object.keys(layoutCopySources).length
            ? layoutCopySources
            : undefined,
        ),
    );
    const timingDetail = {
      path: patches[0]?.path ?? '',
      sequence: revision,
      ok: confirmed.result.ok,
    };
    measureProjectEdit('native-command-ipc', ipcStarted, timingDetail);
    const publicationStarted = performance.now();
    // A rejected generic patch did not stage a structural change. In
    // particular, it must never fall through to the physical Save attempt.
    if (!confirmed.result.ok || !confirmed.result.projectChanged) {
      useCommandStore.setState({
        nativeMutationPending: false,
        lastDiagnostics: confirmed.result.diagnostics,
      });
      return confirmed.result;
    }
    if (
      layoutCopySources &&
      Object.keys(layoutCopySources).length &&
      effectiveProposal.historyEntry &&
      kind === 'command'
    )
      nativeLayoutCopyByCommandId.set(effectiveProposal.historyEntry.id, layoutCopySources);
    let workingRevision = confirmed.workingRevision;
    let dirtyIndex = confirmed.acknowledgment
      ? updateNativeDirtyIndex(project.nativeDirtyIndex, confirmed.acknowledgment)
      : project.nativeDirtyIndex;
    if (plan && structuralPathsByOwner) {
      let saved = await window.noveltea.nativeProjectSaveUnit(
        projectSessionId,
        workingRevision,
        [],
        { structuralPathsByOwner, comments: 'keep', assetTransition },
      );
      if (!saved.accepted && saved.commentImpacts?.length) {
        const decision = await confirmProjectComments(saved.commentImpacts, plan.commandType);
        if (decision === 'delete')
          saved = await window.noveltea.nativeProjectSaveUnit(
            projectSessionId,
            workingRevision,
            [],
            { structuralPathsByOwner, comments: 'remove', assetTransition },
          );
        else if (decision !== 'cancel')
          throw new Error('Native structural comment approval returned an invalid decision.');
      }
      if (!saved.accepted) {
        // The YAML journal left the disk unchanged. Restore the native working
        // candidate before returning a normal command failure; never publish
        // a candidate whose physical auto-commit was rejected.
        const entry = effectiveProposal.historyEntry;
        const inverse = kind === 'undo' ? entry?.patches : entry?.inversePatches;
        if (!inverse?.length)
          throw new Error('Rejected native structural Save lacks a rollback patch.');
        const restored = await window.noveltea.nativeProjectPatch(
          projectSessionId,
          workingRevision,
          [...inverse],
        );
        if (!restored.accepted)
          throw new Error(
            `Native structural Save and rollback failed: ${saved.error}; ${restored.error}`,
          );
        assertNativeProjection(project.document!, inverse, restored);
        let restoredRevision = restored.workingRevision;
        const stagedImport =
          kind === 'command'
            ? plan.filesystemOperations.find(
                (operation) => operation.kind === 'staged-project-assets',
              )
            : undefined;
        if (stagedImport && assetTransition?.kind === 'publish') {
          const cleanup = await window.noveltea.trashProjectAssetFiles(
            projectSessionId,
            stagedImport.projectRelativePaths,
          );
          if (!cleanup.ok)
            throw new Error(
              `Native structural Save rejected (${saved.error}); staged Asset cleanup failed: ${cleanup.error}`,
            );
        } else if (stagedImport) {
          // An importer may have already copied bytes into the Project before
          // asking the editor to commit metadata. Failed metadata persistence
          // must not leave those copied files behind as unowned active Assets.
          const cleanup = await window.noveltea.nativeProjectSaveUnit(
            projectSessionId,
            restoredRevision,
            [],
            {
              structuralPathsByOwner: {},
              assetTransition: {
                kind: 'trash',
                projectRelativePaths: stagedImport.projectRelativePaths,
              },
            },
          );
          if (!cleanup.accepted)
            throw new Error(
              `Native structural Save rejected (${saved.error}); staged Asset cleanup failed: ${cleanup.error}`,
            );
          restoredRevision = cleanup.snapshot.workingRevision;
        }
        useCommandStore.setState({
          nativeWorkingRevision: restoredRevision,
          nativeMutationPending: false,
          lastDiagnostics: [
            { severity: 'error', message: saved.error || 'Native structural Save rejected.' },
          ],
        });
        return nativeOnlyResult(saved.error || 'Native structural Save rejected.');
      }
      assertNativeProjection(effectiveProposal.document!, patches, saved);
      if (saved.assetTrashMoves?.length && effectiveProposal.historyEntry)
        nativeAssetTrashByCommandId.set(effectiveProposal.historyEntry.id, saved.assetTrashMoves);
      workingRevision = saved.snapshot.workingRevision;
      if (saved.dirtyOwnerPaths !== undefined)
        dirtyIndex = createNativeDirtyIndex(saved.dirtyOwnerPaths);
    }
    const current = useProjectStore.getState();
    if (
      current.projectSessionId !== projectSessionId ||
      current.projectInstanceId !== instanceId ||
      current.projectRevision !== generation ||
      useCommandStore.getState().history !== historyAtSubmission ||
      useCommandStore.getState().nativeWorkingRevision !== revision
    )
      throw new Error(
        'Native Project changed while an editor command was awaiting acknowledgment.',
      );
    const accepted =
      kind === 'command' ? groupAcknowledgedEditSession(confirmed.result) : confirmed.result;
    if (accepted.projectChanged) onPublishing?.(workingRevision, generation + 1);
    if (accepted.projectChanged && !applyBusResult(accepted, kind, dirtyIndex))
      throw new Error('Native Project accepted a change that the editor cannot publish.');
    if (savedBaseline) {
      const remaps =
        kind === 'undo'
          ? plan!.identityRemap.map(({ fromPath, toPath, fromSaveUnitId, toSaveUnitId }) => ({
              fromPath: toPath,
              toPath: fromPath,
              fromSaveUnitId: toSaveUnitId,
              toSaveUnitId: fromSaveUnitId,
            }))
          : plan!.identityRemap;
      const scriptSourcePaths = { ...project.scriptSourcePaths };
      for (const remap of remaps) {
        const from = remap.fromPath.match(/^\/scripts\/([a-z][a-z0-9-]*)$/u)?.[1];
        const to = remap.toPath.match(/^\/scripts\/([a-z][a-z0-9-]*)$/u)?.[1];
        if (!from || !to || !scriptSourcePaths[from]) continue;
        scriptSourcePaths[to] = scriptSourcePaths[from];
        delete scriptSourcePaths[from];
      }
      useProjectStore.getState().markSaved({ document: savedBaseline, scriptSourcePaths });
      if (remaps.length || plan!.discardRecoverySaveUnitIds.length) {
        const editorState = buildEditorProjectStateSnapshot();
        const recovery = remapRecoveryForAutoCommit(editorState.recovery, remaps);
        for (const id of kind === 'undo' ? [] : plan!.discardRecoverySaveUnitIds)
          delete recovery.saveUnitsById[id];
        setLoadedEditorProjectState({ ...editorState, recovery });
      }
    }
    useCommandStore.setState({
      history: accepted.state.history,
      nativeWorkingRevision: workingRevision,
      nativeProjectionRevision: useProjectStore.getState().projectRevision,
      nativeGraphPatchProof:
        !plan && confirmed.acknowledgment
          ? {
              sessionId: projectSessionId,
              instanceId,
              projectRevision: useProjectStore.getState().projectRevision,
              baseWorkingRevision: confirmed.acknowledgment.baseWorkingRevision,
              workingRevision,
              proof: confirmed.acknowledgment.graphProof,
            }
          : null,
      nativeMutationPending: false,
      lastDiagnostics: confirmed.result.diagnostics,
    });
    measureProjectEdit('native-command-publication', publicationStarted, timingDetail);
    if (proposalStartedAt !== undefined)
      measureProjectEdit('native-command-end-to-end', proposalStartedAt, timingDetail);
    return accepted;
  } catch (error) {
    // A lost/invalid acknowledgment may follow an accepted native mutation.
    // Never resume from a stale TS document or fall back to the old writer.
    const message = error instanceof Error ? error.message : 'Native Project command failed.';
    const latestProject = useProjectStore.getState();
    if (
      latestProject.projectInstanceId !== instanceId ||
      latestProject.projectSessionId !== projectSessionId ||
      useCommandStore.getState().nativeWorkingRevision !== revision
    )
      return nativeOnlyResult('Native Project command was superseded by another Project session.');
    useCommandStore.setState({
      nativeMutationPending: false,
      nativeMutationFailure: message,
      lastDiagnostics: [{ severity: 'error', message }],
    });
    return nativeOnlyResult(message);
  }
}

function busStateFromStores(
  history: CommandHistoryState,
  request?: CommandRequest,
): CommandBusState {
  const project = useProjectStore.getState();
  const deletePayload =
    request?.type === 'entity.deleteRecord' &&
    request.payload &&
    typeof request.payload === 'object' &&
    !Array.isArray(request.payload)
      ? (request.payload as Record<string, unknown>)
      : null;
  const deleteCollection = deletePayload?.collection;
  const deleteEntityId = deletePayload?.entityId;
  return {
    document: project.document,
    savedDocument: project.savedDocument,
    history,
    graphSnapshot: isAuthoringDependencyGraphServiceStarted()
      ? typeof deleteCollection === 'string' && typeof deleteEntityId === 'string'
        ? currentAuthoringDeletionGraphSnapshot(
            deleteCollection,
            deleteEntityId,
            deletePayload?.force === true,
          )
        : currentAuthoringGraphSnapshot()
      : null,
    projectInstanceId: project.projectInstanceId,
    projectRevision: project.projectRevision,
  };
}

function applyBusResult(
  result: ReturnType<typeof executeCommandCore>,
  kind: 'command' | 'transaction-step' | 'persistence-rollback' | 'undo' | 'redo' | 'replace',
  dirtyIndex?: NativeDirtyIndex | null,
) {
  if (result.document !== undefined) {
    return useProjectStore
      .getState()
      .replaceDocumentFromCommand(
        result.document as JsonValue,
        result.cursor ?? result.state.history.cursor,
        {
          kind,
          dirtyIndex,
          comparisonPaths: result.comparisonPaths,
          affectedPaths: result.affectedPaths ?? result.historyEntry?.affectedPaths ?? ['/'],
        },
      );
  } else if (
    result.state.document !== null &&
    result.state.history.cursor !== useProjectStore.getState().historyCursor
  ) {
    useProjectStore.getState().setHistoryCursor(result.state.history.cursor);
  }
  return true;
}

const structuralPersistenceQueue: Promise<void> = Promise.resolve();

// The UI can dispatch more than one editor intent before the native worker
// responds (typing, numeric steppers, drag commits). Construct each proposal
// against the *latest acknowledged* Project, never a speculative projection.
// The captured session identity keeps queued intents from leaking into a
// different Project, even if its revision happens to match.
const nativeCommandQueues = new Map<string, Promise<void>>();

function queueNativeCommand(
  run: () => Promise<CommandExecutionResult>,
): Promise<CommandExecutionResult> {
  const { projectSessionId, projectInstanceId } = useProjectStore.getState();
  const queueId = `${projectSessionId}:${projectInstanceId}`;
  const perform = async () => {
    const current = useProjectStore.getState();
    if (
      !projectSessionId ||
      !projectInstanceId ||
      current.projectSessionId !== projectSessionId ||
      current.projectInstanceId !== projectInstanceId ||
      useCommandStore.getState().nativeProjectSessionId !== projectSessionId
    )
      return nativeOnlyResult('Queued native command belongs to a superseded Project session.');
    return run();
  };
  const previous = nativeCommandQueues.get(queueId) ?? Promise.resolve();
  const result = previous.then(perform, perform);
  const tail = result.then(
    () => undefined,
    () => undefined,
  );
  nativeCommandQueues.set(queueId, tail);
  void tail.then(() => {
    if (nativeCommandQueues.get(queueId) === tail) nativeCommandQueues.delete(queueId);
  });
  return result;
}

export function flushStructuralCommandPersistence(): Promise<void> {
  return structuralPersistenceQueue;
}

export const useCommandStore = create<CommandStoreState>()((set, get) => ({
  history: createInitialCommandHistoryState(),
  lastDiagnostics: [],
  persistencePending: false,
  nativeWorkingRevision: null,
  nativeProjectSessionId: null,
  nativeProjectionRevision: null,
  nativeGraphPatchProof: null,
  nativeMutationPending: false,
  nativeWorkingSourceProbePending: false,
  nativeSavePending: false,
  nativeMutationFailure: null,
  enableNativeCommandMode: (workingRevision) => {
    if (!Number.isSafeInteger(workingRevision) || workingRevision < 0)
      throw new Error('Invalid initial native Project revision.');
    const projectSessionId = useProjectStore.getState().projectSessionId;
    if (!projectSessionId)
      throw new Error('Cannot enable native commands without an active Project.');
    useProjectStore.setState({ nativeSession: true });
    set({
      nativeProjectSessionId: projectSessionId,
      nativeWorkingRevision: workingRevision,
      nativeProjectionRevision: useProjectStore.getState().projectRevision,
      nativeGraphPatchProof: null,
      nativeMutationPending: false,
      nativeWorkingSourceProbePending: false,
      nativeSavePending: false,
      nativeMutationFailure: null,
    });
  },
  reconcileNativeExternalAsync: async (owners, onAcknowledged) => {
    if (get().nativeWorkingRevision === null) return nativeOnlyResult('Not a native Project.');
    return queueNativeCommand(async () => {
      const project = useProjectStore.getState();
      const session = project.projectSessionId;
      const instance = project.projectInstanceId;
      let revision = get().nativeWorkingRevision;
      if (
        !session ||
        !instance ||
        revision === null ||
        get().nativeProjectSessionId !== session ||
        get().nativeProjectionRevision !== project.projectRevision ||
        get().nativeMutationFailure
      )
        return nativeOnlyResult('Native reconciliation has a stale editor projection.');
      set({ nativeMutationPending: true, nativeGraphPatchProof: null });
      let final:
        | import('../../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult
        | null = null;
      const changed = new Set<string>();
      let failedOwner: string | null = null;
      let publicationAttempted = false;
      try {
        for (const owner of [...new Set(owners)].sort()) {
          failedOwner = owner;
          const result = await window.noveltea.nativeProjectReconcile(session, revision, owner);
          if (
            useProjectStore.getState().projectInstanceId !== instance ||
            useProjectStore.getState().projectRevision !== project.projectRevision ||
            get().nativeWorkingRevision !== revision
          )
            throw new Error('Native reconciliation was superseded by a Project edit.');
          if (!result.accepted)
            throw new Error(result.error || `Native reconciliation failed: ${owner}`);
          if (result.snapshot.workingRevision < revision)
            throw new Error('Native reconciliation returned an older working revision.');
          revision = result.snapshot.workingRevision;
          result.affectedRecords.forEach((affected) => changed.add(affected));
          final = result;
          // Keep the revision gate current during a multi-owner batch. The
          // renderer publication remains atomic at the end of this queue slot.
          set({ nativeWorkingRevision: revision });
        }
        if (final && changed.size) {
          publicationAttempted = true;
          onAcknowledged({ ...final, affectedRecords: [...changed].sort() });
          syncNativeDirtyOwners(final);
          set({ nativeProjectionRevision: useProjectStore.getState().projectRevision });
        }
        set({ nativeMutationPending: false, lastDiagnostics: [] });
        return { ok: true, projectChanged: Boolean(changed.size), diagnostics: [] };
      } catch (error) {
        const message = error instanceof Error ? error.message : 'Native reconciliation failed.';
        if (
          final &&
          changed.size &&
          !publicationAttempted &&
          useProjectStore.getState().projectInstanceId === instance &&
          useProjectStore.getState().projectRevision === project.projectRevision
        ) {
          try {
            publicationAttempted = true;
            onAcknowledged({ ...final, affectedRecords: [...changed].sort() });
            syncNativeDirtyOwners(final);
            set({ nativeProjectionRevision: useProjectStore.getState().projectRevision });
          } catch {
            set({ nativeMutationFailure: 'Native reconciliation lost editor projection parity.' });
          }
        }
        if (
          publicationAttempted &&
          get().nativeProjectionRevision !== useProjectStore.getState().projectRevision
        )
          set({ nativeMutationFailure: 'Native reconciliation lost editor projection parity.' });
        set({ nativeMutationPending: false, lastDiagnostics: [{ severity: 'error', message }] });
        return {
          ...nativeOnlyResult(message),
          diagnostics: [
            { severity: 'error', message, ...(failedOwner ? { path: failedOwner } : {}) },
          ],
        };
      }
    });
  },
  importNativeWorkingSourcesAsync: async (onAcknowledged) => {
    if (get().nativeWorkingRevision === null) return nativeOnlyResult('Not a native Project.');
    return queueNativeCommand(async () => {
      const project = useProjectStore.getState();
      const session = project.projectSessionId;
      const instance = project.projectInstanceId;
      const revision = get().nativeWorkingRevision;
      if (
        !session ||
        !instance ||
        revision === null ||
        get().nativeProjectSessionId !== session ||
        get().nativeProjectionRevision !== project.projectRevision ||
        get().nativeMutationFailure
      )
        return nativeOnlyResult('Native working-source import has a stale editor projection.');
      set({ nativeMutationPending: true, nativeWorkingSourceProbePending: true });
      try {
        const textBuffersBeforeImport = useProjectSourceStore.getState().buffersById;
        const { result, warnings, textSources, pendingFields } =
          await window.noveltea.nativeProjectImportWorkingSources(session, revision);
        if (
          useProjectStore.getState().projectInstanceId !== instance ||
          useProjectStore.getState().projectRevision !== project.projectRevision ||
          get().nativeWorkingRevision !== revision
        )
          throw new Error('Working-source import was superseded by an editor command or Project.');
        if (!result.accepted || result.snapshot.workingRevision < revision)
          throw new Error(result.error || 'Native working-source import rejected.');
        const changed =
          result.snapshot.workingRevision !== revision ||
          result.affectedRecords.length > 0 ||
          Object.keys(textSources).length > 0 ||
          Object.keys(pendingFields ?? {}).length > 0 ||
          warnings.length > 0;
        if (changed) {
          clearSpeculativeGestures('Stage viewport edits invalidated by working-source changes.');
          set({ nativeWorkingSourceProbePending: false, nativeGraphPatchProof: null });
        }
        set({ nativeWorkingRevision: result.snapshot.workingRevision });
        if (result.affectedRecords.length) {
          try {
            onAcknowledged(result);
          } catch (error) {
            set({ nativeMutationFailure: 'Working-source import lost editor projection parity.' });
            throw error;
          }
        }
        if (Object.keys(textSources).length)
          useProjectSourceStore
            .getState()
            .adoptNativeWorkingText(textSources, textBuffersBeforeImport);
        syncNativeDirtyOwners(result);
        for (const [path, value] of Object.entries(pendingFields ?? {})) {
          const saveUnit = nativeSaveUnitForPath(path);
          if (value === null) usePendingInputStore.getState().clearPendingInput(saveUnit, path);
          else usePendingInputStore.getState().setPendingInput(saveUnit, path, { value });
        }
        set({
          nativeMutationPending: false,
          nativeWorkingSourceProbePending: false,
          nativeProjectionRevision: useProjectStore.getState().projectRevision,
          lastDiagnostics: [],
        });
        return {
          ok: true,
          projectChanged:
            result.affectedRecords.length > 0 ||
            Object.keys(textSources).length > 0 ||
            Object.keys(pendingFields ?? {}).length > 0,
          diagnostics: [],
          warnings,
        };
      } catch (error) {
        const message = error instanceof Error ? error.message : 'Working-source import failed.';
        if (useProjectStore.getState().projectInstanceId === instance) {
          clearSpeculativeGestures(
            'Stage viewport edits invalidated by failed working-source import.',
          );
          set({
            nativeMutationPending: false,
            nativeWorkingSourceProbePending: false,
            nativeGraphPatchProof: null,
            lastDiagnostics: [{ severity: 'error', message }],
          });
        }
        return nativeOnlyResult(message);
      }
    });
  },
  useNativeDiskUnitAsync: async (saveUnitId, onAcknowledged, mode = 'conflicts') => {
    clearSpeculativeGestures(
      'Stage viewport edits invalidated by disk reconciliation.',
      saveUnitId,
    );
    if (get().nativeWorkingRevision === null) return nativeOnlyResult('Not a native Project.');
    return queueNativeCommand(async () => {
      const project = useProjectStore.getState();
      const session = project.projectSessionId;
      const instance = project.projectInstanceId;
      const revision = get().nativeWorkingRevision;
      // Unlike a new mutation, Use Disk may recover a failed Save or lost
      // acknowledgment. Exact native session/revision CAS rejects any worker
      // that has advanced beyond our projection; successful publication must
      // still be acknowledged before the failure latch is cleared.
      if (
        !session ||
        !instance ||
        revision === null ||
        get().nativeProjectSessionId !== session ||
        get().nativeProjectionRevision !== project.projectRevision
      )
        return nativeOnlyResult('Native Use Disk has a stale editor projection.');
      set({ nativeMutationPending: true, nativeGraphPatchProof: null });
      try {
        const result = await window.noveltea.nativeProjectUseDiskUnit(
          session,
          revision,
          saveUnitId,
          mode,
        );
        if (
          useProjectStore.getState().projectInstanceId !== instance ||
          useProjectStore.getState().projectRevision !== project.projectRevision ||
          get().nativeWorkingRevision !== revision
        )
          throw new Error('Native Use Disk was superseded by a Project edit.');
        if (!result.accepted) throw new Error(result.error || 'Native Use Disk rejected.');
        if (result.snapshot.workingRevision < revision)
          throw new Error('Native Use Disk returned an older working revision.');
        const conflictingPaths =
          mode === 'conflicts'
            ? (buildEditorProjectStateSnapshot().recovery.saveUnitsById[saveUnitId]
                ?.externalConflict?.conflictingPaths ?? [])
            : [];
        try {
          onAcknowledged(result);
          syncNativeDirtyOwners(result);
        } catch (error) {
          set({ nativeMutationFailure: 'Native Use Disk lost editor projection parity.' });
          throw error;
        }
        // Native Use Disk already invalidated the worker's overlapping edits.
        // Prune the corresponding UI undo entries only after the native result
        // and its renderer projection have both been acknowledged. Calling the
        // legacy discardSaveUnitHistory() here deliberately freezes native edits.
        const history = get().history;
        const invalidated = (entry: CommandHistoryEntry) =>
          conflictingPaths.length
            ? [...entry.patches, ...entry.inversePatches].some((patch) =>
                conflictingPaths.some(
                  (path) =>
                    patch.path === path ||
                    patch.path.startsWith(`${path}/`) ||
                    path.startsWith(`${patch.path}/`) ||
                    path === '/' ||
                    patch.path === '/',
                ),
              )
            : entry.originSaveUnitId === saveUnitId;
        const removedApplied = history.entries
          .slice(0, history.cursor + 1)
          .filter(invalidated).length;
        const entries = history.entries.filter((entry) => !invalidated(entry));
        const cursor = Math.max(-1, history.cursor - removedApplied);
        useProjectStore.getState().setHistoryCursor(cursor);
        set({
          history: { ...history, entries, cursor },
          nativeMutationPending: false,
          nativeWorkingRevision: result.snapshot.workingRevision,
          nativeProjectionRevision: useProjectStore.getState().projectRevision,
          nativeMutationFailure: null,
          lastDiagnostics: [],
        });
        return { ok: true, projectChanged: true, diagnostics: [] };
      } catch (error) {
        const message = error instanceof Error ? error.message : 'Native Use Disk failed.';
        set({ nativeMutationPending: false, lastDiagnostics: [{ severity: 'error', message }] });
        return nativeOnlyResult(message);
      }
    });
  },
  executeCommandAsync: async (request, options) => {
    if (get().nativeWorkingRevision === null)
      return nativeOnlyResult('Native Project session is required.');
    const { projectSessionId, projectInstanceId } = useProjectStore.getState();
    const resolvingInput = capturePendingInputCommit();
    if (!options?.bufferedField && !(await flushNativeFields()))
      return nativeOnlyResult('A pending field edit must be resolved before this command.');
    if (
      useProjectStore.getState().projectSessionId !== projectSessionId ||
      useProjectStore.getState().projectInstanceId !== projectInstanceId
    )
      return nativeOnlyResult('Queued native command belongs to a superseded Project session.');
    return queueNativeCommand(async () => {
      if (get().nativeMutationFailure)
        return Promise.resolve(nativeOnlyResult(get().nativeMutationFailure!));
      if (get().history.activeTransaction)
        return Promise.resolve(
          nativeOnlyResult('Native Project transactions require asynchronous commit support.'),
        );
      // Buffered field intents must resolve semantic/archetype payloads only
      // after prior native mutations publish their acknowledged Project.
      let resolvedRequest: CommandRequest;
      try {
        resolvedRequest = typeof request === 'function' ? request() : request;
      } catch (error) {
        return Promise.resolve(
          nativeOnlyResult(
            error instanceof Error ? error.message : 'Native Project command planning failed.',
          ),
        );
      }
      if (hasUnresolvedRawInput(resolvedRequest.originSaveUnitId, resolvingInput))
        return Promise.resolve(
          nativeOnlyResult('Resolve incomplete field input before changing its Save unit.'),
        );
      const proposalStarted = performance.now();
      const proposal = executeCommandCore(
        busStateFromStores(get().history, resolvedRequest),
        resolvedRequest,
      );
      const timingDetail = {
        path: proposal.historyEntry?.patches[0]?.path ?? '',
        sequence: get().nativeWorkingRevision ?? -1,
        ok: proposal.ok,
      };
      measureProjectEdit('native-command-proposal', proposalStarted, timingDetail);
      const result = await submitNativeCommand(
        proposal,
        proposal.historyEntry?.patches ?? [],
        'command',
        layoutSourceFromRequest(resolvedRequest),
        options?.onPublishing,
        proposalStarted,
      );
      measureProjectEdit('native-command-completion', proposalStarted, {
        ...timingDetail,
        ok: result.ok,
      });
      return result;
    });
  },
  saveNativeUnitAsync: async (saveUnitIds, expectedProjectRevision, options, onAcknowledged) => {
    if (get().nativeWorkingRevision === null)
      return nativeOnlyResult('Native Project Save requires native authoring mode.');
    return queueNativeCommand(async () => {
      const state = get();
      const project = useProjectStore.getState();
      const session = project.projectSessionId;
      const instance = project.projectInstanceId;
      const revision = state.nativeWorkingRevision;
      if (state.nativeMutationFailure) return nativeOnlyResult(state.nativeMutationFailure);
      if (
        revision === null ||
        !session ||
        !instance ||
        state.nativeProjectSessionId !== session ||
        project.projectRevision !== expectedProjectRevision ||
        state.nativeProjectionRevision !== project.projectRevision
      )
        return nativeOnlyResult('Project changed before its native Save could begin.');
      set({ nativeMutationPending: true, nativeSavePending: true, nativeGraphPatchProof: null });
      try {
        const saved = await window.noveltea.nativeProjectSaveUnit(
          session,
          revision,
          saveUnitIds,
          options,
        );
        const current = useProjectStore.getState();
        if (
          current.projectSessionId !== session ||
          current.projectInstanceId !== instance ||
          current.projectRevision !== expectedProjectRevision ||
          get().nativeWorkingRevision !== revision
        )
          throw new Error('Native Project Save completed after its editor session changed.');
        if (!saved.accepted) {
          const fallback = nativeOnlyResult(saved.error || 'Native scoped Save rejected.');
          const nativeDiagnostics = saved.diagnosticsAdded?.length
            ? saved.diagnosticsAdded
            : (saved.snapshot?.diagnostics ?? []);
          const details = nativeDiagnostics.map((diagnostic) => ({
            severity: diagnostic.severity,
            code: diagnostic.code,
            path: diagnostic.path,
            message: diagnostic.sourcePath
              ? `${diagnostic.message} [${diagnostic.sourcePath}${diagnostic.line ? `:${diagnostic.line}` : ''}]`
              : diagnostic.message,
          }));
          // A declined transaction must still expose a blocking error when
          // the native owner provides warnings but no error-level diagnostic.
          const semanticSaveRejection =
            /^(?:Cannot save invalid (?:working source|dependent Project record)|Cannot create invalid Project record): (.+)$/u.exec(
              saved.error ?? '',
            );
          const rejected = {
            ...fallback,
            diagnostics: [
              ...(semanticSaveRejection
                ? [
                    {
                      severity: 'error' as const,
                      code: 'native.save.invalid-working-record',
                      path: semanticSaveRejection[1]!.startsWith('/')
                        ? semanticSaveRejection[1]!
                        : `/${semanticSaveRejection[1]}`,
                      message: saved.error,
                    },
                  ]
                : []),
              ...details,
              ...(details.some((diagnostic) => diagnostic.severity === 'error')
                ? []
                : fallback.diagnostics),
            ],
          };
          set({
            nativeMutationPending: false,
            nativeSavePending: false,
            lastDiagnostics: rejected.diagnostics,
          });
          return { ...rejected, commentImpacts: saved.commentImpacts };
        }
        if (saved.snapshot.workingRevision < revision)
          throw new Error('Native Save acknowledged an older working Project revision.');
        // Adopt the scoped saved baseline *while the shared mutation queue is
        // still held*. Otherwise a queued native editor command could publish
        // between the physical Save acknowledgment and the recovery rebase.
        onAcknowledged?.(saved);
        syncNativeDirtyOwners(saved);
        set({
          nativeMutationPending: false,
          nativeSavePending: false,
          nativeWorkingRevision: saved.snapshot.workingRevision,
          nativeProjectionRevision: useProjectStore.getState().projectRevision,
          lastDiagnostics: [],
        });
        return { ok: true, projectChanged: false, diagnostics: [] };
      } catch (error) {
        const current = useProjectStore.getState();
        if (current.projectSessionId !== session || current.projectInstanceId !== instance)
          return nativeOnlyResult('Native Save was superseded by another Project session.');
        const message = error instanceof Error ? error.message : 'Native Project Save failed.';
        set({
          nativeMutationPending: false,
          nativeSavePending: false,
          nativeMutationFailure: message,
          lastDiagnostics: [{ severity: 'error', message }],
        });
        return nativeOnlyResult(message);
      }
    });
  },
  saveNativeTextAsync: async (
    path,
    text,
    diskRevision,
    expectedProjectRevision,
    keepMine = false,
  ) => {
    if (get().nativeWorkingRevision === null)
      return { ok: false, error: 'Native source Save requires native authoring mode.' };
    const result = await queueNativeCommand(async () => {
      const state = get();
      const project = useProjectStore.getState();
      const session = project.projectSessionId;
      const instance = project.projectInstanceId;
      const revision = state.nativeWorkingRevision;
      if (state.nativeMutationFailure) return nativeOnlyResult(state.nativeMutationFailure);
      if (
        revision === null ||
        !session ||
        !instance ||
        state.nativeProjectSessionId !== session ||
        state.nativeProjectionRevision !== project.projectRevision ||
        project.projectRevision !== expectedProjectRevision
      )
        return nativeOnlyResult('Project changed before its native source Save could begin.');
      set({ nativeMutationPending: true, nativeGraphPatchProof: null });
      try {
        const saved = await window.noveltea.nativeProjectSaveText(
          session,
          revision,
          path,
          diskRevision,
          text,
          ...(keepMine ? ([true] as const) : ([] as const)),
        );
        const current = useProjectStore.getState();
        if (
          current.projectSessionId !== session ||
          current.projectInstanceId !== instance ||
          current.projectRevision !== expectedProjectRevision ||
          get().nativeWorkingRevision !== revision
        )
          throw new Error('Native text Save completed after the Project changed.');
        if (saved.snapshot.workingRevision < revision)
          throw new Error('Native text Save acknowledged a stale revision.');
        if (saved.accepted && !saved.textSourceDiskRevisions?.[path])
          throw new Error('Native text Save omitted its committed exact source revision.');
        set({
          nativeWorkingRevision: saved.snapshot.workingRevision,
          nativeMutationPending: false,
          lastDiagnostics: saved.accepted
            ? []
            : [{ severity: 'error', message: saved.error || 'Native source Save refused.' }],
        });
        if (!saved.accepted) return nativeOnlyResult(saved.error || 'Native source Save refused.');
        syncNativeDirtyOwners(saved);
        return {
          ok: true,
          projectChanged: false,
          diagnostics: [],
          contentHash: saved.textSourceDiskRevisions![path],
        };
      } catch (error) {
        const current = useProjectStore.getState();
        if (current.projectSessionId !== session || current.projectInstanceId !== instance)
          return nativeOnlyResult('Native text Save belongs to a superseded session.');
        const message = error instanceof Error ? error.message : 'Native text Save failed.';
        set({
          nativeMutationPending: false,
          nativeMutationFailure: message,
          lastDiagnostics: [{ severity: 'error', message }],
        });
        return nativeOnlyResult(message);
      }
    });
    return {
      ok: result.ok,
      ...(result.ok && 'contentHash' in result && typeof result.contentHash === 'string'
        ? { contentHash: result.contentHash }
        : { error: result.diagnostics[0]?.message ?? 'Native source Save failed.' }),
    };
  },
  stageNativeTextAsync: async (path, text, diskRevision, expectedProjectRevision) => {
    if (get().nativeWorkingRevision === null)
      return nativeOnlyResult('Native source staging requires native authoring mode.');
    return queueNativeCommand(async () => {
      const state = get();
      const project = useProjectStore.getState();
      const session = project.projectSessionId;
      const instance = project.projectInstanceId;
      const revision = state.nativeWorkingRevision;
      if (state.nativeMutationFailure) return nativeOnlyResult(state.nativeMutationFailure);
      if (
        revision === null ||
        !session ||
        !instance ||
        state.nativeProjectSessionId !== session ||
        state.nativeProjectionRevision !== project.projectRevision ||
        expectedProjectRevision !== project.projectRevision
      )
        return nativeOnlyResult('Native Project changed before source staging began.');
      set({ nativeMutationPending: true, nativeGraphPatchProof: null });
      try {
        const staged = await window.noveltea.nativeProjectStageText(
          session,
          revision,
          path,
          diskRevision,
          text,
        );
        const current = useProjectStore.getState();
        if (
          current.projectSessionId !== session ||
          current.projectInstanceId !== instance ||
          current.projectRevision !== expectedProjectRevision ||
          get().nativeWorkingRevision !== revision
        )
          throw new Error('Native source stage completed after the Project changed.');
        if (staged.snapshot.workingRevision < revision)
          throw new Error('Native source stage acknowledged an old working revision.');
        if (staged.accepted && staged.textSourceStaged === undefined)
          throw new Error('Native source stage acknowledgment lacked staging evidence.');
        syncNativeDirtyOwners(staged);
        set({
          nativeMutationPending: false,
          nativeWorkingRevision: staged.snapshot.workingRevision,
          lastDiagnostics: staged.accepted
            ? []
            : [{ severity: 'error', message: staged.error || 'Native source stage rejected.' }],
        });
        return staged.accepted
          ? { ok: true, projectChanged: false, diagnostics: [] }
          : nativeOnlyResult(staged.error || 'Native source stage rejected.');
      } catch (error) {
        const current = useProjectStore.getState();
        if (current.projectSessionId !== session || current.projectInstanceId !== instance)
          return nativeOnlyResult('Native source stage belongs to a superseded Project.');
        const message = error instanceof Error ? error.message : 'Native source stage failed.';
        set({
          nativeMutationPending: false,
          nativeMutationFailure: message,
          lastDiagnostics: [{ severity: 'error', message }],
        });
        return nativeOnlyResult(message);
      }
    });
  },
  executeCommandBatchAsync: async (transaction, requests) => {
    if (get().nativeWorkingRevision === null)
      return nativeOnlyResult('Native Project session is required.');
    const { projectSessionId, projectInstanceId } = useProjectStore.getState();
    if (!(await flushNativeFields()))
      return nativeOnlyResult('A pending field edit must be resolved before this transaction.');
    if (
      useProjectStore.getState().projectSessionId !== projectSessionId ||
      useProjectStore.getState().projectInstanceId !== projectInstanceId
    )
      return nativeOnlyResult('Queued native transaction belongs to a superseded Project session.');
    return queueNativeCommand(() => {
      if (get().nativeMutationFailure)
        return Promise.resolve(nativeOnlyResult(get().nativeMutationFailure!));
      if (get().history.activeTransaction)
        return Promise.resolve(nativeOnlyResult('Another Project transaction is active.'));
      let plannedRequests: readonly CommandRequest[];
      try {
        plannedRequests = typeof requests === 'function' ? requests() : requests;
      } catch (error) {
        return Promise.resolve(
          nativeOnlyResult(
            error instanceof Error ? error.message : 'Native transaction planning failed.',
          ),
        );
      }
      if (hasUnresolvedRawInput(transaction.originSaveUnitId))
        return Promise.resolve(
          nativeOnlyResult('Resolve incomplete field input before this transaction.'),
        );
      const initial = busStateFromStores(get().history);
      let working = beginTransactionCore(initial, transaction);
      if (!working.history.activeTransaction)
        return Promise.resolve(nativeOnlyResult('Cannot start native command transaction.'));
      for (const request of plannedRequests) {
        const step = executeCommandCore(working, request);
        if (!step.ok)
          return Promise.resolve({ ...step, document: undefined, projectChanged: false });
        working = step.state;
      }
      const proposal = commitTransactionCore(working);
      return submitNativeCommand(
        proposal,
        proposal.historyEntry?.patches ?? [],
        'command',
        Object.assign({}, ...plannedRequests.map(layoutSourceFromRequest)),
      );
    });
  },
  undoAsync: async () => {
    cancelSpeculativeGesture();
    if (get().nativeWorkingRevision === null)
      return nativeOnlyResult('Native Project session is required.');
    // This starts at the renderer Undo command, *before* pending text drafts
    // are flushed. A native inverse-Patch benchmark alone cannot measure it.
    const undoStartedAt = performance.now();
    const { projectSessionId, projectInstanceId } = useProjectStore.getState();
    await flushSpeculativeGestures();
    clearSpeculativeGestures();
    const fieldsFlushed = await flushNativeFields();
    measureProjectEdit('undo-field-flush', undoStartedAt, {
      path: '/',
      sequence: 0,
      ok: fieldsFlushed,
    });
    if (!fieldsFlushed)
      return nativeOnlyResult('A pending field edit must be resolved before Undo.');
    if (hasUnresolvedRawInput())
      return nativeOnlyResult('Resolve incomplete field input before Undo.');
    if (
      useProjectStore.getState().projectSessionId !== projectSessionId ||
      useProjectStore.getState().projectInstanceId !== projectInstanceId
    )
      return nativeOnlyResult('Undo belongs to a superseded Project session.');
    const result = await queueNativeCommand(() => {
      if (get().nativeMutationFailure)
        return Promise.resolve(nativeOnlyResult(get().nativeMutationFailure!));
      const proposal = undoCommandCore(busStateFromStores(get().history));
      return submitNativeCommand(proposal, proposal.historyEntry?.inversePatches ?? [], 'undo');
    });
    measureProjectEdit('undo-to-native-ack', undoStartedAt, {
      path: '/',
      sequence: 0,
      ok: result.ok,
    });
    return result;
  },
  redoAsync: async () => {
    cancelSpeculativeGesture();
    if (get().nativeWorkingRevision === null)
      return nativeOnlyResult('Native Project session is required.');
    const { projectSessionId, projectInstanceId } = useProjectStore.getState();
    await flushSpeculativeGestures();
    clearSpeculativeGestures();
    if (!(await flushNativeFields()))
      return nativeOnlyResult('A pending field edit must be resolved before Redo.');
    if (hasUnresolvedRawInput())
      return nativeOnlyResult('Resolve incomplete field input before Redo.');
    if (
      useProjectStore.getState().projectSessionId !== projectSessionId ||
      useProjectStore.getState().projectInstanceId !== projectInstanceId
    )
      return nativeOnlyResult('Redo belongs to a superseded Project session.');
    return queueNativeCommand(() => {
      if (get().nativeMutationFailure)
        return Promise.resolve(nativeOnlyResult(get().nativeMutationFailure!));
      const proposal = redoCommandCore(busStateFromStores(get().history));
      return submitNativeCommand(proposal, proposal.historyEntry?.patches ?? [], 'redo');
    });
  },
  executeCommand: (_request) => {
    return nativeOnlyResult('Native Project commands must use executeCommandAsync.');
  },
  undo: () => {
    return nativeOnlyResult('Native Project undo must use undoAsync.');
  },
  redo: () => {
    return nativeOnlyResult('Native Project redo must use redoAsync.');
  },
  beginTransaction: (_request) => {
    return;
  },
  commitTransaction: () => {
    return nativeOnlyResult('Native Project transactions require asynchronous commit support.');
  },
  cancelTransaction: () => {
    return;
  },
  resetCommandHistory: () =>
    set((current) => {
      nativeAssetTrashByCommandId.clear();
      nativeLayoutCopyByCommandId.clear();
      // A history reset within a native Project must never silently reactivate
      // the retired TypeScript command writer. Only unloading/switching to a
      // different session can clear native authority.
      const sameSession =
        current.nativeProjectSessionId !== null &&
        current.nativeProjectSessionId === useProjectStore.getState().projectSessionId;
      return {
        history: createInitialCommandHistoryState(),
        lastDiagnostics: [],
        persistencePending: false,
        nativeProjectSessionId: sameSession ? current.nativeProjectSessionId : null,
        nativeWorkingRevision: sameSession ? current.nativeWorkingRevision : null,
        nativeProjectionRevision: sameSession ? current.nativeProjectionRevision : null,
        nativeGraphPatchProof: null,
        nativeMutationPending: sameSession ? current.nativeMutationPending : false,
        nativeWorkingSourceProbePending: sameSession
          ? current.nativeWorkingSourceProbePending
          : false,
        nativeSavePending: sameSession ? current.nativeSavePending : false,
        nativeMutationFailure: sameSession ? current.nativeMutationFailure : null,
      };
    }),
  // Filesystem renames are committed outside the command bus. Old forward/inverse
  // patches can restore paths that no longer exist, including through redo or an
  // active transaction. Invalidate the history at the physical commit boundary.
  invalidateHistoryAfterCommittedFileMove: () => {
    set({
      // Physical source moves are owned by the native host. An undo entry
      // created before that move cannot safely replay the old source path;
      // drop the obsolete history after the committed source reconciliation.
      history: createInitialCommandHistoryState(),
      lastDiagnostics: [],
    });
  },
  discardSaveUnitHistory: (_saveUnitId) => {
    set({
      nativeMutationFailure: 'Legacy Save-unit history changes are unavailable for native Project.',
    });
    return;
  },
}));

export function selectCanUndo(state: Pick<CommandStoreState, 'history'>) {
  return state.history.cursor >= 0 && !state.history.activeTransaction;
}

export function selectCanRedo(state: Pick<CommandStoreState, 'history'>) {
  return (
    state.history.cursor < state.history.entries.length - 1 && !state.history.activeTransaction
  );
}

export function selectVisibleCommandHistory(
  state: Pick<CommandStoreState, 'history'>,
): CommandHistoryEntry[] {
  return state.history.entries;
}
