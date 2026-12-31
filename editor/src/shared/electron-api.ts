import type { EditorValidationAuthority } from './editor-tooling';

export interface AppInfo {
  version: string;
  electronVersion: string;
  platform: string;
  arch: string;
  packaged: boolean;
  frameless: boolean;
  nativeFrame: boolean;
  preferredSystemLanguages: string[];
  systemLocale: string;
}

interface NovelTeaElectronApiContract {
  getAppInfo(): Promise<AppInfo>;
  getDefaultProjectDirectory(): Promise<string>;
  selectDirectory(options?: {
    title?: string;
    defaultPath?: string | null;
  }): Promise<string | null>;
  validateDirectory(path: string): Promise<boolean>;
  selectProjectDirectory(): Promise<string | null>;
  selectPackageOutputPath(defaultPath?: string | null): Promise<string | null>;
  selectTemplateArchivePath(): Promise<string | null>;
  showItemInFolder(path: string): Promise<void>;
  previewExportedPackage(
    projectSessionId: string,
    packagePath: string,
  ): Promise<PackagePreviewResponse>;
  openExternal(url: string): Promise<void>;
  zoomIn(): Promise<number>;
  zoomOut(): Promise<number>;
  resetZoom(): Promise<number>;
  minimizeAppWindow(): Promise<void>;
  toggleMaximizeAppWindow(): Promise<boolean>;
  requestAppWindowExit(): Promise<void>;
  completeAppWindowExit(): Promise<void>;
  onAppWindowBeforeClose(
    callback: (request: import('./terminal').TerminalWindowCloseRequest) => void,
  ): () => void;
  onEditorShortcut(callback: (command: EditorHotkeyId) => void): () => void;
  syncHotkeyOverrides(overrides: EditorHotkeyOverrides): Promise<void>;
  setHotkeyRecording(recording: boolean): Promise<void>;
  onToolingActivity(
    callback: (record: import('./tooling-activity').ToolingActivityRecord) => void,
  ): () => void;
  isAppWindowMaximized(): Promise<boolean>;
  setNativeWindowFrame(nativeFrame: boolean): Promise<AppInfo>;
  ensureTerminalState(): Promise<import('./terminal').TerminalHostSnapshot>;
  createTerminalSession(): Promise<import('./terminal').TerminalHostSnapshot>;
  probeRepairHarnesses(): Promise<import('./repair-harness').RepairHarness[]>;
  repairModelCatalog(
    harness: import('./repair-harness').RepairHarness,
    refresh?: boolean,
  ): Promise<import('./repair-harness').RepairModelCatalog>;
  launchRepairHarness(
    request: import('./repair-harness').RepairHarnessLaunchRequest,
  ): Promise<import('./terminal').TerminalHostSnapshot>;
  selectTerminalSession(sessionId: string): Promise<import('./terminal').TerminalHostSnapshot>;
  closeTerminalSession(
    request: import('./terminal').TerminalCloseRequest,
  ): Promise<import('./terminal').TerminalCloseResult>;
  relaunchTerminalSession(sessionId: string): Promise<import('./terminal').TerminalHostSnapshot>;
  writeTerminal(sessionId: string, data: string): Promise<void>;
  resizeTerminal(request: import('./terminal').TerminalResizeRequest): Promise<void>;
  showTerminalNotification(
    request: import('./terminal').TerminalNotificationRequest,
  ): Promise<boolean>;
  onTerminalEvent(callback: (event: import('./terminal').TerminalEvent) => void): () => void;
  onTerminalNotificationClick(
    callback: (event: import('./terminal').TerminalNotificationClickEvent) => void,
  ): () => void;
  getEnginePreviewSession(projectSessionId: string): Promise<EnginePreviewSession>;
  reloadEnginePreview(projectSessionId: string): Promise<EnginePreviewSession>;
  getBuiltinPreviewSession(scene: 'viewport-demo'): Promise<EnginePreviewSession>;
  createProject(request: CreateProjectRequest): Promise<SaveProjectResponse>;
  takePendingProjectImport(): Promise<
    import('./project-import-handoff').DesktopProjectImportRequest | null
  >;
  completeProjectImport(
    request: import('./project-import-handoff').CompleteDesktopProjectImportRequest,
  ): Promise<import('./project-import-handoff').DesktopProjectImportResult>;
  onProjectImportRequested(callback: () => void): () => void;
  openProject(
    projectPath: string | import('./project-candidate-repair').OpenReadyRepairCandidate,
  ): Promise<OpenProjectResponse>;
  observeRepairCandidate(
    id: string,
  ): Promise<import('./project-candidate-repair').CandidateRepairStatus | null>;
  onRepairCandidateStatus(
    callback: (status: import('./project-candidate-repair').CandidateRepairStatus) => void,
  ): () => void;
  readRepairCandidate(
    id: string,
  ): Promise<import('./project-candidate-repair').CandidateRepairSource>;
  saveRepairCandidate(
    id: string,
    expectedRevision: string,
    text: string,
  ): Promise<import('./project-candidate-repair').CandidateRepairSource>;
  closeRepairCandidate(id: string): Promise<void>;
  closeActiveProject(): Promise<void>;
  /** Revisioned native working Project mutation. Only enabled in the explicit
   * editor cutover certification mode; never a direct filesystem write. */
  nativeProjectPatch(
    projectSessionId: string,
    expectedRevision: number,
    patches: import('../renderer/project/json-patch').JsonPatchOperation[],
    layoutCopySources?: Record<string, string>,
  ): Promise<import('../main/services/native-authoring-worker-contract').PatchAck>;
  /** Revisioned native logical Save. The main-owned worker resolves physical
   * owners and performs the complete transactional source write. */
  nativeProjectSaveUnit(
    projectSessionId: string,
    expectedRevision: number,
    saveUnitIds: string | string[],
    options: {
      keepMine?: boolean;
      comments?: 'keep' | 'remove' | 'cancel' | 'perEdit';
      textPaths?: string[];
      textContents?: Record<string, string>;
      structuralPathsByOwner?: Record<string, string[]>;
      assetTransition?: import('./editor-tooling').ProjectWorkspaceCommitOptions['assetTransition'];
      saveMode?: 'journaled' | 'explicit-single-file';
    },
  ): Promise<
    import('../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult
  >;
  nativeProjectSaveText(
    projectSessionId: string,
    expectedRevision: number,
    projectRelativePath: string,
    diskRevision: string,
    text: string,
    keepMine?: boolean,
  ): Promise<
    import('../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult
  >;
  nativeProjectStageText(
    projectSessionId: string,
    expectedRevision: number,
    projectRelativePath: string,
    diskRevision: string,
    text: string,
  ): Promise<
    import('../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult
  >;
  /** Flush the current native recovery projection before giving an agent working-source paths. */
  nativeProjectFlushWorkingSources(
    projectSessionId: string,
  ): Promise<import('./editor-tooling').WorkingSourceRepresentations>;
  nativeProjectValidate(
    projectSessionId: string,
    expectedRevision: number,
    fullStages?: boolean,
    projectionRevision?: number,
    knownDiagnosticsId?: string,
    includePrediction?: boolean,
  ): Promise<import('./editor-tooling').NativeProjectValidationResponse>;
  onNativeProjectValidation(
    callback: (result: import('./editor-tooling').NativeProjectValidationResponse) => void,
  ): () => void;
  nativeProjectSemanticGraph(
    projectSessionId: string,
    expectedRevision: number,
    knownGraphGeneration?: number,
  ): Promise<import('../main/services/native-authoring-worker-contract').NativeSemanticGraphReply>;
  /** Text and fingerprints of one Voice Cue in the working Project. */
  nativeProjectSpeechText(
    projectSessionId: string,
    assetId: string,
    key: import('./project-schema/authoring-speech').SpeechTrackKey,
  ): Promise<import('../main/services/native-authoring-worker-contract').NativeSpeechTextReply>;
  nativeProjectReconcile(
    projectSessionId: string,
    expectedRevision: number,
    owner: string,
  ): Promise<
    import('../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult
  >;
  nativeProjectImportWorkingSources(
    projectSessionId: string,
    expectedRevision: number,
  ): Promise<{
    result: import('../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult;
    warnings: { sourcePath: string; message: string }[];
    textSources: Record<string, { text: string; diskRevision: string }>;
    pendingFields: Record<string, string | null>;
  }>;
  nativeProjectUseDiskUnit(
    projectSessionId: string,
    expectedRevision: number,
    saveUnitId: string,
    mode?: 'conflicts' | 'discard',
  ): Promise<
    import('../main/services/native-authoring-worker-contract').NativeAuthoringPatchResult
  >;
  nativeProjectPrepareRuntime(
    projectSessionId: string,
    expectedRevision: number,
    shaderVariant: import('./shader-variants').ShaderVariant,
    previewLocale?: string | null,
    videoQuality?: import('./project-schema/authoring-video').PlayVideoQualityMode,
    profileId?: string | null,
  ): Promise<import('./editor-runtime-cache').EditorPreviewRuntimePreparationResult>;
  nativeProjectStageRuntimeVideo(
    projectSessionId: string,
    assetId: string,
    cinematic?: boolean,
  ): Promise<
    | { status: 'ready'; videoHandle: string }
    | {
        status: 'pending' | 'cancelled' | 'failed';
        message?: string;
        failureKind?: import('./background-processing').MediaFailureKind;
      }
  >;
  nativeProjectReleaseRuntime(projectSessionId: string, artifactHandle: string): Promise<boolean>;
  nativeProjectPrepareFocusedWorking(
    projectSessionId: string,
    expectedRevision: number,
    request: import('../main/services/native-authoring-worker-contract').NativeFocusedWorkingRequest,
    shaderVariant: import('./shader-variants').ShaderVariant,
  ): Promise<import('../main/services/native-focused-preview-preparation').PreparedFocusedWorking>;
  nativeProjectInspectModelAsset(
    projectSessionId: string,
    expectedRevision: number,
    assetId: string,
  ): Promise<import('./model-asset-inspection').ModelAssetInspection>;
  nativeProjectPlanModelStageImport(
    projectSessionId: string,
    expectedRevision: number,
    request: import('./model-asset-inspection').ModelStageImportRequest,
  ): Promise<import('./model-asset-inspection').ModelStageImportPlan>;
  nativeProjectExtractModelTexture(
    projectSessionId: string,
    expectedRevision: number,
    request: import('./model-asset-inspection').ModelTextureExtractionRequest,
  ): Promise<import('./asset-import').ImportedAssetMetadata>;
  nativeProjectDiscardModelTexture(
    projectSessionId: string,
    projectRelativePath: string,
  ): Promise<void>;
  nativeProjectTestReadiness(
    projectSessionId: string,
    expectedRevision: number,
    testId: string,
  ): Promise<import('./project-schema/test-run-readiness').TestRunReadiness>;
  nativeProjectRunTest(
    projectSessionId: string,
    expectedRevision: number,
    testId: string,
  ): Promise<import('./editor-tooling').PlaybackReportResponse>;
  onNativeProjectTestProgress(
    callback: (event: import('./editor-tooling').NativeTestProgress) => void,
  ): () => void;
  nativeProjectRunSuite(
    projectSessionId: string,
    expectedRevision: number,
  ): Promise<import('./editor-tooling').PlaybackReportResponse>;
  nativeProjectPrepareExport(
    projectSessionId: string,
    expectedRevision: number,
    mode: 'runtime' | 'platform',
    profileId?: string,
  ): Promise<import('./native-export-assessment').NativeExportAssessmentResult>;
  nativeProjectExportPackage(
    projectSessionId: string,
    expectedRevision: number,
    outputPath: string,
    allowLocalizationWarnings: boolean,
  ): Promise<PackageExportResponse>;
  validateProject(
    projectSessionId: string,
    project: unknown,
    authority: EditorValidationAuthority,
  ): Promise<ValidationResponse>;
  exportProjectToPlatform(
    projectSessionId: string,
    request: import('./project-schema/platform-export-contracts').NativeProjectPlatformExportRequest,
  ): Promise<import('./project-schema/platform-export-contracts').PlatformStageResult>;
  onPlatformExportProgress(
    callback: (
      event: import('./project-schema/platform-export-contracts').PlatformExportProgressEvent,
    ) => void,
  ): () => void;
  cancelPlatformExport(
    projectSessionId: string,
    operationId: string,
  ): Promise<{ cancelled: boolean }>;
  listPlayerTemplates(
    query?: import('./project-schema/platform-export-contracts').TemplateRegistryQuery,
  ): Promise<import('./project-schema/platform-export-contracts').InstalledTemplate[]>;
  inspectPlayerTemplate(
    templateId: string,
    buildId: string,
  ): Promise<import('./project-schema/platform-export-contracts').InstalledTemplate | null>;
  installPlayerTemplate(
    request: import('./project-schema/platform-export-contracts').TemplateInstallRequest,
  ): Promise<import('./project-schema/platform-export-contracts').TemplateInstallResult>;
  downloadPlayerTemplate(
    request: import('./project-schema/platform-export-contracts').TemplateDownloadRequest,
  ): Promise<import('./project-schema/platform-export-contracts').TemplateDownloadResult>;
  removePlayerTemplate(templateId: string, buildId: string): Promise<{ removed: boolean }>;
  resolvePlayerTemplate(
    request: import('./project-schema/platform-export-contracts').TemplateResolveRequest,
  ): Promise<import('./project-schema/platform-export-contracts').TemplateResolveResult>;
  loadUserExportConfig(): Promise<
    import('./project-schema/platform-export-contracts').UserExportConfig
  >;
  saveUserExportConfig(
    value: import('./project-schema/platform-export-contracts').UserExportConfig,
  ): Promise<import('./project-schema/platform-export-contracts').UserExportConfig>;
  loadUserPreferences(): Promise<import('./user-config').NovelTeaUserPreferences>;
  saveUserPreferences(
    value: import('./user-config').NovelTeaUserPreferences,
  ): Promise<import('./user-config').NovelTeaUserPreferences>;
  compileShaders(
    projectSessionId: string,
    shaderProject: unknown,
    options?: Pick<ShaderCompileOptions, 'forceRebuild' | 'shaderVariants' | 'sourceOverlays'>,
  ): Promise<ShaderCompileResponse>;
  videoPreparationStatus(
    projectSessionId: string,
    assetId: string,
    demand: boolean,
  ): Promise<import('./prepared-media-contracts').VideoPreparationStatus>;
  videoPreparationSnapshot(
    projectSessionId?: string | null,
  ): Promise<import('./background-processing').BackgroundProcessingSnapshot>;
  cancelVideoPreparation(
    projectSessionId: string,
    assetId: string,
  ): Promise<import('./prepared-media-contracts').VideoPreparationStatus>;
  resumeVideoPreparation(
    projectSessionId: string,
    assetId: string,
  ): Promise<import('./prepared-media-contracts').VideoPreparationStatus>;
  retryVideoPreparation(
    projectSessionId: string,
    assetId: string,
  ): Promise<import('./prepared-media-contracts').VideoPreparationStatus>;
  resumeCancelledVideoPreparations(
    projectSessionId: string,
    assetIds?: string[],
  ): Promise<{ resumed: number }>;
  setBackgroundProcessingPaused(
    paused: boolean,
  ): Promise<import('./background-processing').BackgroundProcessingPreferences>;
  prepareVideoForExport(
    projectSessionId: string,
    assetId: string,
    profileId?: string | null,
  ): Promise<import('./prepared-media-contracts').PrepareExportVideoResult>;
  inspectExportVideoCache(
    projectSessionId: string,
    assetId: string,
    profileIds?: Array<string | null>,
  ): Promise<import('./prepared-media-contracts').ExportVideoCacheInspectResult>;
  onVideoPreparationEvent(
    callback: (snapshot: import('./background-processing').BackgroundProcessingSnapshot) => void,
  ): () => void;
  probeVideoTimeline(
    projectSessionId: string,
    request: import('./prepared-media').VideoSourceTimingRequest,
  ): Promise<import('./prepared-media').VideoSourceTimingResult>;
  saveProjectContent(
    projectSessionId: string,
    request: import('./editor-tooling').ProjectContentSaveRequest,
    editorState: import('./project-schema/editor-project-state').EditorProjectState,
  ): Promise<import('./editor-tooling').ProjectContentSaveResponse>;
  saveProjectEditorMetadata(
    projectSessionId: string,
    editorState: import('./project-schema/editor-project-state').EditorProjectState,
    recoveryFileOwnershipHints?: Record<string, string[]>,
  ): Promise<SaveProjectEditorMetadataResponse>;
  saveProjectCopyAs(
    projectSessionId: string,
    project: unknown,
    workingProjectAssetPaths?: string[],
    scriptSourcePaths?: Record<string, string>,
  ): Promise<SaveProjectResponse>;
  importAssets(
    projectSessionId: string,
    options?: AssetImportOptions,
  ): Promise<AssetImportResponse>;
  reimportAsset(
    projectSessionId: string,
    projectRelativePath: string,
  ): Promise<AssetReimportResponse>;
  auditProjectAssets(
    projectSessionId: string,
    project: unknown,
  ): Promise<ProjectAssetAuditResponse>;
  importUntrackedProjectAssets(
    projectSessionId: string,
    projectRelativePaths: string[],
  ): Promise<ProjectAssetFileOperationResponse>;
  organizeUntrackedProjectAsset(
    projectSessionId: string,
    project: unknown,
    projectRelativePath: string,
    action: import('./project-asset-audit').ProjectAssetOrganizationAction,
  ): Promise<ProjectAssetFileOperationResponse>;
  listProjectAttachmentFiles(
    projectSessionId: string,
  ): Promise<import('./project-asset-attachments').ProjectAttachmentFilesResponse>;
  importProjectAttachmentFiles(
    request: import('./project-asset-attachments').ProjectAttachmentImportRequest,
  ): Promise<import('./project-asset-attachments').ProjectAttachmentImportResponse>;
  inspectProjectAttachmentFile(
    projectSessionId: string,
    path: string,
  ): Promise<import('./project-asset-attachments').ProjectAttachmentInspection>;
  openProjectAttachmentFile(
    projectSessionId: string,
    path: string,
    action: 'open' | 'reveal',
  ): Promise<void>;
  trashProjectAssetFiles(
    projectSessionId: string,
    projectRelativePaths: string[],
  ): Promise<ProjectAssetFileOperationResponse>;
  restoreProjectAssetFiles(
    projectSessionId: string,
    moves: ProjectAssetTrashMove[],
  ): Promise<ProjectAssetFileOperationResponse>;
  purgeProjectTrash(projectSessionId: string): Promise<ProjectAssetFileOperationResponse>;
  startProjectWorkspaceWatcher(
    projectSessionId: string,
  ): Promise<ProjectAssetFileOperationResponse>;
  stopProjectWorkspaceWatcher(projectSessionId: string): Promise<ProjectAssetFileOperationResponse>;
  onProjectWorkspaceChanged(callback: (event: ProjectWorkspaceWatchEvent) => void): () => void;
  resolveProjectOriginalAssetUrl(
    projectSessionId: string,
    assetId: string,
  ): Promise<ProjectOriginalAssetUrlResponse>;
  readProjectMaskRaster(
    projectSessionId: string,
    assetId: string,
  ): Promise<import('./project-original-asset').ProjectMaskRaster | null>;
  generateProjectAudioVisemes(
    projectSessionId: string,
    assetId: string,
    contentHash: string,
    workingSidecar: import('./project-schema/authoring-speech').SpeechSidecar | null,
  ): Promise<import('./project-schema/authoring-speech').SpeechSidecar | null>;
  inspectProjectAudioWaveform(
    projectSessionId: string,
    assetId: string,
  ): Promise<import('./audio-waveform').AudioWaveformInspection>;
  readProjectAudioWaveformBytes(
    projectSessionId: string,
    assetId: string,
    contentHash: string,
    sampleRate: number,
  ): Promise<Uint8Array | null>;
  inspectProjectAssetMetadata(
    projectSessionId: string,
    assetId: string,
  ): Promise<import('./asset-metadata-inspection').AssetMetadataInspectionResponse>;
  requestImageThumbnail(
    request: import('./image-thumbnails').ImageThumbnailRequest,
  ): Promise<import('./image-thumbnails').ImageThumbnailResult>;
  prewarmImageThumbnails(
    request: import('./image-thumbnails').ImageThumbnailPrewarmRequest,
  ): Promise<import('./image-thumbnails').ImageThumbnailPrewarmResult>;
  cancelImageThumbnailPrewarm(
    request: import('./image-thumbnails').CancelImageThumbnailPrewarmRequest,
  ): Promise<import('./image-thumbnails').CancelImageThumbnailPrewarmResult>;
  clearEditorCache(): Promise<import('./image-thumbnails').ClearEditorCacheResult>;
  onEditorCacheEpoch(
    callback: (event: import('./image-thumbnails').EditorCacheEpochEvent) => void,
  ): () => void;
  inspectVideoCache(): Promise<import('./video-cache-preferences').VideoCacheOperationResult>;
  clearVideoCache(): Promise<import('./video-cache-preferences').VideoCacheOperationResult>;
  listProjectSourceFiles(
    request: import('./project-source-files').ListProjectSourceFilesRequest,
  ): Promise<import('./project-source-files').ListProjectSourceFilesResponse>;
  projectSourceUsages(
    request: import('./project-source-files').ProjectSourceUsageRequest,
  ): Promise<import('./project-source-files').ProjectSourceUsageResponse>;
  mutateProjectSources(
    request: import('./project-source-files').ProjectSourceStructuralRequest,
  ): Promise<import('./project-source-files').ProjectSourceStructuralResponse>;
  writeProjectSource(
    request: import('./project-source-files').ProjectSourceWriteRequest,
  ): Promise<import('./project-source-files').ProjectSourceWriteResponse>;
  readProjectTextSources(
    request: import('./project-text-sources').ReadProjectTextSourcesRequest,
  ): Promise<import('./project-text-sources').ReadProjectTextSourcesResponse>;
  readEngineShaderSource(sourceIdentity: string): Promise<string | null>;
  loadComfyUiUserConfig(): Promise<ComfyUiSharedUserConfig>;
  saveComfyUiUserConfig(config: ComfyUiSharedUserConfig): Promise<ComfyUiSharedUserConfig>;
  checkComfyUiConnection(config: ComfyUiConfig): Promise<ComfyUiStatus>;
  getComfyUiQueue(config: ComfyUiConfig): Promise<ComfyUiQueueProgress>;
  listComfyUiWorkflowLibrary(
    projectSessionId: string | null,
    request?: Omit<ComfyUiWorkflowLibraryListRequest, 'projectFilePath'>,
  ): Promise<ComfyUiWorkflowLibraryListResponse>;
  copyComfyUiWorkflow(
    projectSessionId: string | null,
    request: Omit<ComfyUiWorkflowCopyRequest, 'projectFilePath'>,
  ): Promise<ComfyUiWorkflowCopyResponse>;
  deleteComfyUiWorkflow(
    projectSessionId: string | null,
    request: Omit<ComfyUiWorkflowDeleteRequest, 'projectFilePath'>,
  ): Promise<ComfyUiWorkflowDeleteResponse>;
  renameComfyUiWorkflow(
    projectSessionId: string | null,
    request: Omit<import('./comfyui-workflows').ComfyUiWorkflowRenameRequest, 'projectFilePath'>,
  ): Promise<import('./comfyui-workflows').ComfyUiWorkflowRenameResponse>;
  importComfyUiWorkflowToLibrary(
    request: ComfyUiImportWorkflowToLibraryRequest,
  ): Promise<ComfyUiImportWorkflowToLibraryResponse>;
  repairComfyUiWorkflowInLibrary(
    projectSessionId: string | null,
    request: Omit<ComfyUiRepairWorkflowInLibraryRequest, 'projectFilePath'>,
  ): Promise<ComfyUiRepairWorkflowInLibraryResponse>;
  revealComfyUiWorkflow(
    projectSessionId: string | null,
    workflowKey: ComfyUiWorkflowKey,
  ): Promise<boolean>;
  verifyComfyUiWorkflowLibrary(
    projectSessionId: string | null,
    request: Omit<ComfyUiVerifyWorkflowLibraryRequest, 'projectFilePath'>,
  ): Promise<ComfyUiVerifyWorkflowLibraryResponse>;
  analyzeComfyUiWorkflowImport(
    projectSessionId: string | null,
    request: Omit<ComfyUiAnalyzeWorkflowImportRequest, 'projectFilePath'>,
  ): Promise<ComfyUiAnalyzeWorkflowImportResponse>;
  generateComfyUiImage(
    projectSessionId: string,
    config: ComfyUiConfig,
    request: Omit<ComfyUiGenerateImageRequest, 'projectFilePath'>,
  ): Promise<ComfyUiImageJobResponse>;
  editComfyUiImage(
    projectSessionId: string,
    config: ComfyUiConfig,
    request: ComfyUiEditImageRequest,
  ): Promise<ComfyUiImageJobResponse>;
  cancelComfyUiJob(
    projectSessionId: string,
    config: ComfyUiConfig,
  ): Promise<ComfyUiCancelJobResponse>;
  onComfyUiProgress(callback: (progress: ComfyUiQueueProgress) => void): () => void;
}

type FunctionProperties<T> = {
  [Key in keyof T]: T[Key] extends (...args: infer Args) => infer Result
    ? (...args: Args) => Result
    : T[Key];
};

export type NovelTeaElectronApi = FunctionProperties<NovelTeaElectronApiContract>;
import type {
  AssetImportOptions,
  AssetImportResponse,
  AssetReimportResponse,
} from './asset-import';
import type {
  ComfyUiConfig,
  ComfyUiQueueProgress,
  ComfyUiSharedUserConfig,
  ComfyUiStatus,
} from './comfyui';
import type {
  ComfyUiCancelJobResponse,
  ComfyUiEditImageRequest,
  ComfyUiGenerateImageRequest,
  ComfyUiImageJobResponse,
} from './comfyui-generation';
import type {
  ComfyUiAnalyzeWorkflowImportRequest,
  ComfyUiAnalyzeWorkflowImportResponse,
  ComfyUiImportWorkflowToLibraryRequest,
  ComfyUiImportWorkflowToLibraryResponse,
  ComfyUiRepairWorkflowInLibraryRequest,
  ComfyUiRepairWorkflowInLibraryResponse,
  ComfyUiVerifyWorkflowLibraryRequest,
  ComfyUiVerifyWorkflowLibraryResponse,
  ComfyUiWorkflowCopyRequest,
  ComfyUiWorkflowCopyResponse,
  ComfyUiWorkflowDeleteRequest,
  ComfyUiWorkflowDeleteResponse,
  ComfyUiWorkflowKey,
  ComfyUiWorkflowLibraryListRequest,
  ComfyUiWorkflowLibraryListResponse,
} from './comfyui-workflows';
import type { EnginePreviewSession } from './preview-protocol';
import type { EditorHotkeyId, EditorHotkeyOverrides } from './editor-hotkeys';
import type {
  ProjectAssetAuditResponse,
  ProjectAssetFileOperationResponse,
  ProjectAssetTrashMove,
} from './project-asset-audit';
import type { ProjectWorkspaceWatchEvent } from './project-watch-events';
import type { ProjectOriginalAssetUrlResponse } from './project-original-asset';
import type {
  CreateProjectRequest,
  OpenProjectResponse,
  SaveProjectEditorMetadataResponse,
  PackageExportResponse,
  PackagePreviewResponse,
  SaveProjectResponse,
  ShaderCompileOptions,
  ShaderCompileResponse,
  ValidationResponse,
} from './editor-tooling';
