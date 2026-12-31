import { contextBridge, ipcRenderer } from 'electron';
import type { NovelTeaElectronApi } from './shared/electron-api';
import type { EditorValidationAuthority } from './shared/editor-tooling';
import { IPC_CHANNELS } from './shared/ipc-channels';
import { normalizeEditorIpcBoundaryError } from './shared/editor-ipc-boundary';

async function invokeGuarded<Result>(channel: string, ...arguments_: unknown[]): Promise<Result> {
  try {
    return await ipcRenderer.invoke(channel, ...arguments_);
  } catch (error) {
    throw normalizeEditorIpcBoundaryError(error);
  }
}

const api: NovelTeaElectronApi = {
  getAppInfo: () => invokeGuarded(IPC_CHANNELS.GET_APP_INFO),
  getDefaultProjectDirectory: () => invokeGuarded(IPC_CHANNELS.GET_DEFAULT_PROJECT_DIRECTORY),
  selectDirectory: (options = {}) => invokeGuarded(IPC_CHANNELS.SELECT_DIRECTORY, options),
  validateDirectory: (path) => invokeGuarded(IPC_CHANNELS.VALIDATE_DIRECTORY, path),
  selectProjectDirectory: () => invokeGuarded(IPC_CHANNELS.SELECT_PROJECT_DIRECTORY),
  selectPackageOutputPath: (defaultPath: string | null = null) =>
    invokeGuarded(IPC_CHANNELS.SELECT_PACKAGE_OUTPUT_PATH, defaultPath),
  selectTemplateArchivePath: () => invokeGuarded(IPC_CHANNELS.SELECT_TEMPLATE_ARCHIVE_PATH),
  showItemInFolder: (path: string) => invokeGuarded(IPC_CHANNELS.SHOW_ITEM_IN_FOLDER, path),
  previewExportedPackage: (projectSessionId: string, packagePath: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.PREVIEW_EXPORTED_PACKAGE, projectSessionId, packagePath),
  openExternal: (url: string) => invokeGuarded(IPC_CHANNELS.OPEN_EXTERNAL, url),
  zoomIn: () => invokeGuarded(IPC_CHANNELS.ZOOM_IN),
  zoomOut: () => invokeGuarded(IPC_CHANNELS.ZOOM_OUT),
  resetZoom: () => invokeGuarded(IPC_CHANNELS.RESET_ZOOM),
  minimizeAppWindow: () => invokeGuarded(IPC_CHANNELS.MINIMIZE_APP_WINDOW),
  toggleMaximizeAppWindow: () => invokeGuarded(IPC_CHANNELS.TOGGLE_MAXIMIZE_APP_WINDOW),
  requestAppWindowExit: () => invokeGuarded(IPC_CHANNELS.REQUEST_APP_WINDOW_EXIT),
  completeAppWindowExit: () => invokeGuarded(IPC_CHANNELS.COMPLETE_APP_WINDOW_EXIT),
  onAppWindowBeforeClose: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, request: unknown) =>
      callback(request as never);
    ipcRenderer.on(IPC_CHANNELS.APP_WINDOW_BEFORE_CLOSE, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.APP_WINDOW_BEFORE_CLOSE, listener);
  },
  onEditorShortcut: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, command: unknown) =>
      callback(command as never);
    ipcRenderer.on(IPC_CHANNELS.EDITOR_SHORTCUT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.EDITOR_SHORTCUT, listener);
  },
  syncHotkeyOverrides: (overrides) => invokeGuarded(IPC_CHANNELS.HOTKEYS_SYNC_OVERRIDES, overrides),
  setHotkeyRecording: (recording) => invokeGuarded(IPC_CHANNELS.HOTKEYS_SET_RECORDING, recording),
  onToolingActivity: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, record: unknown) =>
      callback(record as never);
    ipcRenderer.on(IPC_CHANNELS.TOOLING_ACTIVITY_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.TOOLING_ACTIVITY_EVENT, listener);
  },
  isAppWindowMaximized: () => invokeGuarded(IPC_CHANNELS.IS_APP_WINDOW_MAXIMIZED),
  setNativeWindowFrame: (nativeFrame: boolean) =>
    invokeGuarded(IPC_CHANNELS.SET_NATIVE_WINDOW_FRAME, nativeFrame),
  ensureTerminalState: () => invokeGuarded(IPC_CHANNELS.TERMINAL_ENSURE_STATE),
  createTerminalSession: () => invokeGuarded(IPC_CHANNELS.TERMINAL_CREATE_SESSION),
  probeRepairHarnesses: () => invokeGuarded(IPC_CHANNELS.REPAIR_HARNESS_PROBE),
  repairModelCatalog: (harness, refresh) =>
    invokeGuarded(IPC_CHANNELS.REPAIR_MODEL_CATALOG, harness, refresh),
  launchRepairHarness: (request) => invokeGuarded(IPC_CHANNELS.REPAIR_HARNESS_LAUNCH, request),
  selectTerminalSession: (sessionId) =>
    invokeGuarded(IPC_CHANNELS.TERMINAL_SELECT_SESSION, sessionId),
  closeTerminalSession: (request) => invokeGuarded(IPC_CHANNELS.TERMINAL_CLOSE_SESSION, request),
  relaunchTerminalSession: (sessionId) =>
    invokeGuarded(IPC_CHANNELS.TERMINAL_RELAUNCH_SESSION, sessionId),
  writeTerminal: (sessionId, data) => invokeGuarded(IPC_CHANNELS.TERMINAL_WRITE, sessionId, data),
  resizeTerminal: (request) => invokeGuarded(IPC_CHANNELS.TERMINAL_RESIZE, request),
  showTerminalNotification: (request) =>
    invokeGuarded(IPC_CHANNELS.TERMINAL_SHOW_NOTIFICATION, request),
  onTerminalEvent: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, event: unknown) =>
      callback(event as never);
    ipcRenderer.on(IPC_CHANNELS.TERMINAL_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.TERMINAL_EVENT, listener);
  },
  onTerminalNotificationClick: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, event: Parameters<typeof callback>[0]) =>
      callback(event);
    ipcRenderer.on(IPC_CHANNELS.TERMINAL_NOTIFICATION_CLICK, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.TERMINAL_NOTIFICATION_CLICK, listener);
  },
  getEnginePreviewSession: (projectSessionId: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.GET_ENGINE_PREVIEW_SESSION, projectSessionId),
  reloadEnginePreview: (projectSessionId: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.RELOAD_ENGINE_PREVIEW, projectSessionId),
  getBuiltinPreviewSession: (scene) =>
    invokeGuarded(IPC_CHANNELS.GET_BUILTIN_PREVIEW_SESSION, scene),
  createProject: (request) => invokeGuarded(IPC_CHANNELS.CREATE_PROJECT, request),
  takePendingProjectImport: () => invokeGuarded(IPC_CHANNELS.TAKE_PENDING_PROJECT_IMPORT),
  completeProjectImport: (request) => invokeGuarded(IPC_CHANNELS.COMPLETE_PROJECT_IMPORT, request),
  onProjectImportRequested: (callback) => {
    const listener = () => callback();
    ipcRenderer.on(IPC_CHANNELS.PROJECT_IMPORT_REQUESTED_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.PROJECT_IMPORT_REQUESTED_EVENT, listener);
  },
  openProject: (projectPath) => invokeGuarded(IPC_CHANNELS.OPEN_PROJECT, projectPath),
  observeRepairCandidate: (id: string) => invokeGuarded(IPC_CHANNELS.OBSERVE_REPAIR_CANDIDATE, id),
  onRepairCandidateStatus: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, status: Parameters<typeof callback>[0]) =>
      callback(status);
    ipcRenderer.on(IPC_CHANNELS.REPAIR_CANDIDATE_STATUS_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.REPAIR_CANDIDATE_STATUS_EVENT, listener);
  },
  readRepairCandidate: (id: string) => invokeGuarded(IPC_CHANNELS.READ_REPAIR_CANDIDATE, id),
  saveRepairCandidate: (id: string, expectedRevision: string, text: string) =>
    invokeGuarded(IPC_CHANNELS.SAVE_REPAIR_CANDIDATE, id, expectedRevision, text),
  closeRepairCandidate: (id: string) => invokeGuarded(IPC_CHANNELS.CLOSE_REPAIR_CANDIDATE, id),
  closeActiveProject: () => invokeGuarded(IPC_CHANNELS.CLOSE_ACTIVE_PROJECT),
  nativeProjectPatch: (projectSessionId, expectedRevision, patches, layoutCopySources) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_PATCH,
      projectSessionId,
      expectedRevision,
      patches,
      layoutCopySources,
    ),
  nativeProjectSaveUnit: (projectSessionId, expectedRevision, saveUnitIds, options) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_SAVE_UNIT,
      projectSessionId,
      expectedRevision,
      saveUnitIds,
      options,
    ),
  nativeProjectSaveText: (projectSessionId, expectedRevision, path, diskRevision, text, keepMine) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_SAVE_TEXT,
      projectSessionId,
      expectedRevision,
      path,
      diskRevision,
      text,
      keepMine,
    ),
  nativeProjectStageText: (projectSessionId, expectedRevision, path, diskRevision, text) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_STAGE_TEXT,
      projectSessionId,
      expectedRevision,
      path,
      diskRevision,
      text,
    ),
  nativeProjectFlushWorkingSources: (projectSessionId) =>
    invokeGuarded(IPC_CHANNELS.NATIVE_PROJECT_FLUSH_WORKING_SOURCES, projectSessionId),
  nativeProjectValidate: (
    projectSessionId,
    expectedRevision,
    fullStages,
    projectionRevision,
    knownDiagnosticsId,
    includePrediction,
  ) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_VALIDATE,
      projectSessionId,
      expectedRevision,
      fullStages ?? false,
      projectionRevision,
      knownDiagnosticsId,
      includePrediction,
    ),
  onNativeProjectValidation: (callback) => {
    const listener = (
      _event: Electron.IpcRendererEvent,
      result: import('./shared/editor-tooling').NativeProjectValidationResponse,
    ) => callback(result);
    ipcRenderer.on(IPC_CHANNELS.NATIVE_PROJECT_VALIDATION_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.NATIVE_PROJECT_VALIDATION_EVENT, listener);
  },
  nativeProjectSemanticGraph: (projectSessionId, expectedRevision, knownGraphGeneration) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_SEMANTIC_GRAPH,
      projectSessionId,
      expectedRevision,
      ...(knownGraphGeneration === undefined ? [] : [knownGraphGeneration]),
    ),
  nativeProjectSpeechText: (projectSessionId, assetId, key) =>
    invokeGuarded(IPC_CHANNELS.NATIVE_PROJECT_SPEECH_TEXT, projectSessionId, assetId, key),
  nativeProjectReconcile: (projectSessionId, expectedRevision, owner) =>
    invokeGuarded(IPC_CHANNELS.NATIVE_PROJECT_RECONCILE, projectSessionId, expectedRevision, owner),
  nativeProjectImportWorkingSources: (projectSessionId, expectedRevision) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_IMPORT_WORKING_SOURCES,
      projectSessionId,
      expectedRevision,
    ),
  nativeProjectUseDiskUnit: (projectSessionId, expectedRevision, saveUnitId, mode) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_USE_DISK_UNIT,
      projectSessionId,
      expectedRevision,
      saveUnitId,
      mode,
    ),
  nativeProjectPrepareRuntime: (
    projectSessionId,
    expectedRevision,
    shaderVariant,
    previewLocale = null,
    videoQuality,
    profileId,
  ) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_PREPARE_RUNTIME,
      projectSessionId,
      expectedRevision,
      shaderVariant,
      previewLocale,
      ...(videoQuality !== undefined || profileId !== undefined ? [videoQuality, profileId] : []),
    ),
  nativeProjectStageRuntimeVideo: (projectSessionId, assetId, cinematic = false) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_STAGE_RUNTIME_VIDEO,
      projectSessionId,
      assetId,
      cinematic,
    ),
  nativeProjectReleaseRuntime: (projectSessionId, artifactHandle) =>
    invokeGuarded(IPC_CHANNELS.NATIVE_PROJECT_RELEASE_RUNTIME, projectSessionId, artifactHandle),
  nativeProjectPrepareFocusedWorking: (
    projectSessionId,
    expectedRevision,
    request,
    shaderVariant,
  ) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_PREPARE_FOCUSED_WORKING,
      projectSessionId,
      expectedRevision,
      request,
      shaderVariant,
    ),
  nativeProjectInspectModelAsset: (projectSessionId, expectedRevision, assetId) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_INSPECT_MODEL_ASSET,
      projectSessionId,
      expectedRevision,
      assetId,
    ),
  nativeProjectPlanModelStageImport: (projectSessionId, expectedRevision, request) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_PLAN_MODEL_STAGE_IMPORT,
      projectSessionId,
      expectedRevision,
      request,
    ),
  nativeProjectExtractModelTexture: (projectSessionId, expectedRevision, request) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_EXTRACT_MODEL_TEXTURE,
      projectSessionId,
      expectedRevision,
      request,
    ),
  nativeProjectDiscardModelTexture: (projectSessionId, projectRelativePath) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_DISCARD_MODEL_TEXTURE,
      projectSessionId,
      projectRelativePath,
    ),
  nativeProjectTestReadiness: (projectSessionId, expectedRevision, testId) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_TEST_READINESS,
      projectSessionId,
      expectedRevision,
      testId,
    ),
  nativeProjectRunTest: (projectSessionId, expectedRevision, testId) =>
    invokeGuarded(IPC_CHANNELS.NATIVE_PROJECT_RUN_TEST, projectSessionId, expectedRevision, testId),
  onNativeProjectTestProgress: (callback) => {
    const listener = (
      _event: Electron.IpcRendererEvent,
      progress: import('./shared/editor-tooling').NativeTestProgress,
    ) => callback(progress);
    ipcRenderer.on(IPC_CHANNELS.NATIVE_PROJECT_TEST_PROGRESS, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.NATIVE_PROJECT_TEST_PROGRESS, listener);
  },
  nativeProjectRunSuite: (projectSessionId, expectedRevision) =>
    invokeGuarded(IPC_CHANNELS.NATIVE_PROJECT_RUN_SUITE, projectSessionId, expectedRevision),
  nativeProjectPrepareExport: (projectSessionId, expectedRevision, mode, profileId) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_PREPARE_EXPORT,
      projectSessionId,
      expectedRevision,
      mode,
      profileId,
    ),
  nativeProjectExportPackage: (
    projectSessionId,
    expectedRevision,
    outputPath,
    allowLocalizationWarnings,
  ) =>
    invokeGuarded(
      IPC_CHANNELS.NATIVE_PROJECT_EXPORT_PACKAGE,
      projectSessionId,
      expectedRevision,
      outputPath,
      allowLocalizationWarnings,
    ),
  validateProject: (
    projectSessionId: string,
    project: unknown,
    authority: EditorValidationAuthority,
  ) => ipcRenderer.invoke(IPC_CHANNELS.VALIDATE_PROJECT, projectSessionId, project, authority),
  exportProjectToPlatform: (projectSessionId: string, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.EXPORT_PROJECT_TO_PLATFORM, projectSessionId, request),
  onPlatformExportProgress: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, progress: unknown) =>
      callback(progress as never);
    ipcRenderer.on(IPC_CHANNELS.PLATFORM_EXPORT_PROGRESS_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.PLATFORM_EXPORT_PROGRESS_EVENT, listener);
  },
  cancelPlatformExport: (projectSessionId: string, operationId: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.CANCEL_PLATFORM_EXPORT, projectSessionId, operationId),
  listPlayerTemplates: (query = {}) =>
    ipcRenderer.invoke(IPC_CHANNELS.LIST_PLAYER_TEMPLATES, query),
  inspectPlayerTemplate: (templateId, buildId) =>
    ipcRenderer.invoke(IPC_CHANNELS.INSPECT_PLAYER_TEMPLATE, templateId, buildId),
  installPlayerTemplate: (request) =>
    ipcRenderer.invoke(IPC_CHANNELS.INSTALL_PLAYER_TEMPLATE, request),
  downloadPlayerTemplate: (request) =>
    ipcRenderer.invoke(IPC_CHANNELS.DOWNLOAD_PLAYER_TEMPLATE, request),
  removePlayerTemplate: (templateId, buildId) =>
    ipcRenderer.invoke(IPC_CHANNELS.REMOVE_PLAYER_TEMPLATE, templateId, buildId),
  resolvePlayerTemplate: (request) =>
    ipcRenderer.invoke(IPC_CHANNELS.RESOLVE_PLAYER_TEMPLATE, request),
  compileShaders: (projectSessionId: string, shaderProject: unknown, options = {}) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMPILE_SHADERS, projectSessionId, shaderProject, options),
  videoPreparationStatus: (session, asset, demand) =>
    ipcRenderer.invoke(IPC_CHANNELS.VIDEO_PREPARATION_STATUS, session, asset, demand),
  videoPreparationSnapshot: (session = null) =>
    ipcRenderer.invoke(IPC_CHANNELS.VIDEO_PREPARATION_SNAPSHOT, session),
  cancelVideoPreparation: (session, asset) =>
    ipcRenderer.invoke(IPC_CHANNELS.VIDEO_PREPARATION_CANCEL, session, asset),
  resumeVideoPreparation: (session, asset) =>
    ipcRenderer.invoke(IPC_CHANNELS.VIDEO_PREPARATION_RESUME, session, asset),
  retryVideoPreparation: (session, asset) =>
    ipcRenderer.invoke(IPC_CHANNELS.VIDEO_PREPARATION_RETRY, session, asset),
  resumeCancelledVideoPreparations: (session, assetIds) =>
    ipcRenderer.invoke(IPC_CHANNELS.VIDEO_PREPARATION_RESUME_CANCELLED, session, assetIds),
  setBackgroundProcessingPaused: (paused) =>
    ipcRenderer.invoke(IPC_CHANNELS.VIDEO_PREPARATION_SET_PAUSED, paused),
  prepareVideoForExport: (session, assetId, profileId) =>
    ipcRenderer.invoke(
      IPC_CHANNELS.VIDEO_PREPARE_FOR_EXPORT,
      session,
      assetId,
      ...(profileId !== undefined ? [profileId] : []),
    ),
  inspectExportVideoCache: (session, assetId, profileIds) =>
    ipcRenderer.invoke(
      IPC_CHANNELS.VIDEO_INSPECT_EXPORT_CACHE,
      session,
      assetId,
      ...(profileIds !== undefined ? [profileIds] : []),
    ),
  onVideoPreparationEvent: (callback) => {
    const listener = (
      _event: Electron.IpcRendererEvent,
      snapshot: import('./shared/background-processing').BackgroundProcessingSnapshot,
    ) => callback(snapshot);
    ipcRenderer.on(IPC_CHANNELS.VIDEO_PREPARATION_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.VIDEO_PREPARATION_EVENT, listener);
  },
  probeVideoTimeline: (projectSessionId: string, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.PROBE_VIDEO_TIMELINE, projectSessionId, request),
  loadUserExportConfig: () => ipcRenderer.invoke(IPC_CHANNELS.LOAD_USER_EXPORT_CONFIG),
  saveUserExportConfig: (value) => ipcRenderer.invoke(IPC_CHANNELS.SAVE_USER_EXPORT_CONFIG, value),
  loadUserPreferences: () => ipcRenderer.invoke(IPC_CHANNELS.LOAD_USER_PREFERENCES),
  saveUserPreferences: (value) => ipcRenderer.invoke(IPC_CHANNELS.SAVE_USER_PREFERENCES, value),
  saveProjectContent: (
    projectSessionId: string,
    request: import('./shared/editor-tooling').ProjectContentSaveRequest,
    editorState: import('./shared/project-schema/editor-project-state').EditorProjectState,
  ) =>
    ipcRenderer.invoke(IPC_CHANNELS.SAVE_PROJECT_CONTENT, projectSessionId, request, editorState),
  saveProjectEditorMetadata: (
    projectSessionId: string,
    editorState: import('./shared/project-schema/editor-project-state').EditorProjectState,
    recoveryFileOwnershipHints: Record<string, string[]> = {},
  ) =>
    ipcRenderer.invoke(
      IPC_CHANNELS.SAVE_PROJECT_EDITOR_METADATA,
      projectSessionId,
      editorState,
      recoveryFileOwnershipHints,
    ),
  saveProjectCopyAs: (
    projectSessionId: string,
    project: unknown,
    workingProjectAssetPaths: string[] = [],
    scriptSourcePaths: Record<string, string> = {},
  ) =>
    ipcRenderer.invoke(
      IPC_CHANNELS.SAVE_PROJECT_COPY_AS,
      projectSessionId,
      project,
      workingProjectAssetPaths,
      scriptSourcePaths,
    ),
  importAssets: (projectSessionId: string, options = {}) =>
    ipcRenderer.invoke(IPC_CHANNELS.IMPORT_ASSETS, projectSessionId, options),
  reimportAsset: (projectSessionId: string, projectRelativePath: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.REIMPORT_ASSET, projectSessionId, projectRelativePath),
  auditProjectAssets: (projectSessionId: string, project: unknown) =>
    ipcRenderer.invoke(IPC_CHANNELS.AUDIT_PROJECT_ASSETS, projectSessionId, project),
  importUntrackedProjectAssets: (projectSessionId: string, projectRelativePaths: string[]) =>
    ipcRenderer.invoke(
      IPC_CHANNELS.IMPORT_UNTRACKED_PROJECT_ASSETS,
      projectSessionId,
      projectRelativePaths,
    ),
  organizeUntrackedProjectAsset: (projectSessionId, project, projectRelativePath, action) =>
    ipcRenderer.invoke(
      IPC_CHANNELS.ORGANIZE_UNTRACKED_PROJECT_ASSET,
      projectSessionId,
      project,
      projectRelativePath,
      action,
    ),
  listProjectAttachmentFiles: (projectSessionId) =>
    ipcRenderer.invoke(IPC_CHANNELS.LIST_PROJECT_ATTACHMENT_FILES, projectSessionId),
  importProjectAttachmentFiles: (request) =>
    ipcRenderer.invoke(IPC_CHANNELS.IMPORT_PROJECT_ATTACHMENT_FILES, request),
  inspectProjectAttachmentFile: (projectSessionId, path) =>
    ipcRenderer.invoke(IPC_CHANNELS.INSPECT_PROJECT_ATTACHMENT_FILE, projectSessionId, path),
  openProjectAttachmentFile: (projectSessionId, path, action) =>
    ipcRenderer.invoke(IPC_CHANNELS.OPEN_PROJECT_ATTACHMENT_FILE, projectSessionId, path, action),
  trashProjectAssetFiles: (projectSessionId: string, projectRelativePaths: string[]) =>
    ipcRenderer.invoke(
      IPC_CHANNELS.TRASH_PROJECT_ASSET_FILES,
      projectSessionId,
      projectRelativePaths,
    ),
  restoreProjectAssetFiles: (projectSessionId: string, moves) =>
    ipcRenderer.invoke(IPC_CHANNELS.RESTORE_PROJECT_ASSET_FILES, projectSessionId, moves),
  purgeProjectTrash: (projectSessionId: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.PURGE_PROJECT_TRASH, projectSessionId),
  startProjectWorkspaceWatcher: (projectSessionId: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.START_PROJECT_WORKSPACE_WATCHER, projectSessionId),
  stopProjectWorkspaceWatcher: (projectSessionId: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.STOP_PROJECT_WORKSPACE_WATCHER, projectSessionId),
  onProjectWorkspaceChanged: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, event: unknown) =>
      callback(event as never);
    ipcRenderer.on(IPC_CHANNELS.PROJECT_WORKSPACE_WATCH_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.PROJECT_WORKSPACE_WATCH_EVENT, listener);
  },
  resolveProjectOriginalAssetUrl: (projectSessionId: string, assetId: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.RESOLVE_PROJECT_ORIGINAL_ASSET_URL, projectSessionId, assetId),
  readProjectMaskRaster: (projectSessionId: string, assetId: string) =>
    ipcRenderer.invoke(IPC_CHANNELS.READ_PROJECT_MASK_RASTER, projectSessionId, assetId),
  generateProjectAudioVisemes: (projectSessionId, assetId, contentHash, workingSidecar) =>
    invokeGuarded(
      IPC_CHANNELS.GENERATE_PROJECT_AUDIO_VISEMES,
      projectSessionId,
      assetId,
      contentHash,
      workingSidecar,
    ),
  inspectProjectAudioWaveform: (projectSessionId, assetId) =>
    invokeGuarded(IPC_CHANNELS.INSPECT_PROJECT_AUDIO_WAVEFORM, projectSessionId, assetId),
  readProjectAudioWaveformBytes: (projectSessionId, assetId, contentHash, sampleRate) =>
    invokeGuarded(
      IPC_CHANNELS.READ_PROJECT_AUDIO_WAVEFORM_BYTES,
      projectSessionId,
      assetId,
      contentHash,
      sampleRate,
    ),
  inspectProjectAssetMetadata: (projectSessionId: string, assetId: string) =>
    invokeGuarded(IPC_CHANNELS.INSPECT_PROJECT_ASSET_METADATA, projectSessionId, assetId),
  requestImageThumbnail: (request) =>
    ipcRenderer.invoke(IPC_CHANNELS.REQUEST_IMAGE_THUMBNAIL, request),
  prewarmImageThumbnails: (request) =>
    ipcRenderer.invoke(IPC_CHANNELS.PREWARM_IMAGE_THUMBNAILS, request),
  cancelImageThumbnailPrewarm: (request) =>
    ipcRenderer.invoke(IPC_CHANNELS.CANCEL_IMAGE_THUMBNAIL_PREWARM, request),
  clearEditorCache: () => ipcRenderer.invoke(IPC_CHANNELS.CLEAR_EDITOR_CACHE),
  onEditorCacheEpoch: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, event: unknown) =>
      callback(event as never);
    ipcRenderer.on(IPC_CHANNELS.EDITOR_CACHE_EPOCH_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.EDITOR_CACHE_EPOCH_EVENT, listener);
  },
  inspectVideoCache: () => ipcRenderer.invoke(IPC_CHANNELS.INSPECT_VIDEO_CACHE),
  clearVideoCache: () => ipcRenderer.invoke(IPC_CHANNELS.CLEAR_VIDEO_CACHE),
  listProjectSourceFiles: (request) =>
    invokeGuarded(IPC_CHANNELS.LIST_PROJECT_SOURCE_FILES, request),
  projectSourceUsages: (request) => invokeGuarded(IPC_CHANNELS.PROJECT_SOURCE_USAGES, request),
  mutateProjectSources: (request) => invokeGuarded(IPC_CHANNELS.MUTATE_PROJECT_SOURCES, request),
  writeProjectSource: (request) => invokeGuarded(IPC_CHANNELS.WRITE_PROJECT_SOURCE, request),
  readProjectTextSources: (request) =>
    invokeGuarded(IPC_CHANNELS.READ_PROJECT_TEXT_SOURCES, request),
  readEngineShaderSource: (sourceIdentity) =>
    invokeGuarded(IPC_CHANNELS.READ_ENGINE_SHADER_SOURCE, sourceIdentity),
  loadComfyUiUserConfig: () => ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_LOAD_USER_CONFIG),
  saveComfyUiUserConfig: (config) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_SAVE_USER_CONFIG, config),
  checkComfyUiConnection: (config) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_CHECK_CONNECTION, config),
  getComfyUiQueue: (config) => ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_GET_QUEUE, config),
  listComfyUiWorkflowLibrary: (projectSessionId, request = {}) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_LIST_WORKFLOW_LIBRARY, projectSessionId, request),
  copyComfyUiWorkflow: (projectSessionId, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_COPY_WORKFLOW, projectSessionId, request),
  deleteComfyUiWorkflow: (projectSessionId, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_DELETE_WORKFLOW, projectSessionId, request),
  renameComfyUiWorkflow: (projectSessionId, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_RENAME_WORKFLOW, projectSessionId, request),
  importComfyUiWorkflowToLibrary: (request) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_IMPORT_WORKFLOW_TO_LIBRARY, request),
  repairComfyUiWorkflowInLibrary: (projectSessionId, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_REPAIR_WORKFLOW_IN_LIBRARY, projectSessionId, request),
  revealComfyUiWorkflow: (projectSessionId, workflowKey) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_REVEAL_WORKFLOW, projectSessionId, workflowKey),
  verifyComfyUiWorkflowLibrary: (projectSessionId, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_VERIFY_WORKFLOW_LIBRARY, projectSessionId, request),
  analyzeComfyUiWorkflowImport: (projectSessionId, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_ANALYZE_WORKFLOW_IMPORT, projectSessionId, request),
  generateComfyUiImage: (projectSessionId, config, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_GENERATE_IMAGE, projectSessionId, config, request),
  editComfyUiImage: (projectSessionId, config, request) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_EDIT_IMAGE, projectSessionId, config, request),
  cancelComfyUiJob: (projectSessionId, config) =>
    ipcRenderer.invoke(IPC_CHANNELS.COMFYUI_CANCEL_JOB, projectSessionId, config),
  onComfyUiProgress: (callback) => {
    const listener = (_event: Electron.IpcRendererEvent, progress: unknown) =>
      callback(progress as never);
    ipcRenderer.on(IPC_CHANNELS.COMFYUI_PROGRESS_EVENT, listener);
    return () => ipcRenderer.removeListener(IPC_CHANNELS.COMFYUI_PROGRESS_EVENT, listener);
  },
};

contextBridge.exposeInMainWorld('noveltea', api);
