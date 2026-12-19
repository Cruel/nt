import { projectEdits } from '@/commands/project-editing';
import { cancelSpeculativeGesture, flushSpeculativeGestures } from '@/commands/speculative-gesture';
import { UntrackedAssetsDialog } from '@/assets/UntrackedAssetsDialog';
import {
  dismissAssetCandidates,
  undisclosedAssetCandidates,
} from '@/assets/asset-discovery-dismissals';
import { useAssetTrashStore } from '@/assets/asset-trash-store';
import { ComfyUiStatusIndicator } from '@/comfyui/ComfyUiStatusIndicator';
import {
  useComfyUiGenerationStore,
  type GeneratedImageRevision,
} from '@/comfyui/comfyui-generation-store';
import { useComfyUiQueueStore } from '@/comfyui/comfyui-queue-store';
import {
  bestComfyUiErrorMessage,
  cancelComfyUiJob,
  editComfyUiImage,
  generateComfyUiImage,
  subscribeComfyUiProgress,
} from '@/comfyui/comfyui-service';
import { useComfyUiStore } from '@/comfyui/comfyui-store';
import { flushStructuralCommandPersistence, useCommandStore } from '@/commands/command-store';
import {
  flushNativeFields,
  NATIVE_FIELD_DRAFT_SCHEMA,
  unresolvedNativeFieldOwners,
} from '@/commands/native-field-drafts';
import { PanelResizeSeparator } from '@/components/resize-separator';
import { Button } from '@/components/ui/button';
import {
  Dialog,
  DialogDescription,
  DialogFooter,
  DialogPopup,
  DialogTitle,
} from '@/components/ui/dialog';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { mergeEditorValidationDiagnostics } from '@/diagnostics/validation-diagnostic-merge';
import { useTemplateRegistryStore } from '@/export/template-registry-store';
import { ProjectExternalConflictDialog } from '@/project/ProjectExternalConflictDialog';
import { refreshAuthoringDependencyGraphProjectSources } from '@/project/authoring-dependency-graph-runtime';
import { toJsonValue } from '@/project/json-value';
import {
  nativeExternalOwnerPath,
  nativeOwnersForChangedSources,
  projectNativeExternalResult,
} from '@/project/native-external-projection';
import {
  beginExplicitNativeValidation,
  currentNativeProjectDiagnostics,
  failNativeProjectValidation,
  invalidateNativeProjectDiagnostics,
  refreshNativeProjectDiagnostics,
  useNativeProjectDiagnostics,
} from '@/project/native-project-diagnostics';
import { nativeTextReconciliationOwner } from '../../shared/native-external-source-owners';
import {
  externalConflictDiagnostic,
  reconcileExternalProjectChange,
} from '@/project/project-external-reconciliation';
import { projectForEditor as authoringProjectForEditor } from '@/project/project-for-editor';
import { applyProjectMutationValues } from '@/project/project-mutation-values';
import { startProjectConfigurationAutosave } from '@/project/project-configuration-autosave';
import {
  resolveExternalConflictUseDisk,
  saveActiveSaveUnit,
  saveAllSaveUnits,
  saveConflictingSaveUnitKeepMine,
  saveProjectAsCopy,
  type ProjectSaveCoordinatorResult,
} from '@/project/project-save-coordinator';
import { flushNativeProjectSources, useProjectSourceStore } from '@/project/project-source-store';
import { useCandidateRepairStore } from '@/project/candidate-repair-store';
import { CandidateRepairReadyDialog } from '@/project/CandidateRepairReadyDialog';
import { useRepairPromptStore } from '@/project/repair-prompt-store';
import { selectProjectDirty, useProjectStore } from '@/project/project-store';
import { useManualSaveDirty } from '@/project/manual-save-state';
import { MUTATION_SURFACE_ATTRIBUTIONS, resolveSaveUnitForTab } from '@/project/save-unit-registry';
import { usePreferencesStore } from '@/stores/preferences-store';
import { usePreviewManagerStore } from '@/preview/preview-manager-store';
import { buildProjectTree, useWorkspaceStore } from '@/stores/workspace-store';
import { BottomPanel } from '@/workbench/BottomPanel';
import { Workbench } from '@/workbench/Workbench';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import { useCloseGuardStore } from '@/workbench/close-guard-store';
import {
  runDraftActions,
  selectDraftEntriesForTab,
  useDraftDirtyStore,
} from '@/workbench/draft-dirty-store';
import {
  buildFullGamePreviewTab,
  buildPlatformExportTab,
  buildProjectSettingsTab,
  buildTestDetailTabForRecord,
  buildCandidateRepairTab,
} from '@/workbench/editor-registry';
import { navigateToWorkbenchTarget } from '@/workbench/workbench-navigation';
import {
  collectPendingInputDiagnostics,
  usePendingInputStore,
} from '@/workbench/pending-input-store';
import {
  adoptNativeRecoveredProject,
  buildEditorProjectStateSnapshot,
  clearLocalEditorSessionSnapshot,
  editorProjectStateFromProject,
  mergeEditorProjectState,
  reconstructEditorProject,
  restoreEditorProjectState,
  restoreNoProjectEditorSession,
  saveLocalEditorSessionSnapshot,
  setLoadedEditorProjectState,
} from '@/workbench/project-editor-state';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { CommandPaletteDialog } from '@/workspace/CommandPaletteDialog';
import { ImageThumbnailPrewarmCoordinator } from '@/workspace/image-thumbnail-prewarm';
import { useRecentProjectsStore } from '@/workspace/recent-projects-store';
import {
  dispatchWorkspaceToolbarCommand,
  WORKSPACE_TOOLBAR_COMMAND_EVENT,
  WORKSPACE_SAVE_SETTLED_EVENT,
  beginProjectOpenRequest,
  type WorkspaceToolbarCommandDetail,
} from '@/workspace/workspace-toolbar-events';
import { toggleTabPreview } from '@/workbench/preview-visibility-command';
import { cameraPreviewVisibilityKey } from '../../shared/camera-preview-preferences';
import { createFileRoute } from '@tanstack/react-router';
import { LoaderCircle, Sparkles } from 'lucide-react';
import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Group, Panel, usePanelRef } from 'react-resizable-panels';
import type { NativeAuthoringPatchResult } from '../../main/services/native-authoring-worker-contract';
import type { ToolDiagnostic } from '../../shared/editor-tooling';
import type {
  ProjectAssetAuditFile,
  ProjectAssetOrganizationAction,
} from '../../shared/project-asset-audit';
import type { DesktopProjectImportRequest } from '../../shared/project-import-handoff';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import type { EditorProjectState } from '../../shared/project-schema/editor-project-state';
import { nativeEditorLocalState } from '../../shared/editor-local-state-file';
import {
  authoringValidationSucceeded,
  createProjectValidationDiagnostic,
} from '../../shared/project-schema/project-diagnostic-projection';
import { shouldReconcileProjectWorkspaceWatchEvent } from '../../shared/project-watch-events';

export const Route = createFileRoute('/workspace')({
  component: WorkspacePage,
});

function unsupportedProjectDiagnostics(): ToolDiagnostic[] {
  return [
    {
      severity: 'error',
      path: '/',
      message: 'Unsupported project schema. Create or open a NovelTea project.',
      category: 'Project schema',
    },
  ];
}

function diagnosticCode(diagnostic: ToolDiagnostic): string | undefined {
  return (diagnostic as ToolDiagnostic & { code?: string }).code;
}

function isPersistentRecoveryDiagnostic(diagnostic: ToolDiagnostic): boolean {
  const code = diagnosticCode(diagnostic);
  return (
    diagnostic.category === 'Project recovery' ||
    code?.startsWith('authoring.repair.') === true ||
    code?.startsWith('editor.recovery.') === true
  );
}

function metadataFlushFailureDiagnostics(
  diagnostics: readonly ToolDiagnostic[],
  message: string,
): ToolDiagnostic[] {
  if (diagnostics.length > 0) return [...diagnostics];
  return [
    createProjectValidationDiagnostic({
      code: 'editor.metadata.write-failed',
      severity: 'error',
      category: 'Project recovery',
      path: '/editor',
      message,
      boundaries: ['authoring'],
      ownerPaths: ['/editor'],
    }),
  ];
}

function collectWorkspaceProjectDiagnostics(
  document: unknown,
  persistentDiagnostics: readonly ToolDiagnostic[] = [],
  _nativeSession = useProjectStore.getState().nativeSession,
): ToolDiagnostic[] {
  // A deferred Use Disk / Keep Mine conflict is part of the current recovery
  // state, not a transient watcher event. Always include it in every Problems
  // projection, including debounced native validation and metadata refreshes.
  const unresolvedConflicts = Object.entries(
    editorProjectStateFromProject(document).recovery.saveUnitsById,
  )
    .filter(([, entry]) => entry.externalConflict)
    .map(([id, entry]) => externalConflictDiagnostic(id, entry.externalConflict!));
  return mergeEditorValidationDiagnostics(
    mergeEditorValidationDiagnostics(
      [...persistentDiagnostics, ...currentNativeProjectDiagnostics()],
      unresolvedConflicts,
    ),
    collectPendingInputDiagnostics(usePendingInputStore.getState()),
  );
}

function commandTouchedTests(paths: string[]) {
  return paths.some((path) => path === '/tests' || path.startsWith('/tests/'));
}

function projectSlug(value: string) {
  const slug = value
    .trim()
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, '-')
    .replace(/^-+|-+$/g, '');
  return slug.length > 0 ? slug : null;
}

function joinProjectPath(parent: string, child: string) {
  const separator = parent.includes('\\') && !parent.includes('/') ? '\\' : '/';
  return `${parent.replace(/[\\/]+$/, '')}${separator}${child}`;
}

interface WorkspaceAlert {
  title: string;
  message: string;
  repairCandidateId?: string;
  diagnostics?: ToolDiagnostic[];
  actionError?: string;
}

/** Keep the actionable source error, not the repeated native admission wrapper. */
function projectOpenDiagnosticDetails(diagnostics: readonly ToolDiagnostic[]) {
  const hasSourceLocation = diagnostics.some(
    (diagnostic) => diagnostic.sourcePath && diagnostic.line,
  );
  const seen = new Set<string>();
  const details: { message: string; location: string | null }[] = [];

  for (const diagnostic of diagnostics) {
    if (
      hasSourceLocation &&
      !diagnostic.line &&
      /^(?:Error:\s*)?Native Project open failed:\s*Invalid Project manifest YAML:\s*Invalid YAML document\.?/iu.test(
        diagnostic.message,
      )
    )
      continue;
    const message =
      diagnostic.category === 'Project source syntax' && diagnostic.line
        ? diagnostic.message.replace(/ at line \d+, column \d+:[\s\S]*$/u, '').trim()
        : diagnostic.message.trim();
    const location = diagnostic.sourcePath
      ? `${diagnostic.sourcePath}${diagnostic.line ? `:${diagnostic.line}${diagnostic.column ? `:${diagnostic.column}` : ''}` : ''}`
      : null;
    const identity = JSON.stringify([message, location]);
    if (!message || seen.has(identity)) continue;
    seen.add(identity);
    details.push({ message, location });
  }
  return details;
}

const nonTextInputTypes = new Set([
  'range',
  'checkbox',
  'radio',
  'button',
  'submit',
  'reset',
  'color',
  'file',
  'image',
]);

export function WorkspacePage() {
  const { t } = useTranslation('workspace');
  useEffect(() => startProjectConfigurationAutosave(), []);
  const [, setBusy] = useState(false);
  const [projectOpening, setProjectOpening] = useState(false);
  const [alert, setAlert] = useState<WorkspaceAlert | null>(null);
  const [candidateAiOpening, setCandidateAiOpening] = useState(false);
  const [commandPaletteOpen, setCommandPaletteOpen] = useState(false);
  const [newProjectOpen, setNewProjectOpen] = useState(false);
  const [newProjectName, setNewProjectName] = useState('New Project');
  const [newProjectDirectory, setNewProjectDirectory] = useState('');
  const [newProjectDirectoryEdited, setNewProjectDirectoryEdited] = useState(false);
  const [newProjectDefaultDirectory, setNewProjectDefaultDirectory] = useState('');
  const [newProjectCreating, setNewProjectCreating] = useState(false);
  const [newProjectError, setNewProjectError] = useState<string | null>(null);
  const [projectImportRequest, setProjectImportRequest] =
    useState<DesktopProjectImportRequest | null>(null);
  const [projectImportName, setProjectImportName] = useState('Imported Project');
  const [projectImportDirectory, setProjectImportDirectory] = useState('');
  const [projectImportDirectoryEdited, setProjectImportDirectoryEdited] = useState(false);
  const [projectImportBusy, setProjectImportBusy] = useState(false);
  const [projectImportError, setProjectImportError] = useState<string | null>(null);
  const [checkedStartupProjectImport, setCheckedStartupProjectImport] = useState(false);
  const [untrackedAssetFiles, setUntrackedAssetFiles] = useState<ProjectAssetAuditFile[]>([]);
  const [assetDiscoveryNotification, setAssetDiscoveryNotification] = useState<
    ProjectAssetAuditFile[]
  >([]);
  const [untrackedAssetDialogOpen, setUntrackedAssetDialogOpen] = useState(false);
  const [externalConflictBusy, setExternalConflictBusy] = useState(false);
  const [dismissedExternalConflict, setDismissedExternalConflict] = useState<string | null>(null);
  const lastObservedCommandId = useRef<string | null>(null);
  const didAttemptStartupRestore = useRef(false);
  const ignoredUntrackedAssetPaths = useRef<Set<string>>(new Set());
  const lastAssetAuditProjectFilePath = useRef<string | null>(null);
  const lastAssetAuditRequestId = useRef(0);
  const latestProjectFilePathRef = useRef<string | null>(null);
  const completingWindowClose = useRef(false);
  const projectImportRequestRef = useRef<DesktopProjectImportRequest | null>(null);
  const takeNextPendingProjectImportRef = useRef<() => Promise<void>>(async () => {});
  const persistentRecoveryDiagnosticsRef = useRef<ToolDiagnostic[]>([]);
  const externalSourceDiagnosticsRef = useRef<ToolDiagnostic[]>([]);
  const externalPhysicalSourceDiagnosticsRef = useRef<ToolDiagnostic[]>([]);
  const externalAssetDiagnosticsRef = useRef<ToolDiagnostic[]>([]);
  const validationReconciliationRef = useRef<Promise<{
    instance: string | null;
    revision: number | null;
    projection: number;
  } | null> | null>(null);
  const metadataFlushPromiseRef = useRef<Promise<boolean>>(Promise.resolve(true));
  const metadataFlushTimerRef = useRef<number | null>(null);
  const previewLocaleMetadataRef = useRef<{
    projectSessionId: string | null;
    locale: string | null;
    pending: boolean;
  } | null>(null);
  const imageThumbnailPrewarmRef = useRef<ImageThumbnailPrewarmCoordinator | null>(null);
  const flushProjectEditorMetadataRef = useRef<
    (reason: 'debounce' | 'close-project' | 'window-close' | 'switch-project') => Promise<boolean>
  >(async () => true);
  const bottomPanelRef = usePanelRef();
  const bottomPanelVisible = useBottomPanelStore((state) => state.visible);
  const bottomPanelSizePercent = useBottomPanelStore((state) => state.sizePercent);
  const setBottomPanelVisible = useBottomPanelStore((state) => state.setVisible);
  const setBottomPanelSizePercent = useBottomPanelStore((state) => state.setSizePercent);
  const checkComfyUiConnection = useComfyUiStore((state) => state.checkConnection);
  const comfyUiConfig = useComfyUiStore((state) => state.config);
  const setComfyUiProgress = useComfyUiStore((state) => state.setProgress);
  const updateComfyUiQueueProgress = useComfyUiQueueStore((state) => state.updateProgress);
  const clearComfyUiProjectQueue = useComfyUiQueueStore((state) => state.clearProject);
  const comfyUiQueueOrder = useComfyUiQueueStore((state) => state.order);
  const comfyUiJobsByPromptId = useComfyUiQueueStore((state) => state.jobsByPromptId);
  const beginComfyUiJob = useComfyUiQueueStore((state) => state.beginJob);
  const failComfyUiJob = useComfyUiQueueStore((state) => state.failJob);
  const removeComfyUiJob = useComfyUiQueueStore((state) => state.removeJob);
  const nextQueuedComfyUiJob = useComfyUiQueueStore((state) => state.nextQueuedJob);
  const appendComfyUiRevisions = useComfyUiGenerationStore((state) => state.appendRevisions);
  const clearComfyUiRevisions = useComfyUiGenerationStore((state) => state.clearProjectSession);
  const previewConnectionState = useWorkspaceStore((state) => state.previewConnectionState);
  const statusMessage = useWorkspaceStore((state) => state.statusMessage);
  const project = useProjectStore((state) => state.document);
  const previewLocale = project ? editorProjectStateFromProject(project).previewLocale : null;
  const projectPath = useProjectStore((state) => state.projectPath);
  const projectFilePath = useProjectStore((state) => state.projectFilePath);
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const projectRevision = useProjectStore((state) => state.projectRevision);
  const mutationPublication = useProjectStore((state) => state.lastMutationPublication);
  const projectDirty = useProjectStore(selectProjectDirty);
  const sourceBuffersById = useProjectSourceStore((state) => state.buffersById);
  const hasSourceDirty = Object.values(sourceBuffersById).some((buffer) => buffer.dirty);
  const hasPersistedSourceRecovery = project
    ? Object.keys(editorProjectStateFromProject(project).sourceRecoveryById).length > 0
    : false;
  const hasDraftDirty = useDraftDirtyStore((state) =>
    Object.values(state.entriesByKey).some((entry) => entry.dirty),
  );
  // Only the set of invalid input *paths* affects workspace diagnostics. Raw
  // numeric keystrokes should update their local control, not every panel.
  const pendingInputSignature = usePendingInputStore((state) =>
    Object.entries(state.entriesBySaveUnitId)
      .flatMap(([unit, byPath]) => Object.keys(byPath).map((path) => JSON.stringify([unit, path])))
      .sort()
      .join('|'),
  );
  const hasPendingInput = pendingInputSignature.length > 0;
  const saveDirty = useManualSaveDirty();
  const isSaving = useProjectStore((state) => state.isSaving);
  const loadProjectDocument = useProjectStore((state) => state.loadProjectDocument);
  const clearProjectDocument = useProjectStore((state) => state.clearProject);
  const markEditorMetadataPersisted = useProjectStore((state) => state.markEditorMetadataPersisted);
  const setProjectSaving = useProjectStore((state) => state.setSaving);
  const setProjectSaveError = useProjectStore((state) => state.setSaveError);
  const setProjectPath = useWorkspaceStore((state) => state.setProjectPath);
  const setProjectFilePath = useWorkspaceStore((state) => state.setProjectFilePath);
  const setProject = useWorkspaceStore((state) => state.setProject);
  const setDiagnostics = useWorkspaceStore((state) => state.setDiagnostics);
  const setLastPlaybackReport = useWorkspaceStore((state) => state.setLastPlaybackReport);
  const setLastExportResult = useWorkspaceStore((state) => state.setLastExportResult);
  const setStatusMessage = useWorkspaceStore((state) => state.setStatusMessage);
  const addTimelineEntry = useWorkspaceStore((state) => state.addTimelineEntry);
  const addRecentProject = useRecentProjectsStore((state) => state.addRecentProject);
  const restoreLastProjectOnStart = usePreferencesStore((state) => state.restoreLastProjectOnStart);
  const lastProjectPath = usePreferencesStore((state) => state.lastProjectPath);
  const defaultProjectDirectory = usePreferencesStore((state) => state.defaultProjectDirectory);
  const setLastProjectPath = usePreferencesStore((state) => state.setLastProjectPath);
  const openWorkbenchTab = useWorkbenchStore((state) => state.openTab);
  const closeProjectTabs = useWorkbenchStore((state) => state.closeProjectTabs);
  const commandHistory = useCommandStore((state) => state.history);
  const undoCommand = useCommandStore((state) => state.undo);
  const executeCommand = projectEdits.execute;
  const redoCommand = useCommandStore((state) => state.redo);
  const deletedAssetTrash = useAssetTrashStore((state) => state.deletedAssets);
  const forgetDeletedAsset = useAssetTrashStore((state) => state.forgetDeletedAsset);
  const clearAssetTrashProject = useAssetTrashStore((state) => state.clearProject);
  const resetCommandHistory = useCommandStore((state) => state.resetCommandHistory);
  const nodes = useMemo(() => buildProjectTree(project), [project]);
  const externalConflict = useMemo(() => {
    if (!project) return null;
    const recovery = editorProjectStateFromProject(project).recovery;
    const entry = Object.entries(recovery.saveUnitsById)
      .sort(([left], [right]) => left.localeCompare(right))
      .find(([, value]) => value.externalConflict);
    return entry?.[1].externalConflict
      ? { saveUnitId: entry[0], conflict: entry[1].externalConflict }
      : null;
  }, [project]);
  const externalConflictIdentity = externalConflict
    ? `${externalConflict.saveUnitId}:${JSON.stringify(externalConflict.conflict.externalFileRevisions)}:${JSON.stringify(externalConflict.conflict.conflictingPaths)}`
    : null;

  if (!imageThumbnailPrewarmRef.current) {
    imageThumbnailPrewarmRef.current = new ImageThumbnailPrewarmCoordinator();
  }

  // One recovery metadata clock for changes from content, draft and raw input.
  // The latest edit supersedes timers from every source of dirty state.
  const scheduleProjectEditorMetadataFlush = useCallback(() => {
    if (metadataFlushTimerRef.current !== null) window.clearTimeout(metadataFlushTimerRef.current);
    const timer = window.setTimeout(() => {
      if (metadataFlushTimerRef.current === timer) metadataFlushTimerRef.current = null;
      void flushProjectEditorMetadataRef.current('debounce');
    }, 500);
    metadataFlushTimerRef.current = timer;
    return timer;
  }, []);

  // Draft payload changes should extend the recovery debounce without causing
  // the whole workspace to rerender for every printable character.
  useEffect(
    () =>
      useDraftDirtyStore.subscribe((state, previous) => {
        if (
          state.entriesByKey === previous.entriesByKey ||
          !useProjectStore.getState().projectFilePath
        )
          return;
        scheduleProjectEditorMetadataFlush();
      }),
    [scheduleProjectEditorMetadataFlush],
  );

  // Invalid numeric text changes without changing its pending path. Refresh
  // crash recovery after the latest keystroke without publishing a workspace
  // render or mutating the authoritative Project document.
  useEffect(
    () =>
      usePendingInputStore.subscribe((state, previous) => {
        if (
          state.entriesBySaveUnitId === previous.entriesBySaveUnitId ||
          !useProjectStore.getState().projectFilePath
        )
          return;
        scheduleProjectEditorMetadataFlush();
      }),
    [scheduleProjectEditorMetadataFlush],
  );

  // Store subscriptions schedule timers outside React effect ownership. A
  // previously opened workspace must not keep an orphaned timer after unmount.
  useEffect(
    () => () => {
      if (metadataFlushTimerRef.current !== null) {
        window.clearTimeout(metadataFlushTimerRef.current);
        metadataFlushTimerRef.current = null;
      }
    },
    [],
  );

  useEffect(() => {
    imageThumbnailPrewarmRef.current?.publish(authoringProjectForEditor(project), projectSessionId);
  }, [project, projectSessionId]);

  useEffect(
    () => () => {
      imageThumbnailPrewarmRef.current?.cancel();
    },
    [],
  );

  useEffect(() => {
    latestProjectFilePathRef.current = projectFilePath;
  }, [projectFilePath]);

  useEffect(() => {
    if (defaultProjectDirectory) {
      setNewProjectDefaultDirectory(defaultProjectDirectory);
      return;
    }
    let mounted = true;
    void window.noveltea.getDefaultProjectDirectory().then((directory) => {
      if (mounted) setNewProjectDefaultDirectory(directory);
    });
    return () => {
      mounted = false;
    };
  }, [defaultProjectDirectory]);

  useEffect(() => {
    if (newProjectDirectoryEdited) return;
    const slug = projectSlug(newProjectName);
    if (!slug || !newProjectDefaultDirectory) return;
    setNewProjectDirectory(joinProjectPath(newProjectDefaultDirectory, slug));
  }, [newProjectDefaultDirectory, newProjectDirectoryEdited, newProjectName]);

  useEffect(() => {
    projectImportRequestRef.current = projectImportRequest;
  }, [projectImportRequest]);

  useEffect(() => {
    if (projectImportDirectoryEdited || !projectImportRequest) return;
    const slug = projectSlug(projectImportName);
    if (!slug || !newProjectDefaultDirectory) return;
    setProjectImportDirectory(joinProjectPath(newProjectDefaultDirectory, slug));
  }, [
    newProjectDefaultDirectory,
    projectImportDirectoryEdited,
    projectImportName,
    projectImportRequest,
  ]);

  function loadAuthoringDocument(
    document: unknown,
    savedDocument: unknown,
    editorState: EditorProjectState,
    projectPathValue: string | null,
    projectFilePathValue: string | null,
    projectSessionId: string | null,
    scriptSourcePaths: Record<string, string> | undefined,
    diagnostics: ToolDiagnostic[],
    nativeSession = false,
    nativeDirtyOwnerPaths?: import('../../shared/native-dirty-owner-paths').NativeDirtyOwnerPaths,
  ) {
    setProjectPath(projectPathValue);
    setProjectFilePath(projectFilePathValue);
    setProject(document);
    loadProjectDocument({
      document,
      nativeSession,
      nativeDirtyOwnerPaths,
      savedDocument,
      projectPath: projectPathValue,
      projectFilePath: projectFilePathValue,
      projectSessionId,
      scriptSourcePaths,
    });
    resetCommandHistory();
    restoreEditorProjectState(toJsonValue(document), projectFilePathValue, editorState);
    setDiagnostics(diagnostics);
    return diagnostics;
  }

  function refreshRecentProjectEntry(
    document: unknown,
    projectPathValue?: string | null,
    _projectFilePathValue?: string | null,
  ) {
    if (!projectPathValue) return;
    const entryPath = projectPathValue ?? projectPath ?? null;
    if (!entryPath) return;
    addRecentProject({
      projectPath: entryPath,
      projectName:
        typeof document === 'object' &&
        document !== null &&
        !Array.isArray(document) &&
        typeof (document as { project?: { name?: unknown } }).project?.name === 'string'
          ? ((document as { project: { name: string } }).project.name ?? null)
          : null,
    });
  }

  async function resolveNewProjectParentDirectory() {
    if (defaultProjectDirectory) return defaultProjectDirectory;
    if (newProjectDefaultDirectory) return newProjectDefaultDirectory;
    const directory = await window.noveltea.getDefaultProjectDirectory();
    setNewProjectDefaultDirectory(directory);
    return directory;
  }

  async function presentProjectImport(request: DesktopProjectImportRequest) {
    const parentDirectory = await resolveNewProjectParentDirectory();
    projectImportRequestRef.current = request;
    const name = request.suggestedName.trim() || t('projectImport.defaultName');
    const slug = projectSlug(name) ?? 'imported-project';
    setProjectImportName(name);
    setProjectImportDirectory(joinProjectPath(parentDirectory, slug));
    setProjectImportDirectoryEdited(false);
    setProjectImportError(null);
    setProjectImportRequest(request);
  }

  async function takeNextPendingProjectImport() {
    if (projectImportRequestRef.current) return;
    const request = await window.noveltea.takePendingProjectImport();
    if (request) await presentProjectImport(request);
  }

  takeNextPendingProjectImportRef.current = takeNextPendingProjectImport;

  async function dismissProjectImport() {
    setProjectImportRequest(null);
    projectImportRequestRef.current = null;
    setProjectImportError(null);
    await takeNextPendingProjectImport();
  }

  async function browseProjectImportDirectory() {
    const parentDirectory = await window.noveltea.selectDirectory({
      title: t('projectImport.selectParentTitle'),
      defaultPath: projectImportDirectory || (await resolveNewProjectParentDirectory()),
    });
    if (!parentDirectory) return;
    const slug = projectSlug(projectImportName) ?? 'imported-project';
    setProjectImportDirectory(joinProjectPath(parentDirectory, slug));
    setProjectImportDirectoryEdited(true);
    setProjectImportError(null);
  }

  async function completeProjectImport() {
    if (!projectImportRequest) return;
    const name = projectImportName.trim();
    const directory = projectImportDirectory.trim();
    if (!name) {
      setProjectImportError(t('projectImport.nameRequired'));
      return;
    }
    if (!projectSlug(name)) {
      setProjectImportError(t('projectImport.nameInvalid'));
      return;
    }
    if (!directory) {
      setProjectImportError(t('projectImport.directoryRequired'));
      return;
    }
    if (!(await flushProjectEditorMetadata('switch-project'))) return;

    setProjectImportBusy(true);
    setProjectImportError(null);
    try {
      const result = await window.noveltea.completeProjectImport({
        request: projectImportRequest,
        projectName: name,
        destination: directory,
      });
      if (!result.success || !result.projectPath) {
        setProjectImportError(result.error ?? t('projectImport.failed'));
        return;
      }
      setProjectImportRequest(null);
      projectImportRequestRef.current = null;
      await openProject(result.projectPath);
      const importedMessage = t('projectImport.importedStatus', { name });
      setStatusMessage(importedMessage);
      addTimelineEntry({ source: 'command', message: importedMessage, detail: result });
      await takeNextPendingProjectImport();
    } catch (error) {
      setProjectImportError(error instanceof Error ? error.message : t('projectImport.failed'));
    } finally {
      setProjectImportBusy(false);
    }
  }

  async function openNewProjectDialog() {
    const projectName = 'New Project';
    const parentDirectory = await resolveNewProjectParentDirectory();
    const slug = projectSlug(projectName) ?? 'new-project';
    setNewProjectName(projectName);
    setNewProjectDirectory(joinProjectPath(parentDirectory, slug));
    setNewProjectDirectoryEdited(false);
    setNewProjectError(null);
    setNewProjectOpen(true);
  }

  async function browseNewProjectDirectory() {
    const parentDirectory = await window.noveltea.selectDirectory({
      title: 'Select Parent Directory for New Project',
      defaultPath: newProjectDirectory || (await resolveNewProjectParentDirectory()),
    });
    if (!parentDirectory) return;
    const slug = projectSlug(newProjectName) ?? 'new-project';
    setNewProjectDirectory(joinProjectPath(parentDirectory, slug));
    setNewProjectDirectoryEdited(true);
    setNewProjectError(null);
  }

  async function createNewProject() {
    const name = newProjectName.trim();
    const directory = newProjectDirectory.trim();
    const slug = projectSlug(name);
    if (!name) {
      setNewProjectError('Project name is required.');
      return;
    }
    if (!slug) {
      setNewProjectError('Project name must contain at least one letter or number.');
      return;
    }
    if (!directory) {
      setNewProjectError('Project directory is required.');
      return;
    }
    setNewProjectCreating(true);
    setNewProjectError(null);
    try {
      const result = await window.noveltea.createProject({
        projectName: name,
        projectDirectory: directory,
      });
      if (!result.success || !result.projectFilePath) {
        setNewProjectError(result.error ?? 'Project creation failed.');
        return;
      }
      setNewProjectOpen(false);
      await openProject(result.projectPath ?? undefined);
      setStatusMessage(`Created project ${name}`);
      addTimelineEntry({ source: 'command', message: `Created project ${name}`, detail: result });
    } catch (error) {
      setNewProjectError(error instanceof Error ? error.message : 'Project creation failed.');
    } finally {
      setNewProjectCreating(false);
    }
  }

  async function performProjectEditorMetadataFlush(
    reason: 'debounce' | 'close-project' | 'window-close' | 'switch-project',
  ) {
    await flushStructuralCommandPersistence();
    const latestProject = useProjectStore.getState().document;
    const latestSavedProject = useProjectStore.getState().savedDocument;
    const latestProjectFilePath = useProjectStore.getState().projectFilePath;
    const latestProjectSessionId = useProjectStore.getState().projectSessionId;
    saveLocalEditorSessionSnapshot(latestProjectFilePath ?? null);
    if (!latestProject || !latestSavedProject || !latestProjectFilePath || !latestProjectSessionId)
      return true;
    const editorState = buildEditorProjectStateSnapshot();
    const result = await window.noveltea.saveProjectEditorMetadata(
      latestProjectSessionId,
      editorState,
      {},
    );
    if (!result.success) {
      const message = result.error ?? 'Editor recovery metadata save failed.';
      persistentRecoveryDiagnosticsRef.current = metadataFlushFailureDiagnostics(
        result.diagnostics,
        message,
      ).filter(isPersistentRecoveryDiagnostic);
      setDiagnostics(
        collectWorkspaceProjectDiagnostics(latestProject, persistentRecoveryDiagnosticsRef.current),
      );
      useBottomPanelStore.getState().setActivePanelId('problems');
      setStatusMessage(message);
      addTimelineEntry({ source: 'command', message, detail: result });
      return false;
    }
    const persistedEditorState = result.editorState ?? editorState;
    setLoadedEditorProjectState(persistedEditorState);
    markEditorMetadataPersisted(persistedEditorState);
    if (previewLocaleMetadataRef.current?.projectSessionId === latestProjectSessionId) {
      previewLocaleMetadataRef.current = {
        projectSessionId: latestProjectSessionId,
        locale: persistedEditorState.previewLocale,
        pending: false,
      };
    }
    if (reason !== 'debounce') {
      const message =
        reason === 'close-project'
          ? 'Saved editor recovery state before closing project'
          : reason === 'window-close'
            ? 'Saved editor recovery state before closing editor'
            : 'Saved editor recovery state before opening another project';
      addTimelineEntry({ source: 'command', message, detail: result });
    }
    return true;
  }

  function cancelScheduledProjectEditorMetadataFlush() {
    if (metadataFlushTimerRef.current === null) return;
    window.clearTimeout(metadataFlushTimerRef.current);
    metadataFlushTimerRef.current = null;
  }

  async function settleProjectEditorMetadataWrites() {
    cancelScheduledProjectEditorMetadataFlush();
    await metadataFlushPromiseRef.current;
  }

  function flushProjectEditorMetadata(
    reason: 'debounce' | 'close-project' | 'window-close' | 'switch-project',
  ) {
    cancelScheduledProjectEditorMetadataFlush();
    if (reason !== 'debounce') cancelSpeculativeGesture();
    const run = async () => {
      if (reason !== 'debounce') await flushSpeculativeGestures();
      return performProjectEditorMetadataFlush(reason);
    };
    const pending = metadataFlushPromiseRef.current.then(run, run);
    metadataFlushPromiseRef.current = pending;
    return pending;
  }
  flushProjectEditorMetadataRef.current = flushProjectEditorMetadata;

  async function cancelAndClearComfyUiProjectJobs(projectFilePathValue: string | null) {
    const queueState = useComfyUiQueueStore.getState();
    const projectJobs = queueState.order
      .map((promptId) => queueState.jobsByPromptId[promptId])
      .filter(
        (job) => job && (!projectFilePathValue || job.projectFilePath === projectFilePathValue),
      );
    const hasRunningJob = projectJobs.some(
      (job) => job.state === 'running' || job.state === 'finalizing',
    );
    if (hasRunningJob) await cancelComfyUiJob(useComfyUiStore.getState().config);
    clearComfyUiProjectQueue(projectFilePathValue);
    clearComfyUiRevisions();
  }

  const runAssetAudit = useCallback(
    async (projectOverride: unknown = useProjectStore.getState().document) => {
      const requestId = ++lastAssetAuditRequestId.current;
      const latestProjectFilePath = useProjectStore.getState().projectFilePath;
      const latestProjectSessionId = useProjectStore.getState().projectSessionId;
      if (!latestProjectFilePath || !latestProjectSessionId || !projectOverride) return;
      const result = await window.noveltea.auditProjectAssets(
        latestProjectSessionId,
        projectOverride,
      );
      if (!result.success) {
        const message = result.error ?? result.diagnostics[0]?.message ?? 'Asset audit failed.';
        setStatusMessage(message);
        return;
      }
      if (
        requestId !== lastAssetAuditRequestId.current ||
        latestProjectFilePath !== latestProjectFilePathRef.current ||
        latestProjectSessionId !== useProjectStore.getState().projectSessionId ||
        !useProjectStore.getState().document
      )
        return;
      const visibleFiles = result.untrackedFiles.filter(
        (file) => !ignoredUntrackedAssetPaths.current.has(file.projectRelativePath),
      );
      setUntrackedAssetFiles(visibleFiles);
      setAssetDiscoveryNotification(
        undisclosedAssetCandidates(latestProjectFilePath, visibleFiles),
      );
    },
    [setStatusMessage],
  );

  async function openCandidateAiRepair() {
    const id = alert?.repairCandidateId;
    if (!id || candidateAiOpening) return;
    setCandidateAiOpening(true);
    try {
      await useCandidateRepairStore.getState().load(id);
      // The candidate observer may already be loading the same source. Wait
      // for its result rather than building a prompt with an unknown revision.
      if (useCandidateRepairStore.getState().entries[id]?.loading)
        await new Promise<void>((resolve) => {
          const unsubscribe = useCandidateRepairStore.subscribe((state) => {
            if (!state.entries[id]?.loading) {
              unsubscribe();
              resolve();
            }
          });
          if (!useCandidateRepairStore.getState().entries[id]?.loading) {
            unsubscribe();
            resolve();
          }
        });
      const candidate = useCandidateRepairStore.getState().entries[id];
      if (
        !candidate?.source ||
        candidate.admitted ||
        candidate.diagnosticsNeedRefresh ||
        candidate.buffer !== candidate.source.text ||
        !useRepairPromptStore.getState().request({ kind: 'candidate', id, scope: 'errors' })
      ) {
        setAlert((current) =>
          current?.repairCandidateId === id
            ? {
                ...current,
                actionError: candidate?.error ?? t('candidateRepair.errors.aiUnavailable'),
              }
            : current,
        );
        return;
      }
      setAlert(null);
    } catch (error) {
      setAlert((current) =>
        current?.repairCandidateId === id
          ? {
              ...current,
              actionError:
                error instanceof Error ? error.message : t('candidateRepair.errors.aiUnavailable'),
            }
          : current,
      );
    } finally {
      setCandidateAiOpening(false);
    }
  }

  async function closeProject() {
    if (!(await flushProjectEditorMetadata('close-project'))) return;
    if (projectSessionId) await window.noveltea.stopProjectWorkspaceWatcher(projectSessionId);
    // Native Undo/Redo archives belong to the native journal; the legacy
    // trash purge must not run when closing its certification session.
    if (projectSessionId && useCommandStore.getState().nativeWorkingRevision === null)
      await window.noveltea.purgeProjectTrash(projectSessionId);
    await cancelAndClearComfyUiProjectJobs(projectFilePath);
    await window.noveltea.closeActiveProject();
    refreshRecentProjectEntry(project, projectPath, projectFilePath);
    if (projectFilePath) clearAssetTrashProject(projectFilePath);
    clearLocalEditorSessionSnapshot();
    setLastProjectPath(null);
    clearProjectDocument();
    usePendingInputStore.getState().resetPendingInputs();
    resetCommandHistory();
    closeProjectTabs();
    usePreviewManagerStore.getState().clearPreviewDiagnostics();
    saveLocalEditorSessionSnapshot(null);
    setProjectPath(null);
    setProjectFilePath(null);
    setProject(null);
    validationReconciliationRef.current = null;
    externalSourceDiagnosticsRef.current = [];
    externalPhysicalSourceDiagnosticsRef.current = [];
    externalAssetDiagnosticsRef.current = [];
    setDiagnostics([]);
    setLastPlaybackReport(null);
    setLastExportResult(null);
    ignoredUntrackedAssetPaths.current = new Set();
    setUntrackedAssetFiles([]);
    setAssetDiscoveryNotification([]);
    setUntrackedAssetDialogOpen(false);
    setStatusMessage('No project loaded');
    addTimelineEntry({ source: 'command', message: 'Closed project' });
  }

  async function openProject(
    projectPathOverride?: string,
    readyCandidate?: { repairCandidateId: string; readyRevision: string },
  ): Promise<boolean> {
    beginProjectOpenRequest();
    const dir = projectPathOverride ?? (await window.noveltea.selectProjectDirectory());
    if (!dir) return false;
    setProjectOpening(true);
    let candidateAdmitted = false;
    try {
      // Let the loading indicator render before potentially expensive Project work.
      await new Promise<void>((resolve) => window.setTimeout(resolve, 0));
      if (!(await flushProjectEditorMetadata('switch-project'))) return false;
      if (Object.keys(useWorkbenchStore.getState().tabsById).length > 0)
        saveLocalEditorSessionSnapshot(projectFilePath ?? null);
      const loaded = await window.noveltea.openProject(readyCandidate ?? dir);
      await useTemplateRegistryStore
        .getState()
        .ensureLoaded()
        .catch(() => []);
      if (!loaded.success || !loaded.contentProject || !loaded.editorState) {
        if (loaded.repairCandidateId) {
          useCandidateRepairStore
            .getState()
            .register(
              loaded.repairCandidateId,
              loaded.projectPath,
              loaded.repairCandidateRecognition ?? 'weak',
              loaded.diagnostics,
            );
          void useCandidateRepairStore.getState().observe(loaded.repairCandidateId);
        }
        if (!useProjectStore.getState().document) {
          closeProjectTabs();
          setDiagnostics(
            loaded.repairCandidateId
              ? []
              : loaded.diagnostics.length > 0
                ? loaded.diagnostics
                : unsupportedProjectDiagnostics(),
          );
        }
        const reason = loaded.diagnostics.find((entry) => entry.severity === 'error')?.message;
        const unsupported = loaded.diagnostics.some((entry) =>
          /unsupported.*(?:schema|format)|(?:schema|format).*unsupported/iu.test(entry.message),
        );
        setStatusMessage(
          unsupported ? 'Unsupported project schema' : (reason ?? 'Project could not be opened'),
        );
        setAlert({
          title: unsupported ? 'Project format is not supported' : 'Unable to open Project',
          message: unsupported
            ? 'This project was created with an older or unsupported NovelTea format and cannot be opened by this version of the editor.'
            : (reason ?? 'The Project could not be admitted. Its source files were not changed.'),
          repairCandidateId: loaded.repairCandidateId,
          diagnostics: loaded.repairCandidateId ? loaded.diagnostics : undefined,
        });
        return false;
      }
      candidateAdmitted = true;
      await cancelAndClearComfyUiProjectJobs(projectFilePath);
      let reconstructed = reconstructEditorProject(
        toJsonValue(loaded.savedContentProject ?? loaded.contentProject),
        toJsonValue(loaded.contentProject),
        loaded.nativeWorkingRevision !== undefined
          ? nativeEditorLocalState(loaded.editorState)
          : loaded.editorState,
        loaded.repairs ?? [],
        {
          currentFileRevisions: loaded.recoveryFileRevisions,
        },
      );
      if (loaded.nativeWorkingRevision !== undefined && loaded.nativeRecoveredContentProject) {
        reconstructed = adoptNativeRecoveredProject(
          reconstructed,
          toJsonValue(loaded.nativeRecoveredContentProject),
          loaded.nativeRecoveredConflicts,
          loaded.nativeRecoveredInvalidDrafts,
        );
      }
      validationReconciliationRef.current = null;
      externalSourceDiagnosticsRef.current = [];
      externalPhysicalSourceDiagnosticsRef.current = [];
      externalAssetDiagnosticsRef.current = [];
      persistentRecoveryDiagnosticsRef.current = [
        ...loaded.diagnostics,
        ...reconstructed.diagnostics,
      ].filter(isPersistentRecoveryDiagnostic);
      const diagnostics = collectWorkspaceProjectDiagnostics(
        reconstructed.workingDocument,
        persistentRecoveryDiagnosticsRef.current,
        loaded.nativeWorkingRevision !== undefined,
      );
      closeProjectTabs();
      usePreviewManagerStore.getState().clearPreviewDiagnostics();
      loadAuthoringDocument(
        reconstructed.workingDocument,
        reconstructed.savedDocument,
        reconstructed.editorState,
        loaded.projectPath,
        loaded.projectFilePath,
        loaded.projectSessionId ?? null,
        loaded.scriptSourcePaths,
        diagnostics,
        loaded.nativeWorkingRevision !== undefined,
        loaded.nativeDirtyOwnerPaths,
      );
      if (loaded.nativeWorkingRevision !== undefined)
        useCommandStore.getState().enableNativeCommandMode(loaded.nativeWorkingRevision);
      // A successfully opened Project supersedes its temporary raw repair
      // views and candidate-only diagnostics; unrelated candidates remain.
      const admittedCandidates = Object.values(useCandidateRepairStore.getState().entries)
        .filter((entry) => entry.root === loaded.projectPath)
        .map((entry) => entry.id);
      useCandidateRepairStore.getState().revokeRoot(loaded.projectPath);
      useWorkbenchStore.getState().discardRepairCandidateTabs(admittedCandidates);
      for (const id of admittedCandidates) useCandidateRepairStore.getState().release(id);
      refreshRecentProjectEntry(
        reconstructed.workingDocument,
        loaded.projectPath,
        loaded.projectFilePath,
      );
      setLastProjectPath(loaded.projectPath);
      const recoveryWarnings = loaded.diagnostics.filter(
        (diagnostic) =>
          diagnostic.severity === 'warning' &&
          (diagnosticCode(diagnostic) === 'editor.recovery.local-quarantined' ||
            diagnosticCode(diagnostic) === 'native.recovery.quarantined'),
      );
      if (recoveryWarnings.length) {
        setAlert({
          title: 'Project recovery requires attention',
          message: recoveryWarnings.map((diagnostic) => diagnostic.message).join('\n\n'),
        });
      }
      setStatusMessage(
        diagnostics.some((diagnostic) => diagnostic.severity === 'error')
          ? 'Project loaded with diagnostics'
          : 'Project loaded',
      );
      return true;
    } catch (error) {
      const message = error instanceof Error ? error.message : 'Project open failed';
      if (candidateAdmitted) {
        clearProjectDocument();
        usePendingInputStore.getState().resetPendingInputs();
        resetCommandHistory();
        closeProjectTabs();
        setProjectPath(null);
        setProjectFilePath(null);
        setProject(null);
        setDiagnostics([]);
      }
      if (message.includes('Native Project') || message.includes('Native recovery')) {
        setAlert({
          title: 'Native project recovery requires attention',
          message: `${message}\n\nUnsaved recovery files were preserved. Resolve any changed source on disk and reopen the Project.`,
        });
      } else if (readyCandidate) {
        setAlert({ title: 'Project Candidate changed', message });
      } else if (projectPathOverride) {
        // An Open failure may be caused by local recovery or renderer projection,
        // not a missing Project. Recent entries are removed only by the user's
        // explicit Remove action; never erase the retry path on failure.
        setAlert({
          title: 'Unable to open project',
          message: `The Project could not be opened. It remains in Recent Projects.\n\n${message}`,
        });
      }
      setStatusMessage(message);
      return false;
    } finally {
      setProjectOpening(false);
    }
  }

  useEffect(
    () =>
      window.noveltea.onRepairCandidateStatus((status) => {
        useCandidateRepairStore.getState().applyStatus(status);
      }),
    [],
  );

  useEffect(() => {
    const unsubscribe = subscribeComfyUiProgress((progress) => {
      setComfyUiProgress(progress);
      updateComfyUiQueueProgress(progress);
    });
    return unsubscribe;
  }, [setComfyUiProgress, updateComfyUiQueueProgress]);

  useEffect(() => {
    const job = nextQueuedComfyUiJob();
    if (!job) return;
    beginComfyUiJob(job.promptId);
    void (async () => {
      try {
        const response =
          job.kind === 'generate'
            ? await generateComfyUiImage(job.config, job.request)
            : await editComfyUiImage(job.config, job.request);
        if (!response.success)
          throw new Error(`ComfyUI image job failed: ${bestComfyUiErrorMessage(response)}`);
        const revisions: GeneratedImageRevision[] = response.assets.map((item) => ({
          id: `${item.promptId}:${item.projectRelativePath}:${Date.now()}:${Math.random().toString(36).slice(2)}`,
          asset: item.asset,
          promptId: item.promptId,
          workflowId: item.workflowId,
          mode: job.kind,
          prompt: item.prompt,
          seed: item.seed,
          projectRelativePath: item.projectRelativePath,
          absolutePath: item.absolutePath,
          previewUrl: item.previewUrl,
          createdAt: item.createdAt,
        }));
        for (const revision of revisions)
          ignoredUntrackedAssetPaths.current.add(revision.projectRelativePath);
        appendComfyUiRevisions(job.tabId, revisions);
        removeComfyUiJob(job.promptId);
      } catch (error) {
        const latest = useComfyUiQueueStore.getState().jobsByPromptId[job.promptId];
        if (latest?.state === 'interrupted') return;
        failComfyUiJob(
          job.promptId,
          error instanceof Error ? error.message : 'ComfyUI image job failed.',
        );
      }
    })();
  }, [
    appendComfyUiRevisions,
    beginComfyUiJob,
    comfyUiJobsByPromptId,
    comfyUiQueueOrder,
    failComfyUiJob,
    nextQueuedComfyUiJob,
    removeComfyUiJob,
  ]);

  useEffect(() => {
    clearComfyUiProjectQueue(projectFilePath);
  }, [clearComfyUiProjectQueue, projectFilePath]);

  const publishNativeExternalResult = useCallback(
    (result: NativeAuthoringPatchResult) => {
      const state = useProjectStore.getState();
      if (!state.document || !state.savedDocument || !state.projectSessionId)
        throw new Error('Native reconciliation has no active editor Project.');
      const snapshot = buildEditorProjectStateSnapshot();
      const reconciled = projectNativeExternalResult({
        saved: state.savedDocument,
        working: state.document,
        recovery: snapshot.recovery,
        result,
      });
      const workingTracked = editorProjectStateFromProject(reconciled.working);
      const savedTracked = editorProjectStateFromProject(reconciled.saved);
      const workingEditorState: EditorProjectState = {
        ...snapshot,
        chapters: workingTracked.chapters,
        tags: workingTracked.tags,
        recordMetadata: workingTracked.recordMetadata,
        recovery: reconciled.recovery,
      };
      const savedEditorState: EditorProjectState = {
        ...snapshot,
        chapters: savedTracked.chapters,
        tags: savedTracked.tags,
        recordMetadata: savedTracked.recordMetadata,
        recovery: reconciled.recovery,
      };
      const working = mergeEditorProjectState(reconciled.working, workingEditorState);
      const saved = mergeEditorProjectState(reconciled.saved, savedEditorState);
      if (
        !useProjectStore.getState().publishExternalReconciliation({
          document: working,
          savedDocument: saved,
          scriptSourcePaths: state.scriptSourcePaths,
          affectedPaths: reconciled.affectedPaths,
          nativeDirtyOwnerPaths: result.dirtyOwnerPaths,
        })
      )
        throw new Error('Native reconciliation produced an inadmissible editor Project.');
      setLoadedEditorProjectState(workingEditorState);
      externalSourceDiagnosticsRef.current = [];
      setProject(working as AuthoringProject);
      const conflicts = Object.entries(reconciled.recovery.saveUnitsById)
        .filter(([, entry]) => entry.externalConflict)
        .map(([id, entry]) => externalConflictDiagnostic(id, entry.externalConflict!));
      setDiagnostics(
        collectWorkspaceProjectDiagnostics(working, [
          ...persistentRecoveryDiagnosticsRef.current,
          ...externalPhysicalSourceDiagnosticsRef.current,
          ...externalAssetDiagnosticsRef.current,
          ...conflicts,
        ]),
      );
      if (conflicts.length) {
        useBottomPanelStore.getState().setActivePanelId('problems');
        setBottomPanelVisible(true);
      }
      setStatusMessage(
        conflicts.length
          ? 'External changes require conflict resolution'
          : 'Reloaded external project changes',
      );
    },
    [setBottomPanelVisible, setDiagnostics, setProject, setStatusMessage],
  );

  useEffect(() => {
    const currentProjectFilePath = projectFilePath ?? null;
    if (lastAssetAuditProjectFilePath.current !== currentProjectFilePath) {
      ignoredUntrackedAssetPaths.current = new Set();
      setAssetDiscoveryNotification([]);
      lastAssetAuditProjectFilePath.current = currentProjectFilePath;
    }
    const currentProject = useProjectStore.getState().document;
    if (!projectFilePath || !projectPath || !projectSessionId || !currentProject) {
      setUntrackedAssetFiles([]);
      setAssetDiscoveryNotification([]);
      setUntrackedAssetDialogOpen(false);
      return;
    }
    void window.noveltea.startProjectWorkspaceWatcher(projectSessionId);
    void runAssetAudit(currentProject);
    return () => {
      void window.noveltea.stopProjectWorkspaceWatcher(projectSessionId);
    };
  }, [projectFilePath, projectPath, projectSessionId, runAssetAudit]);

  useEffect(
    () =>
      window.noveltea.onProjectWorkspaceChanged((event) => {
        const latestProject = useProjectStore.getState().document;
        const latestSavedProject = useProjectStore.getState().savedDocument;
        const latestProjectFilePath = useProjectStore.getState().projectFilePath;
        const latestProjectSessionId = useProjectStore.getState().projectSessionId;
        if (
          !latestProject ||
          !latestSavedProject ||
          !latestProjectFilePath ||
          !latestProjectSessionId ||
          event.projectSessionId !== latestProjectSessionId ||
          latestProjectFilePathRef.current !== latestProjectFilePath
        )
          return;
        const authoring = event.authoring;
        if (
          event.workingSourceChanged &&
          useCommandStore.getState().nativeWorkingRevision !== null
        ) {
          void useProjectSourceStore
            .getState()
            .flushNativeStages()
            .then((flushed) => {
              if (!flushed)
                return {
                  ok: false,
                  projectChanged: false,
                  diagnostics: [
                    { severity: 'error' as const, message: 'Native text source staging failed.' },
                  ],
                  warnings: [] as { sourcePath: string; message: string }[],
                };
              return useCommandStore.getState().importNativeWorkingSourcesAsync((result) => {
                if (useProjectStore.getState().projectSessionId !== latestProjectSessionId)
                  throw new Error('Working-source import completed for a superseded Project.');
                publishNativeExternalResult(result);
              });
            })
            .then((imported) => {
              if (useProjectStore.getState().projectSessionId !== latestProjectSessionId) return;
              if (!imported.ok || imported.warnings?.length) {
                externalSourceDiagnosticsRef.current = imported.warnings?.length
                  ? imported.warnings.map(({ sourcePath, message }) => ({
                      ...createProjectValidationDiagnostic({
                        code: 'editor.working-source.reconciliation-required',
                        severity: 'error',
                        category: 'External working source',
                        path:
                          nativeExternalOwnerPath(
                            nativeOwnersForChangedSources([sourcePath])[0] ?? 'project',
                          ) || '/',
                        message,
                        boundaries: ['authoring'],
                      }),
                      observedAgainst: 'working-file' as const,
                      sourcePath,
                    }))
                  : [
                      {
                        ...createProjectValidationDiagnostic({
                          code: 'editor.working-source.import-failed',
                          severity: 'error',
                          category: 'External working source',
                          path: '/',
                          message:
                            imported.diagnostics[0]?.message ?? 'Working-source import failed.',
                          boundaries: ['authoring'],
                        }),
                        observedAgainst: 'working-file' as const,
                      },
                    ];
              } else {
                externalSourceDiagnosticsRef.current = [];
              }
              const current = useProjectStore.getState().document;
              if (current)
                setDiagnostics(
                  collectWorkspaceProjectDiagnostics(current, [
                    ...persistentRecoveryDiagnosticsRef.current,
                    ...externalSourceDiagnosticsRef.current,
                    ...externalPhysicalSourceDiagnosticsRef.current,
                    ...externalAssetDiagnosticsRef.current,
                    ...Object.entries(buildEditorProjectStateSnapshot().recovery.saveUnitsById)
                      .filter(([, entry]) => entry.externalConflict)
                      .map(([id, entry]) =>
                        externalConflictDiagnostic(id, entry.externalConflict!),
                      ),
                  ]),
                );
              if (!imported.ok || imported.warnings?.length)
                setStatusMessage('External working-source changes require attention');
              else if (imported.projectChanged)
                setStatusMessage('Imported external working-source changes');
            });
        }
        if (useCommandStore.getState().nativeWorkingRevision !== null) {
          if ((event.sourceChangedPaths?.length ?? 0) > 0 || event.assetChangedPaths.length > 0)
            void useProjectSourceStore.getState().reconcileExternal(latestProjectSessionId);
          const sourceDiagnosticUpdate =
            (event.sourceChangedPaths?.length ?? 0) > 0 || event.sourceDiagnostics !== undefined;
          const assetDiagnosticUpdate =
            event.assetChangedPaths.length > 0 || event.assetDiagnostics !== undefined;
          // An Asset's physical bytes can change without an authored source
          // revision. The native graph/preview must refresh for that observer
          // generation as well, rather than reusing its previous resource proof.
          if ((event.sourceChangedPaths?.length ?? 0) > 0 || event.assetChangedPaths.length > 0)
            void refreshAuthoringDependencyGraphProjectSources();
          if (sourceDiagnosticUpdate)
            externalPhysicalSourceDiagnosticsRef.current = (event.sourceDiagnostics ?? []).map(
              (diagnostic) => ({ ...diagnostic, observedAgainst: 'disk' as const }),
            );
          if (assetDiagnosticUpdate)
            externalAssetDiagnosticsRef.current = (event.assetDiagnostics ?? []).map(
              (diagnostic) => ({ ...diagnostic, observedAgainst: 'disk' as const }),
            );
          if (sourceDiagnosticUpdate || assetDiagnosticUpdate) {
            setDiagnostics(
              collectWorkspaceProjectDiagnostics(latestProject, [
                ...persistentRecoveryDiagnosticsRef.current,
                ...externalSourceDiagnosticsRef.current,
                ...externalPhysicalSourceDiagnosticsRef.current,
                ...externalAssetDiagnosticsRef.current,
                ...Object.entries(buildEditorProjectStateSnapshot().recovery.saveUnitsById)
                  .filter(([, entry]) => entry.externalConflict)
                  .map(([id, entry]) => externalConflictDiagnostic(id, entry.externalConflict!)),
              ]),
            );
            if (
              externalPhysicalSourceDiagnosticsRef.current.length ||
              externalAssetDiagnosticsRef.current.length
            ) {
              useBottomPanelStore.getState().setActivePanelId('problems');
              setBottomPanelVisible(true);
            }
          }
          const owners = [
            ...(event.nativeReconciliationOwners ?? []),
            ...nativeOwnersForChangedSources(event.authoringChangedPaths),
            ...[
              ...new Set([...(event.sourceChangedPaths ?? []), ...event.assetChangedPaths]),
            ].flatMap((path) => {
              const owner = nativeTextReconciliationOwner(path);
              return owner ? [owner] : [];
            }),
          ];
          if (owners.length) {
            const instance = useProjectStore.getState().projectInstanceId;
            validationReconciliationRef.current = useCommandStore
              .getState()
              .reconcileNativeExternalAsync(owners, (result) => {
                if (
                  useProjectStore.getState().projectSessionId !== latestProjectSessionId ||
                  useProjectStore.getState().projectInstanceId !== instance
                )
                  throw new Error('External reconciliation completed for a superseded Project.');
                publishNativeExternalResult(result);
              })
              .then((result) => {
                if (
                  useProjectStore.getState().projectSessionId !== latestProjectSessionId ||
                  useProjectStore.getState().projectInstanceId !== instance
                )
                  return null;
                if (!result.ok) {
                  externalSourceDiagnosticsRef.current = [
                    createProjectValidationDiagnostic({
                      code: 'editor.native-external.reconciliation-failed',
                      severity: 'error',
                      category: 'External project source',
                      path:
                        nativeExternalOwnerPath(result.diagnostics[0]?.path ?? owners[0]!) || '/',
                      message: result.diagnostics[0]?.message ?? 'Native reconciliation rejected.',
                      boundaries: ['authoring'],
                      ownerPaths: [
                        nativeExternalOwnerPath(result.diagnostics[0]?.path ?? owners[0]!) || '/',
                      ],
                    }),
                  ];
                  setDiagnostics(
                    collectWorkspaceProjectDiagnostics(useProjectStore.getState().document, [
                      ...persistentRecoveryDiagnosticsRef.current,
                      ...externalSourceDiagnosticsRef.current,
                      ...externalPhysicalSourceDiagnosticsRef.current,
                      ...externalAssetDiagnosticsRef.current,
                      ...Object.entries(buildEditorProjectStateSnapshot().recovery.saveUnitsById)
                        .filter(([, entry]) => entry.externalConflict)
                        .map(([id, entry]) =>
                          externalConflictDiagnostic(id, entry.externalConflict!),
                        ),
                    ]),
                  );
                  useBottomPanelStore.getState().setActivePanelId('problems');
                  setBottomPanelVisible(true);
                  setStatusMessage('External project changes require attention');
                } else if (externalSourceDiagnosticsRef.current.length > 0) {
                  externalSourceDiagnosticsRef.current = [];
                  const current = useProjectStore.getState().document;
                  if (current)
                    setDiagnostics(
                      collectWorkspaceProjectDiagnostics(current, [
                        ...persistentRecoveryDiagnosticsRef.current,
                        ...externalPhysicalSourceDiagnosticsRef.current,
                        ...externalAssetDiagnosticsRef.current,
                        ...Object.entries(buildEditorProjectStateSnapshot().recovery.saveUnitsById)
                          .filter(([, entry]) => entry.externalConflict)
                          .map(([id, entry]) =>
                            externalConflictDiagnostic(id, entry.externalConflict!),
                          ),
                      ]),
                    );
                }
                if (result.ok && event.assetChangedPaths.length) {
                  const current = useProjectStore.getState().document;
                  if (current) void runAssetAudit(current as AuthoringProject);
                }
                if (result.ok) void invalidateNativeProjectDiagnostics();
                return result.ok
                  ? {
                      instance,
                      revision: useCommandStore.getState().nativeWorkingRevision,
                      projection: useProjectStore.getState().projectRevision,
                    }
                  : null;
              });
          } else if (event.assetChangedPaths.length) {
            void runAssetAudit(latestProject);
            void invalidateNativeProjectDiagnostics();
          } else if (event.sourceChangedPaths?.length) {
            void invalidateNativeProjectDiagnostics();
          }
          return;
        }
        if ((event.sourceChangedPaths?.length ?? 0) > 0 || event.assetChangedPaths.length > 0)
          void useProjectSourceStore.getState().reconcileExternal(latestProjectSessionId);
        if ((event.sourceChangedPaths?.length ?? 0) > 0)
          void refreshAuthoringDependencyGraphProjectSources();
        const sourceAuditChanged = (event.sourceChangedPaths?.length ?? 0) > 0;
        const hadSourceDiagnostics = externalPhysicalSourceDiagnosticsRef.current.length > 0;
        if (sourceAuditChanged) {
          externalPhysicalSourceDiagnosticsRef.current = [...(event.sourceDiagnostics ?? [])];
          if (externalPhysicalSourceDiagnosticsRef.current.length > 0) {
            setDiagnostics(
              collectWorkspaceProjectDiagnostics(latestProject, [
                ...persistentRecoveryDiagnosticsRef.current,
                ...externalSourceDiagnosticsRef.current,
                ...externalPhysicalSourceDiagnosticsRef.current,
                ...externalAssetDiagnosticsRef.current,
              ]),
            );
            useBottomPanelStore.getState().setActivePanelId('problems');
            setBottomPanelVisible(true);
            setStatusMessage('Project source changes require attention');
          }
        }
        const assetAuditChanged = event.assetChangedPaths.length > 0;
        const assetDiagnosticsChanged = assetAuditChanged || event.assetDiagnostics !== undefined;
        const hadAssetDiagnostics = externalAssetDiagnosticsRef.current.length > 0;
        if (assetDiagnosticsChanged) {
          externalAssetDiagnosticsRef.current = [...(event.assetDiagnostics ?? [])];
          if (externalAssetDiagnosticsRef.current.length > 0) {
            setDiagnostics(
              collectWorkspaceProjectDiagnostics(latestProject, [
                ...persistentRecoveryDiagnosticsRef.current,
                ...externalSourceDiagnosticsRef.current,
                ...externalAssetDiagnosticsRef.current,
              ]),
            );
            useBottomPanelStore.getState().setActivePanelId('problems');
            setBottomPanelVisible(true);
            setStatusMessage('Asset source changes require attention');
          }
        }
        if (!authoring) {
          if (assetAuditChanged) void runAssetAudit(latestProject);
          if (
            sourceAuditChanged &&
            hadSourceDiagnostics &&
            externalPhysicalSourceDiagnosticsRef.current.length === 0
          ) {
            setDiagnostics(
              collectWorkspaceProjectDiagnostics(latestProject, [
                ...persistentRecoveryDiagnosticsRef.current,
                ...externalSourceDiagnosticsRef.current,
                ...externalAssetDiagnosticsRef.current,
              ]),
            );
            setStatusMessage('Project source is valid again');
          }
          if (
            assetDiagnosticsChanged &&
            hadAssetDiagnostics &&
            externalAssetDiagnosticsRef.current.length === 0
          ) {
            setDiagnostics(
              collectWorkspaceProjectDiagnostics(latestProject, [
                ...persistentRecoveryDiagnosticsRef.current,
                ...externalSourceDiagnosticsRef.current,
              ]),
            );
            setStatusMessage('Asset source is valid again');
          }
          return;
        }

        if (!authoring.success) {
          if (assetAuditChanged) void runAssetAudit(latestProject);
          externalSourceDiagnosticsRef.current = authoring.diagnostics.map((diagnostic) => ({
            ...diagnostic,
            category: 'External project source',
            message: `External project changes could not be loaded: ${diagnostic.message}`,
          }));
          setDiagnostics(
            collectWorkspaceProjectDiagnostics(latestProject, [
              ...persistentRecoveryDiagnosticsRef.current,
              ...externalSourceDiagnosticsRef.current,
              ...externalAssetDiagnosticsRef.current,
            ]),
          );
          useBottomPanelStore.getState().setActivePanelId('problems');
          setBottomPanelVisible(true);
          setStatusMessage('External project changes contain unreadable source files');
          return;
        }

        if (!shouldReconcileProjectWorkspaceWatchEvent(event)) {
          useProjectStore.getState().refreshWorkspaceSources({
            scriptSourcePaths: authoring.scriptSourcePaths,
          });
          if (externalSourceDiagnosticsRef.current.length > 0) {
            externalSourceDiagnosticsRef.current = [];
            setDiagnostics(
              collectWorkspaceProjectDiagnostics(latestProject, [
                ...persistentRecoveryDiagnosticsRef.current,
                ...externalAssetDiagnosticsRef.current,
                ...authoring.diagnostics,
              ]),
            );
            setStatusMessage('External project source is valid again');
          }
          if (assetAuditChanged) void runAssetAudit(latestProject);
          return;
        }

        try {
          const snapshot = buildEditorProjectStateSnapshot();
          const externalDocument = applyProjectMutationValues(
            latestSavedProject,
            authoring.externalValueByPath,
          );
          const reconciliation = reconcileExternalProjectChange({
            baseDocument: latestSavedProject,
            localDocument: latestProject,
            externalDocument,
            recovery: snapshot.recovery,
            externalFileRevisions: authoring.fileRevisions,
          });
          const workingTrackedEditor = editorProjectStateFromProject(
            reconciliation.workingDocument,
          );
          const savedTrackedEditor = editorProjectStateFromProject(reconciliation.savedDocument);
          const workingEditorState: EditorProjectState = {
            ...snapshot,
            chapters: workingTrackedEditor.chapters,
            tags: workingTrackedEditor.tags,
            recordMetadata: workingTrackedEditor.recordMetadata,
            recovery: reconciliation.recovery,
          };
          const savedEditorState: EditorProjectState = {
            ...snapshot,
            chapters: savedTrackedEditor.chapters,
            tags: savedTrackedEditor.tags,
            recordMetadata: savedTrackedEditor.recordMetadata,
            recovery: reconciliation.recovery,
          };
          const workingDocument = mergeEditorProjectState(
            reconciliation.workingDocument,
            workingEditorState,
          );
          const savedDocument = mergeEditorProjectState(
            reconciliation.savedDocument,
            savedEditorState,
          );
          setLoadedEditorProjectState(workingEditorState);
          const published = useProjectStore.getState().publishExternalReconciliation({
            document: workingDocument,
            savedDocument,
            scriptSourcePaths: authoring.scriptSourcePaths,
            affectedPaths: reconciliation.externalChangedPaths,
          });
          if (!published)
            throw new Error('External project candidate was not structurally admissible.');
          externalSourceDiagnosticsRef.current = [];
          setProject(workingDocument);
          if (assetAuditChanged) void runAssetAudit(workingDocument);
          const conflictDiagnostics = Object.entries(reconciliation.recovery.saveUnitsById)
            .filter(([, entry]) => entry.externalConflict)
            .map(([saveUnitId, entry]) =>
              externalConflictDiagnostic(saveUnitId, entry.externalConflict!),
            );
          setDiagnostics(
            collectWorkspaceProjectDiagnostics(workingDocument, [
              ...persistentRecoveryDiagnosticsRef.current,
              ...externalAssetDiagnosticsRef.current,
              ...authoring.diagnostics,
              ...conflictDiagnostics,
            ]),
          );
          if (reconciliation.conflictingSaveUnitIds.length > 0) {
            useBottomPanelStore.getState().setActivePanelId('problems');
            setBottomPanelVisible(true);
            setStatusMessage('External changes require conflict resolution');
          } else {
            setStatusMessage('Reloaded external project changes');
          }
        } catch (error) {
          const message =
            error instanceof Error ? error.message : 'External project reload failed.';
          externalSourceDiagnosticsRef.current = [
            createProjectValidationDiagnostic({
              code: 'editor.external-change.reconciliation-failed',
              severity: 'error',
              category: 'External project source',
              path: '/',
              message,
              boundaries: ['authoring'],
              ownerPaths: ['/'],
            }),
          ];
          setDiagnostics(
            collectWorkspaceProjectDiagnostics(latestProject, [
              ...persistentRecoveryDiagnosticsRef.current,
              ...externalSourceDiagnosticsRef.current,
              ...externalAssetDiagnosticsRef.current,
            ]),
          );
          setStatusMessage(message);
        }
      }),
    [
      publishNativeExternalResult,
      runAssetAudit,
      setBottomPanelVisible,
      setDiagnostics,
      setProject,
      setStatusMessage,
    ],
  );

  useEffect(() => {
    let active = true;
    const notify = () => {
      void takeNextPendingProjectImportRef.current();
    };
    const unsubscribe = window.noveltea.onProjectImportRequested(notify);
    void takeNextPendingProjectImportRef.current().finally(() => {
      if (active) setCheckedStartupProjectImport(true);
    });
    return () => {
      active = false;
      unsubscribe();
    };
  }, []);

  useEffect(() => {
    if (!checkedStartupProjectImport || didAttemptStartupRestore.current || project) return;
    didAttemptStartupRestore.current = true;
    if (restoreLastProjectOnStart && lastProjectPath) {
      void openProject(lastProjectPath);
    } else {
      restoreNoProjectEditorSession();
    }
  });

  useEffect(() => {
    const previous = previewLocaleMetadataRef.current;
    if (!previous || previous.projectSessionId !== projectSessionId)
      previewLocaleMetadataRef.current = {
        projectSessionId,
        locale: previewLocale,
        pending: false,
      };
    else if (previous.locale !== previewLocale)
      previewLocaleMetadataRef.current = { ...previous, locale: previewLocale, pending: true };
    if (
      !projectSessionId ||
      !projectFilePath ||
      (!projectDirty &&
        !hasSourceDirty &&
        !hasPersistedSourceRecovery &&
        !hasDraftDirty &&
        !hasPendingInput &&
        !previewLocaleMetadataRef.current?.pending)
    )
      return;
    const timer = scheduleProjectEditorMetadataFlush();
    return () => {
      window.clearTimeout(timer);
      if (metadataFlushTimerRef.current === timer) metadataFlushTimerRef.current = null;
    };
  }, [
    commandHistory.cursor,
    hasDraftDirty,
    hasPendingInput,
    hasPersistedSourceRecovery,
    hasSourceDirty,
    pendingInputSignature,
    projectRevision,
    sourceBuffersById,
    projectDirty,
    projectFilePath,
    projectSessionId,
    previewLocale,
    scheduleProjectEditorMetadataFlush,
  ]);

  useEffect(() =>
    window.noveltea.onAppWindowBeforeClose((request) => {
      if (completingWindowClose.current) return;
      if (
        request.terminalRiskCount > 0 &&
        !window.confirm(t('terminal.shutdownRisk', { count: request.terminalRiskCount }))
      ) {
        return;
      }
      completingWindowClose.current = true;
      void (async () => {
        if (!(await flushProjectEditorMetadata('window-close'))) {
          completingWindowClose.current = false;
          return;
        }
        await cancelAndClearComfyUiProjectJobs(projectFilePath);
        await window.noveltea.completeAppWindowExit();
      })();
    }),
  );

  function toggleTerminalPanel() {
    const bottomPanel = useBottomPanelStore.getState();
    if (bottomPanel.visible && bottomPanel.activePanelId === 'terminal') {
      setBottomPanelVisible(false);
      return;
    }
    bottomPanel.setActivePanelId('terminal');
    setBottomPanelVisible(true);
  }

  useEffect(() =>
    window.noveltea.onEditorShortcut((command) => {
      switch (command) {
        case 'file.new':
          dispatchWorkspaceToolbarCommand(
            authoringProjectForEditor(useProjectStore.getState().document)
              ? 'new-entity'
              : 'new-project',
          );
          break;
        case 'file.open':
          dispatchWorkspaceToolbarCommand('open-project');
          break;
        case 'file.save':
          dispatchWorkspaceToolbarCommand('save');
          break;
        case 'file.saveAll':
          dispatchWorkspaceToolbarCommand('save-all');
          break;
        case 'file.saveAs':
          dispatchWorkspaceToolbarCommand('save-as');
          break;
        case 'workbench.closeActiveTab':
          dispatchWorkspaceToolbarCommand('close-active-tab');
          break;
        case 'workbench.reopenClosedTab':
          dispatchWorkspaceToolbarCommand('reopen-closed-tab');
          break;
        case 'view.commandPalette':
          dispatchWorkspaceToolbarCommand('command-palette');
          break;
        case 'view.toggleBottomPanel':
          dispatchWorkspaceToolbarCommand('toggle-bottom-panel');
          break;
        case 'view.toggleTerminal':
          toggleTerminalPanel();
          break;
        case 'view.togglePreview': {
          const workbench = useWorkbenchStore.getState();
          const tabId = workbench.groupsById[workbench.activeGroupId]?.activeTabId;
          const activeTab = tabId ? workbench.tabsById[tabId] : undefined;
          if (activeTab) toggleTabPreview(activeTab);
          break;
        }
        case 'edit.undo':
          void undoProjectCommand();
          break;
        case 'edit.redo':
          void redoProjectCommand();
          break;
        case 'viewport.select':
        case 'viewport.move':
        case 'viewport.rotate':
        case 'viewport.scale':
        case 'viewport.orientation':
        case 'viewport.pivot':
        case 'viewport.frame':
        case 'viewport.cancel': {
          const workbench = useWorkbenchStore.getState();
          const tabId = workbench.groupsById[workbench.activeGroupId]?.activeTabId;
          if (tabId && workbench.tabsById[tabId]?.editorType === 'stage-detail') {
            window.dispatchEvent(
              new CustomEvent('noveltea:stage-tool', {
                detail: { tabId, tool: command.slice('viewport.'.length) },
              }),
            );
          }
          break;
        }
        case 'viewport.toggleCameraPreview': {
          const workbench = useWorkbenchStore.getState();
          const tabId = workbench.groupsById[workbench.activeGroupId]?.activeTabId;
          const activeTab = tabId ? workbench.tabsById[tabId] : undefined;
          const currentProject = authoringProjectForEditor(useProjectStore.getState().document);
          const stageSpace =
            activeTab?.resource?.collection === 'stages' && activeTab.resource.entityId
              ? currentProject?.stages?.[activeTab.resource.entityId]?.data.space
              : undefined;
          const visibility = cameraPreviewVisibilityKey(stageSpace);
          const prefs = usePreferencesStore.getState();
          prefs.setCameraPreview({ [visibility]: !prefs.cameraPreview[visibility] });
          break;
        }
        case 'view.toggleSidebar':
        case 'window.toggleFullscreen':
        case 'window.toggleDevTools':
        case 'window.zoomIn':
        case 'window.zoomOut':
        case 'window.resetZoom':
          break;
      }
    }),
  );

  function publishSaveResult(result: ProjectSaveCoordinatorResult, label: string) {
    const latestProject = useProjectStore.getState().document;
    // A rejected Save is an operation result, not a new validation revision.
    // Native diagnostics retain their prior findings until validation actually
    // publishes a change; briefly mixing in Save errors makes Problems flicker.
    // Recovery conflicts are different: they remain actionable diagnostics.
    const recoveryDiagnostics = result.diagnostics.filter(isPersistentRecoveryDiagnostic);
    // A partially successful Save All contains errors from owners it could not
    // commit. Those are Save-attempt diagnostics for the status/timeline, not
    // a new native validation revision; injecting them into Problems causes a
    // brief duplicate/error flash until the next validation publication.
    // Only persistent recovery diagnostics may change Problems on Save.
    if (
      latestProject &&
      (recoveryDiagnostics.length > 0 ||
        (result.success && persistentRecoveryDiagnosticsRef.current.length > 0))
    ) {
      persistentRecoveryDiagnosticsRef.current = recoveryDiagnostics;
      setDiagnostics(
        collectWorkspaceProjectDiagnostics(latestProject, [
          ...externalSourceDiagnosticsRef.current,
          ...recoveryDiagnostics,
        ]),
      );
    }
    const responseMessage = result.response?.error;
    const message = result.success
      ? result.status === 'nothing-to-save'
        ? 'Nothing to save'
        : result.status === 'partially-saved'
          ? `${label}; ${result.remainingDirtySaveUnitIds.length} blocked or unsaved item${result.remainingDirtySaveUnitIds.length === 1 ? '' : 's'} remain`
          : label
      : (responseMessage ?? result.diagnostics[0]?.message ?? `${label} failed`);
    if (!result.success) setProjectSaveError(message);
    setStatusMessage(message);
    addTimelineEntry({ source: 'command', message, detail: result });
    return result.success;
  }

  async function keepMineForExternalConflict() {
    if (!externalConflict || externalConflictBusy) return;
    setExternalConflictBusy(true);
    try {
      await flushStructuralCommandPersistence();
      await settleProjectEditorMetadataWrites();
      const result = await saveConflictingSaveUnitKeepMine(externalConflict.saveUnitId);
      publishSaveResult(result, 'Resolved external conflict by keeping editor changes');
      const latestProject = useProjectStore.getState().document;
      if (latestProject) setProject(latestProject);
    } finally {
      setExternalConflictBusy(false);
    }
  }

  async function handleUseDiskExternalConflict() {
    if (!externalConflict || externalConflictBusy) return;
    setExternalConflictBusy(true);
    try {
      if (useCommandStore.getState().nativeWorkingRevision !== null) {
        const result = await useCommandStore
          .getState()
          .useNativeDiskUnitAsync(externalConflict.saveUnitId, (acknowledged) => {
            publishNativeExternalResult(acknowledged);
            // Use Disk invalidates pending raw values only for paths it adopted.
            // Other invalid or incomplete fields in the same Save unit remain
            // recoverable and must still block their own ordinary Save.
            const pending =
              usePendingInputStore.getState().entriesBySaveUnitId[externalConflict.saveUnitId] ??
              {};
            for (const path of Object.keys(pending))
              if (
                externalConflict.conflict.conflictingPaths.some(
                  (conflicted) =>
                    path === conflicted ||
                    path.startsWith(`${conflicted}/`) ||
                    conflicted.startsWith(`${path}/`),
                )
              )
                usePendingInputStore
                  .getState()
                  .clearPendingInput(externalConflict.saveUnitId, path);
          });
        if (!result.ok) {
          setStatusMessage(result.diagnostics[0]?.message ?? 'Native Use Disk failed');
          return;
        }
      } else if (!resolveExternalConflictUseDisk(externalConflict.saveUnitId)) return;
      const latestProject = useProjectStore.getState().document;
      if (latestProject) {
        setProject(latestProject);
        setDiagnostics(
          collectWorkspaceProjectDiagnostics(latestProject, [
            ...persistentRecoveryDiagnosticsRef.current,
            ...externalSourceDiagnosticsRef.current,
            ...externalPhysicalSourceDiagnosticsRef.current,
            ...externalAssetDiagnosticsRef.current,
            ...Object.entries(buildEditorProjectStateSnapshot().recovery.saveUnitsById)
              .filter(([, entry]) => entry.externalConflict)
              .map(([id, entry]) => externalConflictDiagnostic(id, entry.externalConflict!)),
          ]),
        );
      }
      setStatusMessage('Resolved external conflict using disk changes');
      await flushProjectEditorMetadataRef.current('debounce');
    } finally {
      setExternalConflictBusy(false);
    }
  }

  async function saveActiveProjectUnit() {
    cancelSpeculativeGesture();
    setDismissedExternalConflict(null);
    const activeWorkbench = useWorkbenchStore.getState();
    const selected = activeWorkbench.groupsById[activeWorkbench.activeGroupId]?.activeTabId;
    const activeCandidate = selected ? activeWorkbench.tabsById[selected] : undefined;
    if (activeCandidate?.editorType === 'candidate-repair') {
      const id = activeCandidate.resource?.sourceId;
      const success = id
        ? await useCandidateRepairStore.getState().saveAndOpen(id, activeCandidate.id)
        : false;
      setStatusMessage(t(success ? 'candidateRepair.saved' : 'candidateRepair.saveFailed'));
      return success;
    }
    if (!project) return false;
    try {
      const workbench = useWorkbenchStore.getState();
      const activeGroup = workbench.groupsById[workbench.activeGroupId];
      const activeTabId = activeGroup?.activeTabId;
      const activeTab = activeTabId ? workbench.tabsById[activeTabId] : undefined;
      const resolution = activeTab
        ? resolveSaveUnitForTab(activeTab, useProjectStore.getState().document)
        : null;
      if (resolution?.status === 'savable')
        await flushSpeculativeGestures(new Set([resolution.descriptor.id]));
      if (
        resolution?.status === 'savable' &&
        !(await flushNativeFields(resolution.descriptor.id))
      ) {
        const message = t('projectField.savePending');
        setProjectSaveError(message);
        setStatusMessage(message);
        return false;
      }
      if (activeTabId) {
        const activeDrafts = selectDraftEntriesForTab(
          { entriesByKey: useDraftDirtyStore.getState().entriesByKey },
          activeTabId,
        ).filter((entry) => entry.dirty);
        const nonSerializableDraft = activeDrafts.find(
          (entry) =>
            !entry.apply &&
            (!entry.schema ||
              entry.payload === undefined ||
              entry.schema === NATIVE_FIELD_DRAFT_SCHEMA),
        );
        if (nonSerializableDraft) {
          const message = t('dirtyClose.applyActiveDraftBeforeSave');
          setProjectSaveError(message);
          setStatusMessage(message);
          return false;
        }
        const applicableDrafts = activeDrafts.filter((entry) => entry.apply);
        if (applicableDrafts.length > 0) {
          const applied = await runDraftActions(applicableDrafts, 'apply');
          if (!applied) {
            const message = t('dirtyClose.applyActiveDraftBeforeSave');
            setProjectSaveError(message);
            setStatusMessage(message);
            return false;
          }
          const draftStore = useDraftDirtyStore.getState();
          for (const entry of applicableDrafts) draftStore.clearDraftDirty(entry.key);
        }
      }
      await flushStructuralCommandPersistence();
      await settleProjectEditorMetadataWrites();
      return publishSaveResult(await saveActiveSaveUnit(), 'Saved active item');
    } catch (error) {
      const message = error instanceof Error ? error.message : 'Save failed';
      setProjectSaveError(message);
      setStatusMessage(message);
      addTimelineEntry({ source: 'command', message, detail: error });
      return false;
    }
  }

  useEffect(() => {
    function onStructuralPersistence(event: Event) {
      const detail = (
        event as CustomEvent<{
          result: {
            status: string;
            diagnostics: ToolDiagnostic[];
          };
        }>
      ).detail;
      if (!detail?.result) return;
      const latestProject = useProjectStore.getState().document;
      if (latestProject && detail.result.diagnostics.length > 0) {
        setDiagnostics(
          collectWorkspaceProjectDiagnostics(latestProject, detail.result.diagnostics),
        );
      }
      const message =
        detail.result.status === 'persisted'
          ? 'Structural project change saved'
          : detail.result.status === 'converted-to-manual-save'
            ? 'Structural project change requires manual save'
            : (detail.result.diagnostics[0]?.message ?? 'Structural project change failed');
      setStatusMessage(message);
      addTimelineEntry({ source: 'command', message, detail: detail.result });
      if (detail.result.status !== 'persisted' && detail.result.diagnostics.length > 0) {
        useBottomPanelStore.getState().setActivePanelId('problems');
        setBottomPanelVisible(true);
      }
    }
    window.addEventListener('noveltea-structural-persistence-result', onStructuralPersistence);
    return () =>
      window.removeEventListener('noveltea-structural-persistence-result', onStructuralPersistence);
  }, [addTimelineEntry, setBottomPanelVisible, setDiagnostics, setStatusMessage]);

  async function saveAllProjectUnits(additionalNativeOwners: readonly string[] = []) {
    cancelSpeculativeGesture();
    if (!project) return false;
    setProjectSaving(true);
    try {
      await flushSpeculativeGestures();
      const flushed = await projectEdits.flush();
      const unresolved = unresolvedNativeFieldOwners();
      if (!flushed && (unresolved.unattributed || unresolved.saveUnitIds.size === 0)) {
        const message = t('projectField.saveAllPending');
        setProjectSaveError(message);
        setStatusMessage(message);
        return false;
      }
      const blockedFieldSaveUnits = [...unresolved.saveUnitIds];
      const dirtyDrafts = Object.values(useDraftDirtyStore.getState().entriesByKey).filter(
        (entry) => entry.dirty,
      );
      const unappliedNonSerializableDrafts = dirtyDrafts.filter(
        (entry) =>
          !entry.apply &&
          entry.schema !== NATIVE_FIELD_DRAFT_SCHEMA &&
          (!entry.schema ||
            entry.payload === undefined ||
            entry.schema === NATIVE_FIELD_DRAFT_SCHEMA),
      );
      if (unappliedNonSerializableDrafts.length > 0) {
        const message = t('dirtyClose.applyDraftsBeforeSaveAll');
        setProjectSaveError(message);
        setStatusMessage(message);
        return false;
      }
      // Native field drafts have already been flushed or excluded above.
      // Do not retry an errored field from a generic per-tab draft action:
      // Save All must preserve the other independent save units.
      const applicableDrafts = dirtyDrafts.filter(
        (entry) => entry.apply && entry.schema !== NATIVE_FIELD_DRAFT_SCHEMA,
      );
      if (applicableDrafts.length > 0) {
        const applied = await runDraftActions(applicableDrafts, 'apply');
        if (!applied) {
          const message = t('dirtyClose.applyDraftsBeforeSaveAll');
          setProjectSaveError(message);
          setStatusMessage(message);
          return false;
        }
        const draftStore = useDraftDirtyStore.getState();
        for (const entry of applicableDrafts) draftStore.clearDraftDirty(entry.key);
      }
      await flushStructuralCommandPersistence();
      await settleProjectEditorMetadataWrites();
      return publishSaveResult(
        await saveAllSaveUnits(blockedFieldSaveUnits, additionalNativeOwners),
        'Saved all valid items',
      );
    } catch (error) {
      const message = error instanceof Error ? error.message : 'Save All failed';
      setProjectSaveError(message);
      setStatusMessage(message);
      addTimelineEntry({ source: 'command', message, detail: error });
      return false;
    } finally {
      useProjectStore.getState().setSaving(false);
      window.dispatchEvent(new Event(WORKSPACE_SAVE_SETTLED_EVENT));
    }
  }

  async function saveProjectCopy() {
    if (!project) return false;
    setProjectSaving(true);
    try {
      // Save As is a recovery-preserving copy, not a content Save. Keep
      // unresolved field intents and raw numeric input in its serialized
      // editor snapshot instead of forcing a native acknowledgment.
      await flushStructuralCommandPersistence();
      await settleProjectEditorMetadataWrites();
      const result = await saveProjectAsCopy();
      const saved = publishSaveResult(result, 'Saved project copy');
      if (!saved) return false;
      const destination = result.response?.projectPath;
      if (!destination) {
        const message = 'Project copy created, but its destination was not returned.';
        setProjectSaveError(message);
        setStatusMessage(message);
        return false;
      }
      refreshRecentProjectEntry(
        useProjectStore.getState().document,
        destination,
        result.response?.projectFilePath,
      );
      // The copy includes a native dirty checkpoint and editor recovery; use
      // ordinary Project Open to admit a fresh native session rooted at the
      // destination. Changing only the renderer path would keep Save pointed
      // at the original files. A rejected Open retains the incumbent session.
      if (!(await openProject(destination))) return false;
      setStatusMessage('Saved As and opened copied project');
      return true;
    } catch (error) {
      const message = error instanceof Error ? error.message : 'Save As failed';
      setProjectSaveError(message);
      setStatusMessage(message);
      addTimelineEntry({ source: 'command', message, detail: error });
      return false;
    } finally {
      useProjectStore.getState().setSaving(false);
    }
  }

  async function undoProjectCommand() {
    const result =
      useCommandStore.getState().nativeWorkingRevision === null
        ? undoCommand()
        : await useCommandStore.getState().undoAsync();
    addTimelineEntry({
      source: 'command',
      message: result.projectChanged
        ? 'Undo project command'
        : (result.diagnostics[0]?.message ?? 'Nothing to undo'),
      detail: result,
    });
  }

  async function redoProjectCommand() {
    const result =
      useCommandStore.getState().nativeWorkingRevision === null
        ? redoCommand()
        : await useCommandStore.getState().redoAsync();
    addTimelineEntry({
      source: 'command',
      message: result.projectChanged
        ? 'Redo project command'
        : (result.diagnostics[0]?.message ?? 'Nothing to redo'),
      detail: result,
    });
  }

  useEffect(() => {
    function onKeyDown(event: KeyboardEvent) {
      if (event.defaultPrevented) return;
      if (!(event.ctrlKey || event.metaKey) || event.altKey) return;
      if (event.key === '`') {
        event.preventDefault();
        toggleTerminalPanel();
        return;
      }
      const target = event.target instanceof HTMLElement ? event.target : null;
      const insideTerminal = !!target?.closest('[data-terminal-panel]');
      if (insideTerminal) return;
      if (event.key.toLowerCase() === 'n') {
        event.preventDefault();
        if (authoringProjectForEditor(useProjectStore.getState().document)) {
          window.dispatchEvent(
            new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'new-entity' }),
          );
        } else {
          void openNewProjectDialog();
        }
      } else if (event.key.toLowerCase() === 'o' && !event.shiftKey) {
        event.preventDefault();
        void openProject();
      } else if (event.key.toLowerCase() === 's') {
        event.preventDefault();
        if (event.shiftKey) void saveProjectCopy();
        else void saveActiveProjectUnit();
      } else if (event.key.toLowerCase() === 'w') {
        const workbench = useWorkbenchStore.getState();
        const group = workbench.groupsById[workbench.activeGroupId];
        const tabId = group?.activeTabId;
        if (group && tabId) {
          event.preventDefault();
          useCloseGuardStore.getState().requestCloseTab(group.id, tabId);
        }
      } else if (event.shiftKey && event.key.toLowerCase() === 't') {
        event.preventDefault();
        useWorkbenchStore.getState().reopenLastClosedTab();
      } else if (event.key.toLowerCase() === 'p') {
        event.preventDefault();
        setCommandPaletteOpen(true);
      }
      const isTextInput =
        !!target &&
        (target.tagName === 'TEXTAREA' ||
          target.isContentEditable ||
          (target.tagName === 'INPUT' &&
            !nonTextInputTypes.has(((target as HTMLInputElement).type || 'text').toLowerCase())));
      if (isTextInput) return;
      if (event.key.toLowerCase() === 'z') {
        event.preventDefault();
        if (event.shiftKey) void redoProjectCommand();
        else void undoProjectCommand();
      } else if (event.key.toLowerCase() === 'y') {
        event.preventDefault();
        void redoProjectCommand();
      }
    }
    function onBottomPanelShortcutCapture(event: KeyboardEvent) {
      if (!(event.ctrlKey || event.metaKey) || event.altKey || event.key.toLowerCase() !== 'j')
        return;
      event.preventDefault();
      event.stopPropagation();
      setBottomPanelVisible(!useBottomPanelStore.getState().visible);
    }
    window.addEventListener('keydown', onBottomPanelShortcutCapture, true);
    window.addEventListener('keydown', onKeyDown);
    return () => {
      window.removeEventListener('keydown', onBottomPanelShortcutCapture, true);
      window.removeEventListener('keydown', onKeyDown);
    };
  });

  useEffect(() => {
    const latest = commandHistory.entries[commandHistory.cursor];
    if (!latest || latest.id === lastObservedCommandId.current) return;
    lastObservedCommandId.current = latest.id;
    addTimelineEntry({ source: 'command', message: latest.label, detail: latest });
    setStatusMessage(latest.label);
    if (project && commandTouchedTests(latest.affectedPaths)) {
    }
  });

  useEffect(() => {
    const authoringProject = authoringProjectForEditor(project);
    if (!projectFilePath || !projectSessionId || !authoringProject) return;
    for (const [assetId, entry] of Object.entries(deletedAssetTrash)) {
      if (entry.projectFilePath !== projectFilePath || !authoringProject.assets[assetId]) continue;
      void window.noveltea
        .restoreProjectAssetFiles(projectSessionId, [entry.move])
        .then((result) => {
          if (result.success) forgetDeletedAsset(assetId);
          else
            setStatusMessage(
              result.error ?? result.diagnostics[0]?.message ?? 'Failed to restore asset file.',
            );
        });
    }
  }, [
    deletedAssetTrash,
    forgetDeletedAsset,
    project,
    projectFilePath,
    projectSessionId,
    setStatusMessage,
  ]);

  // An acknowledged structural Undo/Redo can remove a record while its tab
  // remains open. Only prune tabs for full-record removals from the actual
  // command publication; invalid/temporarily omitted native projections and
  // project admission must not silently close editing tabs.
  useLayoutEffect(() => {
    if (!mutationPublication?.previousProject) return;
    const { kind, affectedPaths } = mutationPublication.changeSet;
    if (kind !== 'undo' && kind !== 'redo' && kind !== 'command') return;
    const before = mutationPublication.previousProject as Record<string, unknown>;
    const after = mutationPublication.project as Record<string, unknown>;
    const workbench = useWorkbenchStore.getState();
    for (const [groupId, group] of Object.entries(workbench.groupsById)) {
      const removed = group.tabIds.filter((tabId) => {
        const resource = workbench.tabsById[tabId]?.resource;
        if (resource?.kind !== 'record' || !resource.collection || !resource.entityId) return false;
        const recordPath = `/${resource.collection}/${resource.entityId}`;
        if (
          !affectedPaths.includes(recordPath) &&
          !affectedPaths.includes(`/${resource.collection}`)
        )
          return false;
        const previousRecords = before[resource.collection];
        const currentRecords = after[resource.collection];
        return (
          !!previousRecords &&
          typeof previousRecords === 'object' &&
          Object.prototype.hasOwnProperty.call(previousRecords, resource.entityId) &&
          (!currentRecords ||
            typeof currentRecords !== 'object' ||
            !Object.prototype.hasOwnProperty.call(currentRecords, resource.entityId))
        );
      });
      if (removed.length) {
        for (const tabId of removed) useDraftDirtyStore.getState().clearDraftDirtyForTab(tabId);
        useWorkbenchStore.getState().discardTabs(groupId, removed);
      }
    }
  }, [mutationPublication]);

  const nativeProjectDiagnostics = useNativeProjectDiagnostics();
  useEffect(() => {
    if (!project) {
      setProject(null);
      setDiagnostics([]);
      return;
    }
    setProject(project);
    setDiagnostics(
      collectWorkspaceProjectDiagnostics(project, [
        ...persistentRecoveryDiagnosticsRef.current,
        ...externalSourceDiagnosticsRef.current,
        ...externalPhysicalSourceDiagnosticsRef.current,
        ...externalAssetDiagnosticsRef.current,
      ]),
    );
  }, [pendingInputSignature, project, setProject, setDiagnostics, nativeProjectDiagnostics]);

  useEffect(() => {
    if (!comfyUiConfig.enabled) return;
    void checkComfyUiConnection(comfyUiConfig, { showChecking: true });
    const timer = window.setInterval(() => {
      void useComfyUiStore.getState().checkConnection(useComfyUiStore.getState().config);
    }, comfyUiConfig.connectionCheckIntervalMs);
    return () => window.clearInterval(timer);
  }, [checkComfyUiConnection, comfyUiConfig]);

  async function validate() {
    if (!project || !projectSessionId) return;
    const instance = useProjectStore.getState().projectInstanceId;
    const sameProject = () =>
      useProjectStore.getState().projectSessionId === projectSessionId &&
      useProjectStore.getState().projectInstanceId === instance;
    const finishChecking = beginExplicitNativeValidation();
    let unsubscribeClose = () => {};
    const closed = new Promise<'closed'>((resolve) => {
      unsubscribeClose = useProjectStore.subscribe(() => {
        if (!sameProject()) resolve('closed');
      });
    });
    try {
      const run = async (): Promise<
        Awaited<ReturnType<typeof refreshNativeProjectDiagnostics>> | 'closed'
      > => {
        try {
          if (useCommandStore.getState().nativeWorkingRevision === null)
            throw new Error(
              'Native Project validation is unavailable until admission or recovery completes.',
            );
          if (!(await flushNativeFields()))
            throw new Error('Validation could not flush pending form edits.');
          if (!sameProject()) return 'closed';
          await flushNativeProjectSources();
          // A watcher batch may enqueue another reconciliation while the first
          // is awaiting acknowledgment. Capture only after the latest batch.
          let reconciliation = validationReconciliationRef.current;
          for (;;) {
            const acknowledged = await reconciliation;
            if (!sameProject()) return 'closed';
            if (reconciliation !== validationReconciliationRef.current) {
              reconciliation = validationReconciliationRef.current;
              continue;
            }
            if (reconciliation && !acknowledged)
              throw new Error('Validation could not reconcile external Project changes.');
            break;
          }
          for (let attempt = 0; ; attempt++) {
            const revision = useCommandStore.getState().nativeWorkingRevision;
            const outcome = await refreshNativeProjectDiagnostics(true);
            if (!sameProject()) return 'closed';
            // Validation can discover a disk change itself. Retry only an exact
            // newly acknowledged reconciliation, not an arbitrary intervening edit.
            if (outcome !== 'superseded' || reconciliation === validationReconciliationRef.current)
              return outcome;
            reconciliation = validationReconciliationRef.current;
            const acknowledged = await reconciliation;
            if (!sameProject()) return 'closed';
            if (!acknowledged)
              throw new Error('Validation could not reconcile external Project changes.');
            if (
              acknowledged.instance !== instance ||
              acknowledged.revision === revision ||
              acknowledged.revision !== useCommandStore.getState().nativeWorkingRevision ||
              acknowledged.projection !== useProjectStore.getState().projectRevision
            )
              return outcome;
            if (attempt > 0) {
              failNativeProjectValidation(
                'Working validation sources changed again during the explicit validation retry.',
                'editor.native-validation.source-conflict',
              );
              return 'failed';
            }
          }
        } catch (error) {
          if (!sameProject()) return 'closed';
          failNativeProjectValidation(error instanceof Error ? error.message : String(error));
          return 'failed';
        }
      };
      let outcome = await Promise.race([run(), closed]);
      if (!sameProject()) outcome = 'closed';
      const diagnostics =
        outcome === 'closed' || outcome === 'superseded'
          ? []
          : collectWorkspaceProjectDiagnostics(useProjectStore.getState().document, [
              ...persistentRecoveryDiagnosticsRef.current,
              ...externalSourceDiagnosticsRef.current,
              ...externalPhysicalSourceDiagnosticsRef.current,
              ...externalAssetDiagnosticsRef.current,
            ]);
      if (outcome !== 'closed' && outcome !== 'superseded') setDiagnostics(diagnostics);
      const message =
        outcome === 'complete'
          ? authoringValidationSucceeded(diagnostics)
            ? 'Validation passed'
            : 'Validation reported issues'
          : outcome === 'skipped-stage1'
            ? 'Validation reported issues; downstream checks skipped'
            : outcome === 'closed'
              ? 'Validation cancelled: Project closed'
              : outcome === 'superseded'
                ? 'Validation superseded by a newer Project revision'
                : 'Validation failed';
      addTimelineEntry({
        source: 'validation',
        message,
        detail: { validationStatus: outcome, diagnostics },
      });
    } finally {
      unsubscribeClose();
      finishChecking();
    }
  }

  async function importUntrackedAssets(projectRelativePaths: string[]) {
    const latestProjectSessionId = useProjectStore.getState().projectSessionId;
    if (!latestProjectSessionId || projectRelativePaths.length === 0) return;
    const result = await window.noveltea.importUntrackedProjectAssets(
      latestProjectSessionId,
      projectRelativePaths,
    );
    if (!result.success || !result.assets?.length) {
      const message =
        result.error ?? result.diagnostics[0]?.message ?? 'Untracked asset import failed.';
      setStatusMessage(message);
      setAlert({ title: 'Asset import failed', message });
      return;
    }
    const command = await executeCommand({
      type: 'asset.importFiles',
      label: `Import ${result.assets.length} untracked asset${result.assets.length === 1 ? '' : 's'}`,
      payload: { assets: result.assets, fileOrigin: 'existing-project-file' },
      ...MUTATION_SURFACE_ATTRIBUTIONS.assetImport,
    });
    const failure = command.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
    if (failure) {
      setStatusMessage(failure.message);
      setAlert({ title: 'Asset import failed', message: failure.message });
      return;
    }
    setStatusMessage(
      `Imported ${result.assets.length} untracked asset${result.assets.length === 1 ? '' : 's'}`,
    );
    await runAssetAudit();
  }

  async function trashUntrackedAssets(projectRelativePaths: string[]) {
    const latestProjectSessionId = useProjectStore.getState().projectSessionId;
    if (!latestProjectSessionId || projectRelativePaths.length === 0) return;
    const result = await window.noveltea.trashProjectAssetFiles(
      latestProjectSessionId,
      projectRelativePaths,
    );
    if (!result.success) {
      const message =
        result.error ??
        result.diagnostics[0]?.message ??
        'Failed to move selected assets to project trash.';
      setStatusMessage(message);
      setAlert({ title: 'Asset trash failed', message });
      return;
    }
    setStatusMessage(
      `Moved ${result.moved?.length ?? projectRelativePaths.length} asset file${projectRelativePaths.length === 1 ? '' : 's'} to project trash`,
    );
    await runAssetAudit();
  }

  async function reopenUntrackedAssetsDialog() {
    setUntrackedAssetDialogOpen(true);
    await runAssetAudit();
  }

  function dismissAssetNotification() {
    const filePath = useProjectStore.getState().projectFilePath;
    if (filePath) dismissAssetCandidates(filePath, assetDiscoveryNotification);
    setAssetDiscoveryNotification([]);
  }

  async function moveUntrackedAsset(
    projectRelativePath: string,
    action: ProjectAssetOrganizationAction,
  ) {
    const state = useProjectStore.getState();
    if (!state.projectSessionId || !state.document) return;
    const response = await window.noveltea.organizeUntrackedProjectAsset(
      state.projectSessionId,
      state.document,
      projectRelativePath,
      action,
    );
    if (!response.success) {
      const message = response.error ?? t('assetDiscovery.moveError');
      setStatusMessage(message);
      setAlert({ title: t('assetDiscovery.moveFailed'), message });
      return;
    }
    setStatusMessage(t('assetDiscovery.moved', { path: projectRelativePath }));
    await runAssetAudit();
  }

  async function importAssets() {
    if (!project) return;
    if (!projectFilePath || !projectSessionId) {
      const message = 'Save the project before importing assets.';
      setStatusMessage(message);
      setAlert({ title: 'Asset import unavailable', message });
      return;
    }
    setBusy(true);
    try {
      const result = await window.noveltea.importAssets(projectSessionId, { allowMultiple: true });
      if (!result.success || result.assets.length === 0) {
        const message = result.error ?? result.diagnostics[0]?.message ?? 'Asset import canceled.';
        setStatusMessage(message);
        if (
          result.error ||
          result.diagnostics.some((diagnostic) => diagnostic.severity === 'error')
        ) {
          setAlert({ title: 'Asset import failed', message });
        }
        return;
      }
      const command = await executeCommand({
        type: 'asset.importFiles',
        label: `Import ${result.assets.length} asset${result.assets.length === 1 ? '' : 's'}`,
        payload: { assets: result.assets, fileOrigin: 'copied-by-import' },
        ...MUTATION_SURFACE_ATTRIBUTIONS.assetImport,
      });
      const failure = command.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
      if (failure) {
        await window.noveltea.trashProjectAssetFiles(
          projectSessionId,
          result.assets.map((asset) => asset.projectRelativePath),
        );
        setStatusMessage(failure.message);
        setAlert({ title: 'Asset import failed', message: failure.message });
      } else {
        setStatusMessage(
          `Imported ${result.assets.length} asset${result.assets.length === 1 ? '' : 's'}`,
        );
      }
    } catch (error) {
      const message = error instanceof Error ? error.message : 'Asset import failed.';
      setStatusMessage(message);
      setAlert({ title: 'Asset import failed', message });
    } finally {
      setBusy(false);
    }
  }

  async function runFirstTest() {
    setLastPlaybackReport(null);
    const latestProject = useProjectStore.getState().document;
    const authoringProject = authoringProjectForEditor(latestProject);
    if (authoringProject) {
      const firstTest = Object.entries(authoringProject.tests).sort(([left], [right]) =>
        left.localeCompare(right),
      )[0];
      if (!firstTest) {
        setStatusMessage('No tests exist yet. Create a test record in the Tests collection.');
        return;
      }
      const [testId, record] = firstTest;
      openWorkbenchTab(buildTestDetailTabForRecord(testId, record.label || testId));
      setStatusMessage(`Opened test ${testId}`);
      return;
    }
    setStatusMessage('No native Project is admitted.');
  }

  function exportRuntimePackage() {
    setLastExportResult(null);
    openWorkbenchTab(buildPlatformExportTab());
    setBottomPanelVisible(true);
    useBottomPanelStore.getState().setActivePanelId('package-export');
  }

  function openProjectSettings() {
    openWorkbenchTab(buildProjectSettingsTab());
    setStatusMessage('Opened project settings');
  }

  useEffect(() => {
    function onToolbarCommand(event: Event) {
      const detail = (event as CustomEvent<WorkspaceToolbarCommandDetail>).detail;
      const command = typeof detail === 'string' ? detail : detail.command;
      switch (command) {
        case 'new-project':
          void openNewProjectDialog();
          break;
        case 'new-entity':
          if (authoringProjectForEditor(project))
            window.dispatchEvent(new CustomEvent('noveltea-open-new-entity-wizard'));
          break;
        case 'open-project':
          void openProject(
            typeof detail === 'string' ? undefined : detail.projectPath,
            typeof detail !== 'string' && detail.repairCandidateId && detail.readyRevision
              ? {
                  repairCandidateId: detail.repairCandidateId,
                  readyRevision: detail.readyRevision,
                }
              : undefined,
          );
          break;
        case 'close-project':
          void closeProject();
          break;
        case 'validate':
          void validate();
          break;
        case 'project-settings':
          openProjectSettings();
          break;
        case 'import-assets':
          void importAssets();
          break;
        case 'run-first-test':
          void runFirstTest();
          break;
        case 'export-package':
          exportRuntimePackage();
          break;
        case 'play-game':
          openWorkbenchTab(buildFullGamePreviewTab());
          break;
        case 'preview-play':
          openWorkbenchTab(buildFullGamePreviewTab());
          break;
        case 'preview-stop':
          openWorkbenchTab(buildFullGamePreviewTab());
          break;
        case 'undo':
          void undoProjectCommand();
          break;
        case 'redo':
          void redoProjectCommand();
          break;
        case 'save':
          void saveActiveProjectUnit();
          break;
        case 'save-all':
          void saveAllProjectUnits(
            typeof detail === 'string' ? [] : (detail.nativeExportOwners ?? []),
          );
          break;
        case 'save-as':
          void saveProjectCopy();
          break;
        case 'close-active-tab': {
          const workbench = useWorkbenchStore.getState();
          const group = workbench.groupsById[workbench.activeGroupId];
          const tabId = group?.activeTabId;
          if (group && tabId) useCloseGuardStore.getState().requestCloseTab(group.id, tabId);
          break;
        }
        case 'reopen-closed-tab':
          useWorkbenchStore.getState().reopenLastClosedTab();
          break;
        case 'toggle-bottom-panel':
          setBottomPanelVisible(!bottomPanelVisible);
          break;
        case 'command-palette':
          setCommandPaletteOpen(true);
          break;
      }
    }

    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, onToolbarCommand);
    return () => window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, onToolbarCommand);
  });

  const trimmedNewProjectName = newProjectName.trim();
  const newProjectSlug = projectSlug(trimmedNewProjectName);
  const newProjectNameIssue = !trimmedNewProjectName
    ? 'Project name is required.'
    : !newProjectSlug
      ? 'Project name must contain at least one letter or number.'
      : null;
  const newProjectDirectoryIssue = !newProjectDirectory.trim()
    ? 'Project directory is required.'
    : null;
  const canCreateNewProject =
    !newProjectNameIssue && !newProjectDirectoryIssue && !newProjectCreating;
  const trimmedProjectImportName = projectImportName.trim();
  const projectImportNameIssue = !trimmedProjectImportName
    ? t('projectImport.nameRequired')
    : !projectSlug(trimmedProjectImportName)
      ? t('projectImport.nameInvalid')
      : null;
  const projectImportDirectoryIssue = !projectImportDirectory.trim()
    ? t('projectImport.directoryRequired')
    : null;
  const canCompleteProjectImport =
    !projectImportNameIssue && !projectImportDirectoryIssue && !projectImportBusy;
  const showBottomPanel = bottomPanelVisible;

  useLayoutEffect(() => {
    if (!bottomPanelRef.current) return;
    if (bottomPanelVisible) {
      bottomPanelRef.current.resize(`${bottomPanelSizePercent}%`);
    } else {
      bottomPanelRef.current.collapse();
    }
  }, [bottomPanelRef, bottomPanelSizePercent, bottomPanelVisible]);

  return (
    <div className="flex h-full min-h-0 flex-1 flex-col overflow-hidden">
      <div
        data-testid="project-opening-overlay"
        role={projectOpening ? 'status' : undefined}
        aria-label={projectOpening ? 'Loading project' : undefined}
        aria-hidden={!projectOpening}
        className={`fixed inset-0 z-[60] flex items-center justify-center bg-black/45 backdrop-blur-[1px] ${
          projectOpening
            ? 'pointer-events-auto opacity-100 transition-opacity duration-200 delay-100 ease-in-out motion-reduce:transition-none'
            : 'pointer-events-none opacity-0 transition-none'
        }`}
      >
        <div className="flex items-center gap-3 rounded-lg border bg-card px-6 py-4 text-sm font-medium text-card-foreground shadow-xl">
          <LoaderCircle
            className="size-5 animate-spin motion-reduce:animate-none"
            aria-hidden="true"
          />
          <span>Loading...</span>
        </div>
      </div>
      <div className="flex min-h-0 flex-1 overflow-hidden">
        <div className="min-w-0 flex-1 overflow-hidden">
          <Group
            key={project ? 'workspace-with-project' : 'workspace-without-project'}
            orientation="vertical"
            className="h-full w-full"
            onLayoutChanged={(layout) => {
              if (showBottomPanel && typeof layout['workspace-bottom-panel'] === 'number')
                setBottomPanelSizePercent(layout['workspace-bottom-panel']);
            }}
          >
            <Panel
              id="workspace-main-panel"
              defaultSize={`${showBottomPanel ? 100 - bottomPanelSizePercent : 100}%`}
              minSize="240px"
            >
              <Workbench />
            </Panel>
            <PanelResizeSeparator
              id="bottom-panel-resize"
              orientation="vertical"
              disabled={!bottomPanelVisible}
              className={bottomPanelVisible ? undefined : 'h-0 pointer-events-none bg-transparent'}
            />
            <Panel
              id="workspace-bottom-panel"
              panelRef={bottomPanelRef}
              defaultSize={bottomPanelVisible ? `${bottomPanelSizePercent}%` : '36px'}
              minSize="180px"
              maxSize="70%"
              collapsedSize="36px"
              collapsible
            >
              <BottomPanel />
            </Panel>
          </Group>
        </div>
      </div>
      <Dialog
        open={newProjectOpen}
        onOpenChange={(open) => {
          if (!newProjectCreating) setNewProjectOpen(open);
        }}
      >
        <DialogPopup className="sm:max-w-lg">
          <form
            className="grid gap-4"
            onSubmit={(event) => {
              event.preventDefault();
              if (canCreateNewProject) void createNewProject();
            }}
          >
            <div className="grid gap-1">
              <DialogTitle>Create NovelTea Project</DialogTitle>
            </div>
            <div className="grid gap-3">
              <div className="grid gap-1">
                <Label htmlFor="new-project-name">Project name</Label>
                <Input
                  id="new-project-name"
                  value={newProjectName}
                  onChange={(event) => {
                    setNewProjectName(event.currentTarget.value);
                    setNewProjectError(null);
                  }}
                  aria-invalid={newProjectNameIssue ? true : undefined}
                  autoFocus
                />
                {newProjectNameIssue ? (
                  <p className="text-[11px] text-destructive">{newProjectNameIssue}</p>
                ) : null}
              </div>
              <div className="grid gap-1">
                <Label htmlFor="new-project-directory">Project directory</Label>
                <div className="flex min-w-0 items-center gap-2">
                  <Input
                    id="new-project-directory"
                    className="font-mono text-[11px]"
                    value={newProjectDirectory}
                    onChange={(event) => {
                      setNewProjectDirectory(event.currentTarget.value);
                      setNewProjectDirectoryEdited(true);
                      setNewProjectError(null);
                    }}
                    aria-invalid={newProjectDirectoryIssue ? true : undefined}
                  />
                  <Button
                    type="button"
                    variant="outline"
                    onClick={() => void browseNewProjectDirectory()}
                    disabled={newProjectCreating}
                  >
                    Browse…
                  </Button>
                </div>
                {newProjectDirectoryIssue ? (
                  <p className="text-[11px] text-destructive">{newProjectDirectoryIssue}</p>
                ) : null}
              </div>
              {newProjectError ? (
                <p className="rounded-md border border-destructive/30 bg-destructive/10 px-2 py-1 text-xs text-destructive">
                  {newProjectError}
                </p>
              ) : null}
            </div>
            <DialogFooter>
              <Button
                type="button"
                variant="outline"
                onClick={() => setNewProjectOpen(false)}
                disabled={newProjectCreating}
              >
                Cancel
              </Button>
              <Button type="submit" disabled={!canCreateNewProject}>
                {newProjectCreating ? 'Creating…' : 'Create Project'}
              </Button>
            </DialogFooter>
          </form>
        </DialogPopup>
      </Dialog>
      <Dialog
        open={projectImportRequest !== null}
        onOpenChange={(open) => {
          if (!open && !projectImportBusy) void dismissProjectImport();
        }}
      >
        <DialogPopup className="sm:max-w-lg">
          <form
            className="grid gap-4"
            onSubmit={(event) => {
              event.preventDefault();
              if (canCompleteProjectImport) void completeProjectImport();
            }}
          >
            <div className="grid gap-1">
              <DialogTitle>{t('projectImport.title')}</DialogTitle>
              <DialogDescription>
                {projectImportRequest?.source.kind === 'remote'
                  ? t('projectImport.remoteDescription')
                  : t('projectImport.localDescription')}
              </DialogDescription>
            </div>
            <div className="grid gap-3">
              <div className="grid gap-1">
                <Label htmlFor="project-import-name">{t('projectImport.nameLabel')}</Label>
                <Input
                  id="project-import-name"
                  value={projectImportName}
                  onChange={(event) => {
                    setProjectImportName(event.currentTarget.value);
                    setProjectImportError(null);
                  }}
                  aria-invalid={projectImportNameIssue ? true : undefined}
                  autoFocus
                />
                {projectImportNameIssue ? (
                  <p className="text-[11px] text-destructive">{projectImportNameIssue}</p>
                ) : null}
              </div>
              <div className="grid gap-1">
                <Label htmlFor="project-import-directory">
                  {t('projectImport.directoryLabel')}
                </Label>
                <div className="flex min-w-0 items-center gap-2">
                  <Input
                    id="project-import-directory"
                    className="font-mono text-[11px]"
                    value={projectImportDirectory}
                    onChange={(event) => {
                      setProjectImportDirectory(event.currentTarget.value);
                      setProjectImportDirectoryEdited(true);
                      setProjectImportError(null);
                    }}
                    aria-invalid={projectImportDirectoryIssue ? true : undefined}
                  />
                  <Button
                    type="button"
                    variant="outline"
                    onClick={() => void browseProjectImportDirectory()}
                    disabled={projectImportBusy}
                  >
                    {t('projectImport.browse')}
                  </Button>
                </div>
                {projectImportDirectoryIssue ? (
                  <p className="text-[11px] text-destructive">{projectImportDirectoryIssue}</p>
                ) : null}
              </div>
              {projectImportRequest ? (
                <p className="truncate font-mono text-[10px] text-muted-foreground">
                  {projectImportRequest.source.kind === 'remote'
                    ? projectImportRequest.source.url
                    : projectImportRequest.source.bundlePath}
                </p>
              ) : null}
              {projectImportError ? (
                <p className="rounded-md border border-destructive/30 bg-destructive/10 px-2 py-1 text-xs text-destructive">
                  {projectImportError}
                </p>
              ) : null}
            </div>
            <DialogFooter>
              <Button
                type="button"
                variant="outline"
                onClick={() => void dismissProjectImport()}
                disabled={projectImportBusy}
              >
                {t('projectImport.cancel')}
              </Button>
              <Button type="submit" disabled={!canCompleteProjectImport}>
                {projectImportBusy ? t('projectImport.importing') : t('projectImport.submit')}
              </Button>
            </DialogFooter>
          </form>
        </DialogPopup>
      </Dialog>
      <CommandPaletteDialog
        open={commandPaletteOpen}
        onOpenChange={setCommandPaletteOpen}
        project={authoringProjectForEditor(project)}
        onOpenTab={openWorkbenchTab}
      />
      <UntrackedAssetsDialog
        open={untrackedAssetDialogOpen}
        onOpenChange={setUntrackedAssetDialogOpen}
        files={untrackedAssetFiles}
        onImportSelected={importUntrackedAssets}
        onDeleteSelected={trashUntrackedAssets}
        onMoveFile={moveUntrackedAsset}
      />
      <ProjectExternalConflictDialog
        saveUnitId={
          externalConflictIdentity !== dismissedExternalConflict
            ? (externalConflict?.saveUnitId ?? null)
            : null
        }
        conflict={
          externalConflictIdentity !== dismissedExternalConflict
            ? (externalConflict?.conflict ?? null)
            : null
        }
        busy={externalConflictBusy}
        onUseDisk={() => void handleUseDiskExternalConflict()}
        onKeepMine={() => void keepMineForExternalConflict()}
        onContinueEditing={() => setDismissedExternalConflict(externalConflictIdentity)}
      />
      <CandidateRepairReadyDialog
        blocked={
          alert !== null ||
          newProjectOpen ||
          projectImportRequest !== null ||
          projectOpening ||
          (externalConflict !== null && externalConflictIdentity !== dismissedExternalConflict)
        }
      />
      <Dialog
        open={alert !== null}
        onOpenChange={(open) => {
          if (!open) setAlert(null);
        }}
      >
        <DialogPopup className="flex max-h-[calc(100dvh-2rem)] min-h-0 flex-col overflow-hidden sm:max-w-lg">
          <DialogTitle className="shrink-0 pr-8">{alert?.title ?? 'Workspace warning'}</DialogTitle>
          <div
            data-testid="workspace-alert-scroll"
            className="min-h-0 flex-1 space-y-3 overflow-y-auto overscroll-contain break-words pr-1"
            tabIndex={0}
          >
            <DialogDescription className="whitespace-pre-wrap">
              {alert?.repairCandidateId
                ? (projectOpenDiagnosticDetails(alert.diagnostics ?? [])[0]?.message ??
                  alert.message)
                : alert?.message}
            </DialogDescription>
            {alert?.repairCandidateId ? (
              <div className="space-y-2 text-xs text-muted-foreground">
                {projectOpenDiagnosticDetails(alert.diagnostics ?? []).map((detail, index) => (
                  <div key={index} className="space-y-1">
                    {index > 0 ? <p className="text-foreground">{detail.message}</p> : null}
                    {detail.location ? <p className="font-mono">{detail.location}</p> : null}
                  </div>
                ))}
              </div>
            ) : null}
            {alert?.actionError ? (
              <p role="alert" className="text-xs text-destructive">
                {alert.actionError}
              </p>
            ) : null}
          </div>
          <div className="flex shrink-0 justify-end gap-2">
            {alert?.repairCandidateId ? (
              <Button
                size="sm"
                variant="outline"
                disabled={candidateAiOpening}
                onClick={() => {
                  const id = alert.repairCandidateId!;
                  const candidate = useCandidateRepairStore.getState().entries[id];
                  if (candidate)
                    navigateToWorkbenchTarget({
                      tab: buildCandidateRepairTab(id, candidate.root),
                      target: {
                        id: 'source.line',
                        payload: {
                          line:
                            candidate.diagnostics.find((diagnostic) => diagnostic.line)?.line ?? 1,
                          column:
                            candidate.diagnostics.find((diagnostic) => diagnostic.column)?.column ??
                            1,
                        },
                      },
                    });
                  setAlert(null);
                }}
              >
                {t('candidateRepair.manualEdit')}
              </Button>
            ) : null}
            {alert?.repairCandidateId ? (
              <Button
                size="sm"
                disabled={candidateAiOpening}
                onClick={() => void openCandidateAiRepair()}
              >
                {t('candidateRepair.fixWithAi')}
                <Sparkles data-icon="inline-end" aria-hidden="true" />
              </Button>
            ) : (
              <Button size="sm" onClick={() => setAlert(null)}>
                OK
              </Button>
            )}
          </div>
        </DialogPopup>
      </Dialog>
      <div className="flex h-7 items-center border-t bg-muted/30 px-3">
        <span className="font-mono text-[10px] text-muted-foreground">
          {nodes.reduce((count, node) => count + (node.children?.length ?? 0), 0)} records
          {saveDirty ? ' • dirty' : ''}
          {isSaving ? ' • saving' : ''}
        </span>
        <span className="mx-2 text-muted-foreground/30">|</span>
        <span className="font-mono text-[10px] text-muted-foreground">
          Preview {previewConnectionState}
        </span>
        <span className="mx-2 text-muted-foreground/30">|</span>
        <ComfyUiStatusIndicator />
        <span className="truncate font-mono text-[10px] text-muted-foreground">
          {statusMessage}
        </span>
        {projectFilePath ? (
          <button
            type="button"
            className="ml-auto shrink-0 rounded px-2 text-[10px] text-muted-foreground hover:bg-accent hover:text-accent-foreground"
            title={t('assetDiscovery.openTitle')}
            onClick={() => void reopenUntrackedAssetsDialog()}
          >
            {t('assetDiscovery.open', { count: untrackedAssetFiles.length })}
          </button>
        ) : null}
      </div>
      {assetDiscoveryNotification.length > 0 && !untrackedAssetDialogOpen ? (
        <div
          role="status"
          className="fixed bottom-10 right-4 z-50 flex max-w-sm items-center gap-3 rounded-md border bg-background p-3 text-sm shadow-lg"
        >
          <span>
            {t('assetDiscovery.notification', { count: assetDiscoveryNotification.length })}
          </span>
          <Button
            size="sm"
            onClick={() => {
              dismissAssetNotification();
              setUntrackedAssetDialogOpen(true);
            }}
          >
            {t('assetDiscovery.review')}
          </Button>
          <Button size="sm" variant="ghost" onClick={dismissAssetNotification}>
            {t('assetDiscovery.dismiss')}
          </Button>
        </div>
      ) : null}
    </div>
  );
}
