import {
  app,
  BrowserWindow,
  dialog,
  ipcMain,
  Menu,
  Notification,
  powerMonitor,
  protocol,
  screen,
  session,
  shell,
} from 'electron';
import fs from 'node:fs';
import path from 'node:path';
import {
  auditProjectAssetsArgumentsSchema,
  cancelImageThumbnailPrewarmArgumentsSchema,
  cancelPlatformExportArgumentsSchema,
  comfyUiAnalyzeWorkflowArgumentsSchema,
  comfyUiCancelJobArgumentsSchema,
  comfyUiConfigArgumentsSchema,
  comfyUiCopyWorkflowArgumentsSchema,
  comfyUiDeleteWorkflowArgumentsSchema,
  comfyUiEditImageArgumentsSchema,
  comfyUiGenerateImageArgumentsSchema,
  comfyUiImportWorkflowArgumentsSchema,
  comfyUiListWorkflowLibraryArgumentsSchema,
  comfyUiRenameWorkflowArgumentsSchema,
  comfyUiRepairWorkflowArgumentsSchema,
  comfyUiRevealWorkflowArgumentsSchema,
  comfyUiUserConfigArgumentsSchema,
  comfyUiVerifyWorkflowArgumentsSchema,
  compileShadersArgumentsSchema,
  completeProjectImportArgumentsSchema,
  createEditorDocumentPolicy,
  createGuardedIpcRegistrar,
  createProjectArgumentsSchema,
  downloadPlayerTemplateArgumentsSchema,
  exportProjectToPlatformArgumentsSchema,
  imageThumbnailArgumentsSchema,
  imageThumbnailPrewarmArgumentsSchema,
  importAssetsArgumentsSchema,
  importProjectAttachmentFilesArgumentsSchema,
  inspectPlayerTemplateArgumentsSchema,
  inspectProjectAttachmentFileArgumentsSchema,
  installEditorNavigationPolicy,
  installPlayerTemplateArgumentsSchema,
  listPlayerTemplatesArgumentsSchema,
  listProjectAttachmentFilesArgumentsSchema,
  listProjectSourceFilesArgumentsSchema,
  mutateProjectSourcesArgumentsSchema,
  nativeProjectExportPackageArgumentsSchema,
  nativeProjectPatchArgumentsSchema,
  nativeProjectPrepareExportArgumentsSchema,
  nativeProjectPrepareRuntimeArgumentsSchema,
  nativeProjectReleaseRuntimeArgumentsSchema,
  nativeProjectStageRuntimeVideoArgumentsSchema,
  nativeProjectPrepareFocusedWorkingArgumentsSchema,
  nativeProjectInspectModelAssetArgumentsSchema,
  nativeProjectPlanModelStageImportArgumentsSchema,
  nativeProjectExtractModelTextureArgumentsSchema,
  nativeProjectDiscardModelTextureArgumentsSchema,
  nativeProjectReconcileArgumentsSchema,
  nativeProjectWorkingSourceImportArgumentsSchema,
  nativeProjectRunSuiteArgumentsSchema,
  nativeProjectRunTestArgumentsSchema,
  nativeProjectSaveTextArgumentsSchema,
  nativeProjectStageTextArgumentsSchema,
  nativeProjectSaveUnitArgumentsSchema,
  nativeProjectUseDiskUnitArgumentsSchema,
  nativeProjectSemanticGraphArgumentsSchema,
  nativeProjectSpeechTextArgumentsSchema,
  nativeProjectFullValidateArgumentsSchema,
  noArgumentsSchema,
  openExternalArgumentsSchema,
  openProjectArgumentsSchema,
  observeRepairCandidateArgumentsSchema,
  readRepairCandidateArgumentsSchema,
  repairHarnessLaunchArgumentsSchema,
  saveRepairCandidateArgumentsSchema,
  closeRepairCandidateArgumentsSchema,
  openProjectAttachmentFileArgumentsSchema,
  organizeUntrackedProjectAssetArgumentsSchema,
  previewExportedPackageArgumentsSchema,
  previewSessionArgumentsSchema,
  builtinPreviewSessionArgumentsSchema,
  probeVideoTimelineArgumentsSchema,
  videoPreparationStatusArgumentsSchema,
  videoPreparationSnapshotArgumentsSchema,
  videoPreparationAssetActionArgumentsSchema,
  videoPreparationResumeCancelledArgumentsSchema,
  videoPreparationSetPausedArgumentsSchema,
  videoPrepareForExportArgumentsSchema,
  videoInspectExportCacheArgumentsSchema,
  projectAssetIdentityArgumentsSchema,
  projectAudioWaveformBytesArgumentsSchema,
  generateProjectAudioVisemesArgumentsSchema,
  projectAssetPathsArgumentsSchema,
  projectSessionArgumentsSchema,
  projectSourceUsagesArgumentsSchema,
  readEngineShaderSourceArgumentsSchema,
  readProjectTextSourcesArgumentsSchema,
  reimportAssetArgumentsSchema,
  removePlayerTemplateArgumentsSchema,
  resolvePlayerTemplateArgumentsSchema,
  restoreProjectAssetFilesArgumentsSchema,
  saveProjectCopyAsArgumentsSchema,
  saveProjectEditorMetadataArgumentsSchema,
  saveUserExportConfigArgumentsSchema,
  hotkeysSetRecordingArgumentsSchema,
  hotkeysSyncOverridesArgumentsSchema,
  saveUserPreferencesArgumentsSchema,
  selectDirectoryArgumentsSchema,
  selectPackageOutputPathArgumentsSchema,
  setNativeWindowFrameArgumentsSchema,
  showItemInFolderArgumentsSchema,
  terminalCloseArgumentsSchema,
  terminalNotificationArgumentsSchema,
  terminalRepairModelCatalogArgumentsSchema,
  terminalResizeArgumentsSchema,
  terminalSessionArgumentsSchema,
  terminalWriteArgumentsSchema,
  validateDirectoryArgumentsSchema,
} from './main/editor-ipc-trust-boundary';
import { EnginePreviewServer } from './main/engine-preview-server';
import {
  candidateManifestSyntaxDiagnostics,
  ProjectCandidateRepairService,
} from './main/services/project-candidate-repair-service';
import {
  createImageThumbnailProtocolHandler,
  IMAGE_THUMBNAIL_SCHEME,
} from './main/image-thumbnail-protocol';
import {
  PACKAGE_SMOKE_FLAG,
  PACKAGE_SMOKE_PREFIX,
  runPackageSmoke,
  THUMBNAIL_PROTOCOL_CHARACTERIZATION_SCHEME,
} from './main/package-smoke';
import {
  FIELD_BENCHMARK_FLAG,
  FIELD_BENCHMARK_PREFIX,
  runPackagedFieldBenchmark,
} from './main/field-latency-benchmark';
import { ActiveProjectSessionService } from './main/services/active-project-session-service';
import { importAssets, reimportAsset } from './main/services/asset-import-service';
import { AssetMetadataInspectionService } from './main/services/asset-metadata-inspection-service';
import {
  cancelComfyUiJob,
  checkComfyUiConnection,
  editComfyUiImage,
  generateComfyUiImage,
  getComfyUiQueue,
} from './main/services/comfyui-service';
import {
  loadComfyUiUserConfig,
  saveComfyUiUserConfig,
} from './main/services/comfyui-user-config-service';
import { analyzeComfyUiWorkflowImport } from './main/services/comfyui-workflow-import-service';
import {
  copyComfyUiWorkflow,
  deleteComfyUiWorkflow,
  importComfyUiWorkflowToLibrary,
  listComfyUiWorkflowLibrary,
  renameComfyUiWorkflow,
  repairComfyUiWorkflowInLibrary,
  revealComfyUiWorkflow,
  verifyComfyUiWorkflowLibrary,
} from './main/services/comfyui-workflow-library-service';
import {
  resolveEditorCacheRoot,
  resolveSystemCachePath,
} from './main/services/image-thumbnail-cache-paths';
import { ImageThumbnailService } from './main/services/image-thumbnail-service';
import { NativeAuthoringSessionBridge } from './main/services/native-authoring-session-bridge';
import { NativeAuthoringWorkingProject } from './main/services/native-authoring-working-project';
import { importNativeDesktopProject } from './main/services/native-desktop-project-import-service';
import {
  cancelSavedPlatformExport,
  exportSavedPlatform,
  exportSavedRuntimePackage,
  isSupersededExportAssessmentError,
} from './main/services/native-saved-export';
import { NativeEditorObserverWatchService } from './main/services/native-editor-observer-watch-service';
import { createNativeEditorProject } from './main/services/native-editor-project-create';
import { NativeEditorProjectHandoff } from './main/services/native-editor-project-handoff';
import { NativeEditorSessionController } from './main/services/native-editor-session-controller';
import { publishNativeRuntimePreview } from './main/services/native-runtime-preview-publication';
import { createNativeWorkingSourceExitGuard } from './main/services/native-working-source-exit-guard';
import { createNativeEditorQuitDrain } from './main/services/native-editor-quit-drain';
import { saveNativeProjectCopyAs } from './main/services/native-project-copy-service';
import { compileShaders } from './main/services/native-shader-compiler-service';
import {
  importProjectAttachmentFiles,
  inspectProjectAttachmentFile,
  listProjectAttachmentFiles,
  openProjectAttachmentFile,
} from './main/services/project-asset-attachment-service';
import {
  auditProjectAssets,
  importUntrackedProjectAssets,
  organizeUntrackedProjectAsset,
  purgeProjectTrash,
} from './main/services/project-asset-audit-service';
import { saveProjectEditorMetadata } from './main/services/project-editor-metadata-service';
import {
  createProjectOriginalAssetProtocolHandler,
  PROJECT_ORIGINAL_ASSET_SCHEME,
  projectPreparedVideoUrl,
  resolveProjectOriginalAssetUrl,
  readProjectMaskRaster,
} from './main/services/project-original-asset-service';
import { invokeNovelTeaNativeOperation } from './shared/noveltea-cli-subprocess';
import {
  inspectProjectAudioWaveform,
  generateProjectAudioVisemes,
  readProjectAudioWaveformBytes,
} from './main/services/project-audio-waveform-service';
import { readEngineShaderSource } from './main/services/project-source-planning-helpers';
import { normalizeBackgroundProcessingPreferences } from './shared/background-processing';
import { VideoImportQueue } from './main/services/video-import-queue';
import { resolveEffectiveVideoEncoding } from './shared/project-schema/authoring-video';
import { DEFAULT_VIDEO_CACHE_PREFERENCES } from './shared/video-cache-preferences';
import { videoPreviewFor } from './main/services/media-import-validation-service';
import { probeProjectVideoTimeline } from './main/services/project-video-preparation-service';
import { downloadPlayerTemplateForRelease } from './main/services/template-download-service';
import {
  configureTemplateRegistryRoot,
  inspectPlayerTemplate,
  installPlayerTemplate,
  listPlayerTemplates,
  removePlayerTemplate,
  resolvePlayerTemplate,
} from './main/services/template-registry-service';
import { TerminalNotificationService } from './main/services/terminal-notification-service';
import {
  installedRepairHarnessCommand,
  prepareRepairAgentKit,
  probeRepairHarnesses,
  resolveRepairExecutionEnvironment,
} from './main/services/repair-harness-service';
import { getRepairModelCatalog } from './main/services/repair-model-catalog-service';
import {
  createNodePtyAdapter,
  resolveDefaultTerminalShell,
  TerminalService,
} from './main/services/terminal-service';
import {
  clearPreparedMediaCache,
  inspectPreparedMediaCache,
  prunePreparedMediaCache,
  reclaimPreparedMediaCache,
} from './main/services/native-runtime-tool-service';
import {
  loadNovelTeaUserPreferences,
  saveNovelTeaUserPreferences,
} from './main/services/user-config-service';
import { normalizeVideoCachePreferences } from './shared/video-cache-preferences';
import {
  loadUserExportConfig,
  saveUserExportConfig,
} from './main/services/user-export-config-service';
import {
  DEFAULT_EDITOR_LANGUAGE,
  isSupportedEditorLanguage,
  resolveEditorLanguage,
  type EditorLanguage,
} from './renderer/i18n/language-types';
import { editorI18nResources } from './renderer/i18n/resources';
import {
  electronPlatformToHotkeyPlatform,
  normalizeEditorHotkeyOverrides,
  resolveElectronMainHotkeyAction,
  type EditorHotkeyOverrides,
} from './shared/editor-hotkeys';
import type { CreateProjectRequest } from './shared/editor-tooling';
import { IPC_CHANNELS } from './shared/ipc-channels';
import {
  resolveNovelTeaCliPath,
  setNovelTeaNativeOperationObserver,
} from './shared/noveltea-cli-subprocess';
import { NOVELTEA_VERSION } from './shared/product-version';
import {
  normalizeDesktopProjectImportArgument,
  type DesktopProjectImportRequest,
} from './shared/project-import-handoff';
import type {
  ListProjectSourceFilesRequest,
  ProjectSourceStructuralRequest,
  ProjectSourceUsageRequest,
} from './shared/project-source-files';
import type { ReadProjectTextSourcesRequest } from './shared/project-text-sources';
import { normalizeTerminalPreferences } from './shared/terminal-preferences';
import { candidateFormatRisk } from './shared/repair-format-risk';
import { configureSharpImageInspection } from './main/services/sharp-image-inspection-service';

configureSharpImageInspection();

const USER_DATA_DIRECTORY_NAME = 'noveltea-editor';

function configureApplicationPaths() {
  if (process.argv.includes(PACKAGE_SMOKE_FLAG)) {
    const scratchProfile = process.env.NOVELTEA_EDITOR_PACKAGE_SMOKE_PROFILE_ROOT;
    if (!scratchProfile || !path.isAbsolute(scratchProfile))
      throw new Error('Packaged smoke requires an isolated profile directory.');
    const isolatedData = path.join(scratchProfile, USER_DATA_DIRECTORY_NAME);
    fs.mkdirSync(isolatedData, { recursive: true });
    app.setPath('userData', isolatedData);
    return;
  }
  if (process.argv.includes(FIELD_BENCHMARK_FLAG)) {
    const scratchProfile = process.env.NOVELTEA_FIELD_BENCHMARK_PROFILE;
    if (!scratchProfile || !path.isAbsolute(scratchProfile))
      throw new Error('Packaged benchmark requires an isolated profile directory.');
    const isolatedData = path.join(scratchProfile, USER_DATA_DIRECTORY_NAME);
    fs.mkdirSync(isolatedData, { recursive: true });
    app.setPath('userData', isolatedData);
    return;
  }
  const appDataRoot = app.getPath('appData');
  const userDataPath = path.join(appDataRoot, USER_DATA_DIRECTORY_NAME);
  app.setPath('userData', userDataPath);
}

configureApplicationPaths();

if (!app.requestSingleInstanceLock()) app.quit();

protocol.registerSchemesAsPrivileged([
  {
    scheme: 'noveltea-editor',
    privileges: {
      standard: true,
      secure: true,
      supportFetchAPI: true,
      corsEnabled: true,
    },
  },
  {
    scheme: IMAGE_THUMBNAIL_SCHEME,
    privileges: {
      standard: true,
      secure: true,
      supportFetchAPI: true,
      corsEnabled: true,
    },
  },
  {
    scheme: PROJECT_ORIGINAL_ASSET_SCHEME,
    privileges: {
      standard: true,
      secure: true,
      supportFetchAPI: true,
      stream: true,
      corsEnabled: true,
    },
  },
  ...(process.argv.includes(PACKAGE_SMOKE_FLAG)
    ? [
        {
          scheme: THUMBNAIL_PROTOCOL_CHARACTERIZATION_SCHEME,
          privileges: {
            standard: true,
            secure: true,
            supportFetchAPI: true,
            corsEnabled: true,
          },
        },
      ]
    : []),
]);

// WSL2 and some remote/Linux GPU stacks blocklist WebGL in Electron even when
// the browser can render the same page. The engine preview is a local dev-only
// iframe, so allow Chromium to use SwiftShader or an unblocked GL path.
// Explicit preview Play and Stage Audition Audio buttons live in the parent
// editor chrome rather than inside the preview iframe, so allow WebAudio to
// start without requiring an extra click inside the iframe canvas.
app.commandLine.appendSwitch('ignore-gpu-blocklist');
app.commandLine.appendSwitch('enable-unsafe-swiftshader');
app.commandLine.appendSwitch('autoplay-policy', 'no-user-gesture-required');

let mainWindow: BrowserWindow | null = null;

function emitToolingActivity(record: import('./shared/tooling-activity').ToolingActivityRecord) {
  if (!mainWindow || mainWindow.isDestroyed() || mainWindow.webContents.isDestroyed()) return;
  mainWindow.webContents.send(IPC_CHANNELS.TOOLING_ACTIVITY_EVENT, record);
}

setNovelTeaNativeOperationObserver(emitToolingActivity);
const pendingProjectImports: DesktopProjectImportRequest[] = [];

function queueProjectImportArgument(argument: string, workingDirectory = process.cwd()): boolean {
  const request = normalizeDesktopProjectImportArgument(argument, workingDirectory);
  if (!request) return false;
  pendingProjectImports.push(request);
  if (mainWindow && !mainWindow.isDestroyed()) {
    if (mainWindow.isMinimized()) mainWindow.restore();
    mainWindow.show();
    mainWindow.focus();
    mainWindow.webContents.send(IPC_CHANNELS.PROJECT_IMPORT_REQUESTED_EVENT);
  }
  return true;
}

for (const argument of process.argv.slice(1)) queueProjectImportArgument(argument);

app.on('open-file', (event, filePath) => {
  if (queueProjectImportArgument(filePath)) event.preventDefault();
});
app.on('open-url', (event, url) => {
  if (queueProjectImportArgument(url)) event.preventDefault();
});
app.on('second-instance', (_event, commandLine, workingDirectory) => {
  for (const argument of commandLine.slice(1))
    queueProjectImportArgument(argument, workingDirectory);
  if (mainWindow && !mainWindow.isDestroyed()) {
    if (mainWindow.isMinimized()) mainWindow.restore();
    mainWindow.show();
    mainWindow.focus();
  }
});

const enginePreviewServer = new EnginePreviewServer();
enginePreviewServer.setPreparedMediaLeaseReleaseHandler((projectRoot, remainingKeys) => {
  void loadNovelTeaUserPreferences()
    .then((preferences) => {
      const budgetBytes = normalizeVideoCachePreferences(preferences.videoCache).maxBytes;
      return reclaimPreparedMediaCache({
        projectRoot,
        budgetBytes,
        protectedKeys: remainingKeys,
      });
    })
    .catch(() => undefined);
});
const packageSmokeCacheRoot = process.argv.includes(PACKAGE_SMOKE_FLAG)
  ? process.env.NOVELTEA_EDITOR_PACKAGE_SMOKE_CACHE_ROOT?.trim()
  : undefined;
const activeProjectSessions = new ActiveProjectSessionService();
const projectCandidateRepairs = new ProjectCandidateRepairService(undefined, (status) => {
  if (mainWindow && !mainWindow.isDestroyed() && !mainWindow.webContents.isDestroyed())
    mainWindow.webContents.send(IPC_CHANNELS.REPAIR_CANDIDATE_STATUS_EVENT, status);
});
// Native Project authority is unconditional in the production editor. Each
// admitted Project owns one main-process worker; the CLI owns a separate
// native session and cannot substitute for the editor's working revision.
const nativeEditorObservers = new WeakMap<
  NativeEditorSessionController,
  NativeEditorObserverWatchService
>();
// Synthetic latency is confined to an explicitly opted-in packaged benchmark.
let fieldBenchmarkAcknowledgmentDelayMs = 0;
let fieldBenchmarkNativePatchCalls = 0;
let fieldBenchmarkGraphCalls = 0;
let fieldBenchmarkRejectNextPatch = false;
function createNativeEditorController(): NativeEditorSessionController {
  const addonPath =
    process.env.NOVELTEA_AUTHORING_NODE_ADDON?.trim() ||
    path.join(process.resourcesPath, 'authoring', 'noveltea-authoring-node.node');
  const bridge = new NativeAuthoringSessionBridge(activeProjectSessions, { addonPath });
  activeProjectSessions.setNativeSourceRevisionFor(
    (bytes) => bridge.sourceRevision(bytes) as `xxh3-128:${string}`,
  );
  const controller = new NativeEditorSessionController(
    activeProjectSessions,
    bridge,
    new NativeAuthoringWorkingProject(bridge),
    undefined,
    {
      reconcileThroughRenderer: true,
      publishTestProgress: (event) => {
        if (mainWindow && !mainWindow.isDestroyed() && !mainWindow.webContents.isDestroyed())
          mainWindow.webContents.send(IPC_CHANNELS.NATIVE_PROJECT_TEST_PROGRESS, event);
      },
    },
  );
  nativeEditorObservers.set(
    controller,
    new NativeEditorObserverWatchService(
      bridge,
      activeProjectSessions,
      (event) => {
        if (mainWindow && !mainWindow.isDestroyed() && !mainWindow.webContents.isDestroyed())
          mainWindow.webContents.send(IPC_CHANNELS.PROJECT_WORKSPACE_WATCH_EVENT, event);
      },
      (sessionId) => activeProjectSessions.requireActiveProjectRoot(sessionId),
    ),
  );
  return controller;
}
const nativeEditorHandoff = new NativeEditorProjectHandoff(
  activeProjectSessions,
  createNativeEditorController,
);
let nativeEditorShutdownDrain: Promise<void> = Promise.resolve();
async function closeNativeEditorHandoff(): Promise<void> {
  const controller = nativeEditorHandoff?.current();
  if (controller) nativeEditorObservers.get(controller)?.close();
  const closing = nativeEditorHandoff?.close();
  enginePreviewServer.setProjectFilePath(null);
  const drain = Promise.all([nativeEditorShutdownDrain, closing]).then(() => undefined);
  nativeEditorShutdownDrain = drain.catch(() => undefined);
  await drain;
}
const workingSourceExit = createNativeWorkingSourceExitGuard(
  async () => {
    const controller = nativeEditorHandoff.current();
    // Failed-open repair candidates have no admitted Project to publish.
    if (controller && controller === nativeEditorAdmission) await controller.flushWorkingSources();
  },
  async (error) => {
    const choice = await dialog.showMessageBox({
      type: 'warning',
      buttons: ['Keep editor open', 'Close without updated working files'],
      defaultId: 0,
      cancelId: 0,
      message: 'Unsaved working files could not be updated',
      detail:
        `${error instanceof Error ? error.message : String(error)}\n\n` +
        'The acknowledged native recovery checkpoint is still preserved. Closing now may leave agent-editable working files out of date.',
    });
    return choice.response === 1;
  },
);
const videoQueue = new VideoImportQueue(undefined, (session) =>
  activeProjectSessions.isCurrent(session),
);
videoQueue.subscribe((snapshot) => {
  for (const window of BrowserWindow.getAllWindows()) {
    if (!window.isDestroyed() && !window.webContents.isDestroyed()) {
      window.webContents.send(IPC_CHANNELS.VIDEO_PREPARATION_EVENT, snapshot);
    }
  }
});
let workingHeight: number | undefined;
function videoAssetRevision(asset: {
  contentHash?: string;
  sourceRevision?: string;
}): string | null {
  return asset.contentHash ?? asset.sourceRevision ?? null;
}
function videoJob(session: string, assetId: string) {
  const { root, asset, referenceResolution, videoSettings } =
    activeProjectSessions.requireActiveAsset(session, assetId);
  const revision = videoAssetRevision(asset);
  if (asset.kind !== 'video' || !revision) return null;
  const effective = resolveEffectiveVideoEncoding({
    projectSettings: videoSettings,
    assetEncoding: asset.videoEncoding,
    referenceResolution,
    workingHeight: workingHeight ?? DEFAULT_VIDEO_CACHE_PREFERENCES.workingHeight,
  });
  return {
    session,
    projectRoot: root,
    sourcePath: asset.sourcePath,
    revision,
    assetId,
    clipLabel: path.basename(asset.sourcePath),
    maxWidth: effective.workingBounds.width,
    maxHeight: effective.workingBounds.height,
  };
}

function videoSettingsPatchTargets(patches: readonly { path: string }[]): {
  allVideos: boolean;
  assetIds: Set<string>;
} {
  let allVideos = false;
  const assetIds = new Set<string>();
  for (const patch of patches) {
    if (
      patch.path === '/settings' ||
      patch.path === '/settings/video' ||
      patch.path.startsWith('/settings/video/') ||
      patch.path === '/settings/display' ||
      patch.path === '/settings/display/referenceResolution' ||
      patch.path.startsWith('/settings/display/referenceResolution/')
    ) {
      allVideos = true;
      continue;
    }
    const match = /^\/assets\/([^/]+)\/data(?:\/videoEncoding(?:\/.*)?|$)/u.exec(patch.path);
    if (match?.[1]) {
      assetIds.add(match[1].replaceAll('~1', '/').replaceAll('~0', '~'));
    }
  }
  return { allVideos, assetIds };
}

async function refreshNativeCandidateCapabilities(projectSessionId: string): Promise<void> {
  const controller = nativeEditorHandoff.current();
  if (!controller?.isAdmitted(projectSessionId))
    throw new Error('Native Asset and source inventory requires the admitted Project.');
  const { project: current, sourceRevisions } =
    await controller.currentWorkingProjectWithRevisions(projectSessionId);
  if (!controller.isAdmitted(projectSessionId))
    throw new Error('Native Project changed during source authority refresh.');
  await activeProjectSessions.acceptNativeProject(projectSessionId, current, sourceRevisions);
}
let nativeEditorAdmission: NativeEditorSessionController | null = null;
const terminalService = new TerminalService({
  pty: createNodePtyAdapter(),
  resolveProjectRoot: () => activeProjectSessions.currentProjectRoot(),
  resolveProjectOrigin: () => activeProjectSessions.currentProjectIdentity(),
  resolveFallbackCwd: resolveConfiguredTerminalFallbackCwd,
  resolveDefaultProjectDirectory: resolveEffectiveDefaultProjectDirectory,
  resolveShell: resolveDefaultTerminalShell,
  resolveCliExecutable: resolveNovelTeaCliPath,
  emit: (event) => {
    if (mainWindow && !mainWindow.isDestroyed() && !mainWindow.webContents.isDestroyed()) {
      mainWindow.webContents.send(IPC_CHANNELS.TERMINAL_EVENT, event);
    }
  },
});
const terminalNotificationService = new TerminalNotificationService({
  isSupported: () => Notification.isSupported(),
  isWindowFocused: () => mainWindow?.isFocused() ?? true,
  resolveSessionLabel: (sessionId) => terminalService.sessionLabel(sessionId),
  resolveContent: resolveTerminalNotificationContent,
  createNotification: (options) => {
    const notification = new Notification(options);
    return {
      show: () => notification.show(),
      onClick: (callback) => notification.on('click', callback),
      onClose: (callback) => notification.on('close', callback),
    };
  },
  restoreWindow: () => {
    if (mainWindow?.isMinimized()) mainWindow.restore();
  },
  showWindow: () => mainWindow?.show(),
  focusWindow: () => mainWindow?.focus(),
  emitClick: (event) => {
    if (mainWindow && !mainWindow.isDestroyed() && !mainWindow.webContents.isDestroyed()) {
      mainWindow.webContents.send(IPC_CHANNELS.TERMINAL_NOTIFICATION_CLICK, event);
    }
  },
});
const assetMetadataInspectionService = new AssetMetadataInspectionService(activeProjectSessions);
const imageThumbnailService = new ImageThumbnailService(
  packageSmokeCacheRoot
    ? path.resolve(packageSmokeCacheRoot)
    : resolveEditorCacheRoot(resolveSystemCachePath(app.getPath('home'))),
  {
    resolveProjectAsset: (source) => {
      const { root, asset } = activeProjectSessions.requireActiveAsset(
        source.projectSessionId,
        source.assetId,
      );
      return {
        root,
        kind: asset.kind,
        sourcePath: asset.sourcePath,
        contentHash: asset.contentHash,
      };
    },
  },
);
imageThumbnailService.cache.onEpochChanged((cacheEpoch) => {
  for (const window of BrowserWindow.getAllWindows()) {
    if (!window.isDestroyed()) {
      window.webContents.send(IPC_CHANNELS.EDITOR_CACHE_EPOCH_EVENT, { cacheEpoch });
    }
  }
});

const DEV_SERVER_URL = process.env.NOVELTEA_EDITOR_DEV_SERVER_URL?.trim() || undefined;
const isDev = !!DEV_SERVER_URL;
const editorDocumentPolicy = createEditorDocumentPolicy(DEV_SERVER_URL);
const EDITOR_SCHEME = 'noveltea-editor';
const ZOOM_STEP = 0.1;
const MIN_ZOOM_FACTOR = 0.5;
const MAX_ZOOM_FACTOR = 2;
let currentNativeWindowFrame = process.platform === 'linux';
let currentFramelessWindow = !currentNativeWindowFrame;
let appWindowExitConfirmed = false;
let operatingSystemShutdown = false;

const EDITOR_MIME_TYPES: Record<string, string> = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.jpg': 'image/jpeg',
  '.jpeg': 'image/jpeg',
  '.gif': 'image/gif',
  '.woff': 'font/woff',
  '.woff2': 'font/woff2',
  '.ttf': 'font/ttf',
};

function registerPackagedEditorProtocol() {
  const rendererRoot = path.resolve(__dirname, '../renderer');
  protocol.handle(EDITOR_SCHEME, async (request) => {
    const url = new URL(request.url);
    const relative = decodeURIComponent(url.pathname).replace(/^\/+/, '') || 'index.html';
    const filePath = path.resolve(rendererRoot, relative);
    if (filePath !== rendererRoot && !filePath.startsWith(`${rendererRoot}${path.sep}`)) {
      return new Response('Forbidden', { status: 403 });
    }
    try {
      const body = await fs.promises.readFile(filePath);
      return new Response(body, {
        headers: {
          'Content-Type':
            EDITOR_MIME_TYPES[path.extname(filePath).toLowerCase()] ?? 'application/octet-stream',
          'Cross-Origin-Opener-Policy': 'same-origin',
          'Cross-Origin-Embedder-Policy': 'require-corp',
          'Cache-Control': 'no-store',
        },
      });
    } catch {
      return new Response('Not found', { status: 404 });
    }
  });
}

function resolvePreloadPath() {
  return path.resolve(__dirname, '../preload/preload.cjs');
}

function installLocalDocumentIsolationHeaders() {
  // Keep local top-level and iframe documents isolated even if a development
  // proxy or intermediary strips Vite's configured COOP/COEP headers.
  session.defaultSession.webRequest.onHeadersReceived(
    { urls: ['http://127.0.0.1:*/*', 'http://localhost:*/*'] },
    (details, callback) => {
      if (details.resourceType !== 'mainFrame' && details.resourceType !== 'subFrame') {
        callback({ responseHeaders: details.responseHeaders });
        return;
      }

      const responseHeaders = { ...details.responseHeaders };
      responseHeaders['Cross-Origin-Opener-Policy'] = ['same-origin'];
      responseHeaders['Cross-Origin-Embedder-Policy'] = ['require-corp'];
      callback({ responseHeaders });
    },
  );
}

interface EditorWindowSettings {
  nativeWindowFrame?: boolean;
  bounds?: { x: number; y: number; width: number; height: number };
  maximized?: boolean;
}

function rememberPreviewProjectRoot<
  Result extends { projectFilePath?: string; success?: boolean; ok?: boolean } | null | undefined,
>(result: Result): Result {
  if (result && result.success !== false && result.ok !== false && result.projectFilePath) {
    const root = activeProjectSessions.currentProjectRoot();
    const sessionId = activeProjectSessions.currentSessionId();
    enginePreviewServer.setProjectFilePath(
      root ? path.join(root, 'project.yaml') : null,
      sessionId,
    );
    if (root && sessionId) {
      void videoQueue
        .restoreProjectState(sessionId, root, (sourcePath) => {
          const match = activeProjectSessions.findActiveVideoAssetBySourcePath(
            sessionId,
            sourcePath,
          );
          if (!match) return null;
          return {
            revision: match.revision,
            assetId: match.assetId,
            clipLabel: path.basename(sourcePath),
          };
        })
        .catch(() => undefined);
    }
  }
  return result;
}

function getEditorWindowSettingsPath() {
  return path.join(app.getPath('userData'), 'editor-window-settings.json');
}

function defaultNativeWindowFrame() {
  return process.platform === 'linux';
}

function readEditorWindowSettings(): EditorWindowSettings {
  const settingsPath = getEditorWindowSettingsPath();
  try {
    return JSON.parse(fs.readFileSync(settingsPath, 'utf8')) as EditorWindowSettings;
  } catch {
    return {};
  }
}

function writeEditorWindowSettings(settings: EditorWindowSettings) {
  const settingsPath = getEditorWindowSettingsPath();
  fs.mkdirSync(path.dirname(settingsPath), { recursive: true });
  fs.writeFileSync(settingsPath, `${JSON.stringify(settings, null, 2)}\n`, 'utf8');
}

function readNativeWindowFrameSetting() {
  const parsed = readEditorWindowSettings();
  return typeof parsed.nativeWindowFrame === 'boolean'
    ? parsed.nativeWindowFrame
    : defaultNativeWindowFrame();
}

function writeNativeWindowFrameSetting(nativeWindowFrame: boolean) {
  writeEditorWindowSettings({ ...readEditorWindowSettings(), nativeWindowFrame });
}

function validSavedBounds(bounds: EditorWindowSettings['bounds']) {
  if (!bounds) return null;
  if (
    !Number.isFinite(bounds.x) ||
    !Number.isFinite(bounds.y) ||
    !Number.isFinite(bounds.width) ||
    !Number.isFinite(bounds.height)
  )
    return null;
  if (bounds.width < 1000 || bounds.height < 650) return null;
  const nearestDisplay = screen.getDisplayMatching(bounds);
  const area = nearestDisplay.workArea;
  const visibleX = bounds.x + bounds.width > area.x && bounds.x < area.x + area.width;
  const visibleY = bounds.y + bounds.height > area.y && bounds.y < area.y + area.height;
  return visibleX && visibleY ? bounds : null;
}

function saveEditorWindowBounds(window: BrowserWindow) {
  const settings = readEditorWindowSettings();
  const maximized = window.isMaximized();
  const bounds = maximized ? settings.bounds : window.getBounds();
  writeEditorWindowSettings({ ...settings, bounds, maximized });
}

function getAppInfoPayload() {
  return {
    version: NOVELTEA_VERSION,
    electronVersion: process.versions.electron,
    platform: process.platform,
    arch: process.arch,
    packaged: app.isPackaged,
    frameless: currentFramelessWindow,
    nativeFrame: currentNativeWindowFrame,
    preferredSystemLanguages: app.getPreferredSystemLanguages(),
    systemLocale: app.getSystemLocale(),
  };
}

function getDefaultProjectDirectory() {
  return path.join(app.getPath('documents'), 'NovelTea');
}

async function resolveEffectiveDefaultProjectDirectory(): Promise<string> {
  try {
    const preferences = await loadNovelTeaUserPreferences();
    const configured = preferences.defaultProjectDirectory;
    if (typeof configured === 'string' && configured.trim() !== '') return path.resolve(configured);
  } catch {
    // Invalid/unavailable user configuration falls back to the built-in Documents/NovelTea default.
  }
  return getDefaultProjectDirectory();
}

async function resolveTerminalNotificationContent(
  label: string,
  kind: 'command-completed' | 'bell',
): Promise<{ title: string; body: string }> {
  let preference: EditorLanguage = 'system';
  try {
    const configured = (await loadNovelTeaUserPreferences()).language;
    if (
      configured === 'system' ||
      (typeof configured === 'string' && isSupportedEditorLanguage(configured))
    ) {
      preference = configured;
    }
  } catch {
    preference = 'system';
  }
  const language = resolveEditorLanguage(preference, app.getPreferredSystemLanguages());
  const terminalMessages =
    editorI18nResources[language]?.workspace.terminal ??
    editorI18nResources[DEFAULT_EDITOR_LANGUAGE].workspace.terminal;
  const template =
    kind === 'command-completed'
      ? terminalMessages.notificationCommandCompleted
      : terminalMessages.notificationNeedsAttention;
  return { title: 'NovelTea', body: template.replace('{{label}}', label) };
}

async function resolveConfiguredTerminalFallbackCwd(): Promise<string | null> {
  try {
    const preferences = await loadNovelTeaUserPreferences();
    const candidate = normalizeTerminalPreferences(preferences.terminal).fallbackCwd;
    if (!candidate || candidate.trim() === '') return null;
    const real = await fs.promises.realpath(path.resolve(candidate));
    return (await fs.promises.stat(real)).isDirectory() ? real : null;
  } catch {
    return null;
  }
}

function clampZoomFactor(value: number) {
  return Math.min(MAX_ZOOM_FACTOR, Math.max(MIN_ZOOM_FACTOR, value));
}

function setWindowZoom(window: BrowserWindow, zoomFactor: number) {
  const nextZoomFactor = clampZoomFactor(zoomFactor);
  window.webContents.setZoomFactor(nextZoomFactor);
  return nextZoomFactor;
}

let mainHotkeyOverrides: EditorHotkeyOverrides = {};
let mainHotkeyRecording = false;

function installWindowShortcuts(window: BrowserWindow) {
  const hotkeyPlatform = electronPlatformToHotkeyPlatform(process.platform);
  window.on('blur', () => {
    mainHotkeyRecording = false;
  });
  window.on('closed', () => {
    mainHotkeyRecording = false;
  });

  window.webContents.on('before-input-event', (event, input) => {
    const focusedFrame = window.webContents.focusedFrame;
    const childFrame = Boolean(focusedFrame && focusedFrame !== window.webContents.mainFrame);
    const frameMode =
      childFrame && focusedFrame
        ? enginePreviewServer.shortcutFrameMode(focusedFrame.url)
        : 'unrelated';
    const action = resolveElectronMainHotkeyAction({
      input,
      childFrame,
      frameMode,
      overrides: mainHotkeyOverrides,
      recording: mainHotkeyRecording,
      platform: hotkeyPlatform,
    });
    if (!action) return;

    event.preventDefault();
    if (!action.execute) return;

    if (action.kind === 'window') {
      const zoomFactor = window.webContents.getZoomFactor();
      switch (action.id) {
        case 'window.toggleFullscreen':
          window.setFullScreen(!window.isFullScreen());
          break;
        case 'window.toggleDevTools':
          window.webContents.toggleDevTools();
          break;
        case 'window.zoomIn':
          setWindowZoom(window, zoomFactor + ZOOM_STEP);
          break;
        case 'window.zoomOut':
          setWindowZoom(window, zoomFactor - ZOOM_STEP);
          break;
        case 'window.resetZoom':
          setWindowZoom(window, 1);
          break;
      }
      return;
    }

    window.webContents.send(IPC_CHANNELS.EDITOR_SHORTCUT, action.id);
  });
}

function installApplicationMenu() {
  // NovelTea uses the renderer-owned app menu/chrome. Do not expose a native
  // Electron application menu on any platform.
  Menu.setApplicationMenu(null);
}

function createWindow(): BrowserWindow {
  // macOS may keep the app alive after its last window closes; a new window
  // must establish a fresh publication barrier for its next close.
  workingSourceExit.reset();
  appWindowExitConfirmed = false;
  operatingSystemShutdown = false;
  const windowSettings = readEditorWindowSettings();
  const savedBounds = validSavedBounds(windowSettings.bounds);
  currentNativeWindowFrame = readNativeWindowFrameSetting();
  currentFramelessWindow = !currentNativeWindowFrame;

  mainWindow = new BrowserWindow({
    width: savedBounds?.width ?? 1280,
    height: savedBounds?.height ?? 800,
    x: savedBounds?.x,
    y: savedBounds?.y,
    minWidth: 1000,
    minHeight: 650,
    frame: currentNativeWindowFrame,
    backgroundColor: '#09090b',
    ...(currentFramelessWindow && process.platform === 'darwin'
      ? { titleBarStyle: 'hidden' as const }
      : {}),
    webPreferences: {
      preload: resolvePreloadPath(),
      contextIsolation: true,
      nodeIntegration: false,
      sandbox: true,
    },
  });

  if (windowSettings.maximized) mainWindow.maximize();

  let boundsSaveTimer: NodeJS.Timeout | null = null;
  const scheduleBoundsSave = () => {
    if (!mainWindow || mainWindow.isDestroyed()) return;
    if (boundsSaveTimer) clearTimeout(boundsSaveTimer);
    boundsSaveTimer = setTimeout(() => {
      if (mainWindow && !mainWindow.isDestroyed()) saveEditorWindowBounds(mainWindow);
    }, 400);
  };
  mainWindow.on('resize', scheduleBoundsSave);
  mainWindow.on('move', scheduleBoundsSave);
  mainWindow.on('maximize', scheduleBoundsSave);
  mainWindow.on('unmaximize', scheduleBoundsSave);
  mainWindow.on('close', (event) => {
    if (!workingSourceExit.ready) {
      event.preventDefault();
      const windowToClose = mainWindow;
      workingSourceExit.request(() => {
        if (windowToClose && !windowToClose.isDestroyed()) windowToClose.close();
      });
      return;
    }
    if (boundsSaveTimer) clearTimeout(boundsSaveTimer);
    saveEditorWindowBounds(mainWindow!);
  });
  const sessionOwner = mainWindow;
  mainWindow.on('closed', () => {
    terminalService.dispose();
    void projectCandidateRepairs.revokeAll().catch(() => undefined);
    void closeNativeEditorHandoff().catch((error) => {
      console.error('Failed to drain native Project shutdown:', error);
    });
    activeProjectSessions.dispose();
    if (mainWindow === sessionOwner) mainWindow = null;
  });

  const navigationOwner = mainWindow;
  installEditorNavigationPolicy(
    {
      onWillNavigate: (listener) => {
        navigationOwner.webContents.on('will-navigate', listener);
      },
      onWillRedirect: (listener) => {
        navigationOwner.webContents.on('will-redirect', listener);
      },
      setWindowOpenHandler: (handler) => {
        navigationOwner.webContents.setWindowOpenHandler(handler);
      },
    },
    editorDocumentPolicy,
  );
  mainWindow.on('query-session-end', () => {
    operatingSystemShutdown = true;
    terminalService.dispose();
  });
  mainWindow.on('close', (event) => {
    if (
      operatingSystemShutdown ||
      appWindowExitConfirmed ||
      mainWindow?.webContents.isDestroyed()
    ) {
      return;
    }
    const terminalRiskCount = terminalService.shutdownRiskCount();
    event.preventDefault();
    mainWindow?.webContents.send(IPC_CHANNELS.APP_WINDOW_BEFORE_CLOSE, { terminalRiskCount });
    if (terminalRiskCount === 0) {
      setTimeout(() => {
        if (!appWindowExitConfirmed && mainWindow && !mainWindow.isDestroyed()) {
          appWindowExitConfirmed = true;
          mainWindow.close();
        }
      }, 5000);
    }
  });
  installWindowShortcuts(mainWindow);
  if (!app.isPackaged && process.env.NOVELTEA_STAGE_DRAG_TRACE === '1') {
    // Compare physical input before page dispatch with the widget trace. Keep
    // only counts for a held mouse sequence; do not log general mouse motion.
    let mouseSequence: { button: string; startedAt: number; moves: number } | null = null;
    mainWindow.webContents.on('before-mouse-event', (_event, mouse) => {
      if (mouse.type === 'mouseDown' && mouse.button) {
        mouseSequence = { button: mouse.button, startedAt: Date.now(), moves: 0 };
      } else if (mouseSequence && mouse.type === 'mouseMove') {
        mouseSequence.moves++;
      } else if (
        mouseSequence &&
        mouse.type === 'mouseUp' &&
        mouse.button === mouseSequence.button
      ) {
        console.info(
          '[electron-mouse-trace] ' +
            JSON.stringify({
              button: mouseSequence.button,
              elapsedMs: Date.now() - mouseSequence.startedAt,
              moves: mouseSequence.moves,
            }),
        );
        mouseSequence = null;
      }
    });
    mainWindow.on('blur', () => {
      mouseSequence = null;
    });
    mainWindow.webContents.on('console-message', (details) => {
      if (
        details.message.startsWith('[stage-drag-trace] ') &&
        details.frame &&
        enginePreviewServer.shortcutFrameMode(details.frame.url) !== 'unrelated'
      ) {
        console.info(details.message);
      }
    });
  }

  if (isDev) {
    void mainWindow.loadURL(DEV_SERVER_URL!);
  } else {
    void mainWindow.loadURL(`${EDITOR_SCHEME}://app/index.html`);
  }

  return mainWindow;
}

void app.whenReady().then(async () => {
  if (process.platform !== 'win32') {
    powerMonitor.on('shutdown', () => {
      operatingSystemShutdown = true;
      terminalService.dispose();
    });
  }
  await imageThumbnailService.removeObsoleteCacheVersions();
  protocol.handle(
    IMAGE_THUMBNAIL_SCHEME,
    createImageThumbnailProtocolHandler(imageThumbnailService.imageCacheRoot),
  );
  protocol.handle(
    PROJECT_ORIGINAL_ASSET_SCHEME,
    createProjectOriginalAssetProtocolHandler(activeProjectSessions),
  );
  if (isDev) installLocalDocumentIsolationHeaders();
  if (!isDev) registerPackagedEditorProtocol();
  configureTemplateRegistryRoot(
    process.env.NOVELTEA_TEMPLATE_REGISTRY_ROOT ??
      path.join(app.getPath('home'), '.noveltea', 'templates'),
  );
  installApplicationMenu();

  const guardedIpc = createGuardedIpcRegistrar({
    ipcMain: {
      handle: (channel, handler) => {
        ipcMain.handle(channel, (event, ...arguments_) => handler(event, ...arguments_));
      },
    },
    getOwner: () => mainWindow,
    documentPolicy: editorDocumentPolicy,
    onInvocation: emitToolingActivity,
  });

  guardedIpc.handle(
    IPC_CHANNELS.GET_APP_INFO,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => getAppInfoPayload(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.GET_DEFAULT_PROJECT_DIRECTORY,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => getDefaultProjectDirectory(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.LOAD_USER_EXPORT_CONFIG,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => loadUserExportConfig(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.SAVE_USER_EXPORT_CONFIG,
    (arguments_) => saveUserExportConfigArgumentsSchema.parse(arguments_),
    (config) => saveUserExportConfig(config),
  );

  guardedIpc.handle(
    IPC_CHANNELS.LOAD_USER_PREFERENCES,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    async () => {
      const loaded = await loadNovelTeaUserPreferences();
      workingHeight = normalizeVideoCachePreferences(loaded.videoCache).workingHeight;
      videoQueue.setPreferences(
        normalizeBackgroundProcessingPreferences(loaded.backgroundProcessing),
      );
      mainHotkeyOverrides = normalizeEditorHotkeyOverrides(loaded.hotkeys);
      return loaded;
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.SAVE_USER_PREFERENCES,
    (arguments_) => saveUserPreferencesArgumentsSchema.parse(arguments_),
    async (preferences) => {
      const saved = await saveNovelTeaUserPreferences(preferences);
      mainHotkeyOverrides = normalizeEditorHotkeyOverrides(saved.hotkeys);
      if ('backgroundProcessing' in saved) {
        videoQueue.setPreferences(
          normalizeBackgroundProcessingPreferences(saved.backgroundProcessing),
        );
      }
      const projectRoot = activeProjectSessions.currentProjectRoot();
      if (projectRoot && 'videoCache' in saved) {
        const { maxBytes: budgetBytes, workingHeight: height } = normalizeVideoCachePreferences(
          saved.videoCache,
        );
        if (workingHeight !== undefined && height !== workingHeight) videoQueue.invalidate();
        workingHeight = height;
        void prunePreparedMediaCache({
          projectRoot,
          budgetBytes,
          protectedKeys: enginePreviewServer.activePreparedMediaKeys(),
        }).catch(() => undefined);
      }
      return saved;
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.HOTKEYS_SYNC_OVERRIDES,
    (arguments_) => hotkeysSyncOverridesArgumentsSchema.parse(arguments_),
    (overrides) => {
      mainHotkeyOverrides = overrides;
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.HOTKEYS_SET_RECORDING,
    (arguments_) => hotkeysSetRecordingArgumentsSchema.parse(arguments_),
    (recording) => {
      mainHotkeyRecording = recording;
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.SELECT_DIRECTORY,
    (arguments_) => selectDirectoryArgumentsSchema.parse(arguments_),
    async (options) => {
      if (!mainWindow) return null;
      const result = await dialog.showOpenDialog(mainWindow, {
        title: options.title ?? 'Select Directory',
        defaultPath: options.defaultPath ?? undefined,
        properties: ['openDirectory', 'createDirectory'],
      });
      return result.canceled ? null : (result.filePaths[0] ?? null);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.VALIDATE_DIRECTORY,
    (arguments_) => validateDirectoryArgumentsSchema.parse(arguments_),
    async (candidate) => {
      try {
        return (await fs.promises.stat(path.resolve(candidate))).isDirectory();
      } catch {
        return false;
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.SELECT_PROJECT_DIRECTORY,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    async () => {
      if (!mainWindow) return null;
      const result = await dialog.showOpenDialog(mainWindow, {
        title: 'Open NovelTea Project',
        properties: ['openDirectory'],
      });
      return result.canceled ? null : (result.filePaths[0] ?? null);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.SELECT_PACKAGE_OUTPUT_PATH,
    (arguments_) => selectPackageOutputPathArgumentsSchema.parse(arguments_),
    async (defaultPath: string | null) => {
      if (!mainWindow) return null;
      const result = await dialog.showSaveDialog(mainWindow, {
        title: 'Export NovelTea Package',
        defaultPath: defaultPath ?? undefined,
        filters: [
          { name: 'NovelTea Package', extensions: ['ntpkg'] },
          { name: 'Zip Package', extensions: ['zip'] },
          { name: 'All Files', extensions: ['*'] },
        ],
      });
      return result.canceled ? null : (result.filePath ?? null);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.SELECT_TEMPLATE_ARCHIVE_PATH,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    async () => {
      if (!mainWindow) return null;
      const result = await dialog.showOpenDialog(mainWindow, {
        title: 'Install NovelTea Player Template',
        properties: ['openFile'],
        filters: [
          { name: 'Template archives', extensions: ['zip', 'tar', 'gz', 'tgz', 'xz'] },
          { name: 'All Files', extensions: ['*'] },
        ],
      });
      return result.canceled ? null : (result.filePaths[0] ?? null);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.SHOW_ITEM_IN_FOLDER,
    (arguments_) => showItemInFolderArgumentsSchema.parse(arguments_),
    (itemPath: string) => shell.showItemInFolder(itemPath),
  );

  guardedIpc.handle(
    IPC_CHANNELS.PREVIEW_EXPORTED_PACKAGE,
    (arguments_) => previewExportedPackageArgumentsSchema.parse(arguments_),
    (projectSessionId, packagePath) => {
      activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      return {
        ok: false,
        success: false,
        packagePath,
        diagnostics: [
          {
            severity: 'warning' as const,
            category: 'preview',
            path: packagePath,
            message: 'Preview from exported package is not wired to the engine preview server yet.',
          },
        ],
        error: 'Preview from exported package is not wired to the engine preview server yet.',
      };
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.OPEN_EXTERNAL,
    (arguments_) => openExternalArgumentsSchema.parse(arguments_),
    async (url: string) => shell.openExternal(url),
  );

  guardedIpc.handle(
    IPC_CHANNELS.ZOOM_IN,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () =>
      mainWindow
        ? setWindowZoom(mainWindow, mainWindow.webContents.getZoomFactor() + ZOOM_STEP)
        : 1,
  );

  guardedIpc.handle(
    IPC_CHANNELS.ZOOM_OUT,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () =>
      mainWindow
        ? setWindowZoom(mainWindow, mainWindow.webContents.getZoomFactor() - ZOOM_STEP)
        : 1,
  );

  guardedIpc.handle(
    IPC_CHANNELS.RESET_ZOOM,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => (mainWindow ? setWindowZoom(mainWindow, 1) : 1),
  );

  guardedIpc.handle(
    IPC_CHANNELS.MINIMIZE_APP_WINDOW,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => mainWindow?.minimize(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.TOGGLE_MAXIMIZE_APP_WINDOW,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => {
      const window = mainWindow;
      if (!window) return false;
      if (window.isMaximized()) {
        window.unmaximize();
      } else {
        window.maximize();
      }
      return window.isMaximized();
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.REQUEST_APP_WINDOW_EXIT,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => mainWindow?.close(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMPLETE_APP_WINDOW_EXIT,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => {
      terminalService.dispose();
      appWindowExitConfirmed = true;
      mainWindow?.close();
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.IS_APP_WINDOW_MAXIMIZED,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => mainWindow?.isMaximized() ?? false,
  );

  guardedIpc.handle(
    IPC_CHANNELS.SET_NATIVE_WINDOW_FRAME,
    (arguments_) => setNativeWindowFrameArgumentsSchema.parse(arguments_),
    (nativeFrame: boolean) => {
      writeNativeWindowFrameSetting(nativeFrame);
      currentNativeWindowFrame = nativeFrame;
      currentFramelessWindow = !nativeFrame;
      return getAppInfoPayload();
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.TERMINAL_ENSURE_STATE,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => terminalService.ensureState(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.TERMINAL_CREATE_SESSION,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => terminalService.createSession(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.REPAIR_HARNESS_PROBE,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => probeRepairHarnesses(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.REPAIR_MODEL_CATALOG,
    (arguments_) => terminalRepairModelCatalogArgumentsSchema.parse(arguments_),
    (...[harness, refresh]) => getRepairModelCatalog(harness, refresh),
  );

  guardedIpc.handle(
    IPC_CHANNELS.REPAIR_HARNESS_LAUNCH,
    (arguments_) => repairHarnessLaunchArgumentsSchema.parse(arguments_),
    async (request) => {
      if (request.kind === 'active' && request.candidateRevision !== undefined)
        throw new Error('An active Project cannot use a candidate source revision.');
      if (request.kind === 'candidate' && request.candidateRevision === undefined)
        throw new Error('The candidate source must be inspected before Run.');
      if (request.intent === 'explain' && request.kind !== 'active')
        throw new Error('Explanation requires an admitted active Project.');
      const candidate =
        request.kind === 'candidate'
          ? await projectCandidateRepairs.authorizeRun(request.id)
          : null;
      const root = candidate?.root ?? activeProjectSessions.requireActiveProjectRoot(request.id);
      if (candidate) {
        if (candidate.recognition === 'weak' && !request.authorizeWeak)
          throw new Error('This candidate requires explicit authorization before AI repair.');
        const source = await projectCandidateRepairs.read(request.id);
        if (source.revision !== request.candidateRevision)
          throw new Error(
            'The candidate manifest changed since the repair prompt was prepared. Regenerate the prompt before Run.',
          );
        const risk = source.revision === 'absent' ? 'current' : candidateFormatRisk(source.text);
        if (risk === 'unknown')
          throw new Error(
            'The candidate schema version cannot be verified. Inspect the source before Run.',
          );
        if (risk === 'older' && !request.authorizeOlder)
          throw new Error('Explicit authorization is required to convert an older Project.');
        if (risk === 'newer' && !request.authorizeNewer)
          throw new Error('Explicit authorization is required for a newer Project format.');
      }
      const repairEnvironment = await resolveRepairExecutionEnvironment();
      const command = await installedRepairHarnessCommand(
        request.harness,
        request.prompt,
        repairEnvironment,
        process.platform,
        request.model,
      );
      if (request.intent !== 'explain')
        await prepareRepairAgentKit(root, candidate?.recognition === 'weak');
      // Reauthenticate after async preparation: closing a candidate or
      // switching the active Project must not grant a delayed launch.
      if (candidate) {
        const current = await projectCandidateRepairs.authorizeRun(request.id);
        if (current.root !== root) throw new Error('Project Candidate changed before Run.');
        const source = await projectCandidateRepairs.read(request.id);
        if (source.revision !== request.candidateRevision)
          throw new Error(
            'The candidate manifest changed during Agent Kit preparation. Regenerate the prompt before Run.',
          );
      } else if (activeProjectSessions.requireActiveProjectRoot(request.id) !== root) {
        throw new Error('The active Project changed before Run.');
      }
      return terminalService.createRepairSession(
        root,
        candidate
          ? { id: request.id, name: `Project Candidate: ${path.basename(root)}` }
          : activeProjectSessions.currentProjectIdentity(),
        command,
        repairEnvironment.PATH,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.TERMINAL_SELECT_SESSION,
    (arguments_) => terminalSessionArgumentsSchema.parse(arguments_),
    (sessionId) => terminalService.selectSession(sessionId),
  );

  guardedIpc.handle(
    IPC_CHANNELS.TERMINAL_CLOSE_SESSION,
    (arguments_) => terminalCloseArgumentsSchema.parse(arguments_),
    (request) => terminalService.closeSession(request.sessionId, request.force),
  );

  guardedIpc.handle(
    IPC_CHANNELS.TERMINAL_RELAUNCH_SESSION,
    (arguments_) => terminalSessionArgumentsSchema.parse(arguments_),
    (sessionId) => terminalService.relaunchSession(sessionId),
  );

  guardedIpc.handle(
    IPC_CHANNELS.TERMINAL_WRITE,
    (arguments_) => terminalWriteArgumentsSchema.parse(arguments_),
    (sessionId, data) => terminalService.write(sessionId, data),
  );

  guardedIpc.handle(
    IPC_CHANNELS.TERMINAL_RESIZE,
    (arguments_) => terminalResizeArgumentsSchema.parse(arguments_),
    (request) => terminalService.resize(request.sessionId, request.columns, request.rows),
  );

  guardedIpc.handle(
    IPC_CHANNELS.TERMINAL_SHOW_NOTIFICATION,
    (arguments_) => terminalNotificationArgumentsSchema.parse(arguments_),
    (request) => terminalNotificationService.show(request),
  );

  guardedIpc.handle(
    IPC_CHANNELS.GET_ENGINE_PREVIEW_SESSION,
    (arguments_) => previewSessionArgumentsSchema.parse(arguments_),
    (projectSessionId) => {
      const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      enginePreviewServer.setProjectFilePath(
        path.join(projectRoot, 'project.yaml'),
        projectSessionId,
      );
      return enginePreviewServer.getSession();
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.RELOAD_ENGINE_PREVIEW,
    (arguments_) => previewSessionArgumentsSchema.parse(arguments_),
    (projectSessionId) => {
      const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      enginePreviewServer.setProjectFilePath(
        path.join(projectRoot, 'project.yaml'),
        projectSessionId,
      );
      return enginePreviewServer.reload();
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.GET_BUILTIN_PREVIEW_SESSION,
    (arguments_) => builtinPreviewSessionArgumentsSchema.parse(arguments_),
    (scene) => enginePreviewServer.getBuiltinSession(scene),
  );

  guardedIpc.handle(
    IPC_CHANNELS.OPEN_PROJECT,
    (arguments_) => openProjectArgumentsSchema.parse(arguments_),
    async (request) => {
      const projectPath =
        typeof request === 'string'
          ? request
          : await projectCandidateRepairs.authorizeOpen(
              request.repairCandidateId,
              request.readyRevision,
            );
      // Freeze candidate writes while the normal native admission attempts
      // this root. Failed opens leave the original repair capability intact.
      const candidateRoot = path.resolve(
        path.basename(projectPath) === 'project.yaml' ? path.dirname(projectPath) : projectPath,
      );
      await projectCandidateRepairs.freezeRoot(candidateRoot);
      try {
        const incumbent = nativeEditorHandoff.current();
        if (incumbent) await incumbent.flushWorkingSources();
        const result = await nativeEditorHandoff.open(projectPath);
        if (result.success) {
          if (incumbent && incumbent !== nativeEditorHandoff.current())
            nativeEditorObservers.get(incumbent)?.close();
          nativeEditorAdmission = nativeEditorHandoff.current();
          // Native Open already supplies the canonical root; revocation must not
          // turn a successful admission into a failed IPC response.
          await projectCandidateRepairs.revokeRoot(result.projectPath);
        } else if (!/superseded/iu.test(result.error ?? '')) {
          // Only this main-owned Open attempt can grant a candidate capability.
          // A superseded attempt cannot mint a fresh capability after the
          // newer Project activation has already won.
          try {
            const candidate = await projectCandidateRepairs.registerFailedOpen(projectPath);
            if (candidate) {
              result.repairCandidateId = candidate.id;
              result.repairCandidateRecognition = candidate.recognition;
              try {
                const source = await projectCandidateRepairs.read(candidate.id);
                if (source.revision !== 'absent')
                  result.diagnostics = [
                    ...candidateManifestSyntaxDiagnostics(source.text),
                    ...result.diagnostics,
                  ];
              } catch {
                // The repair source reader will expose a specific trust error.
              }
            }
          } catch {
            // Keep the original native admission diagnostic available even when
            // candidate source inspection itself is unsafe or unavailable.
          }
        }
        return rememberPreviewProjectRoot(result);
      } finally {
        await projectCandidateRepairs.thawRoot(candidateRoot);
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.OBSERVE_REPAIR_CANDIDATE,
    (arguments_) => observeRepairCandidateArgumentsSchema.parse(arguments_),
    (id) => projectCandidateRepairs.observe(id),
  );
  guardedIpc.handle(
    IPC_CHANNELS.READ_REPAIR_CANDIDATE,
    (arguments_) => readRepairCandidateArgumentsSchema.parse(arguments_),
    (id) => projectCandidateRepairs.read(id),
  );
  guardedIpc.handle(
    IPC_CHANNELS.SAVE_REPAIR_CANDIDATE,
    (arguments_) => saveRepairCandidateArgumentsSchema.parse(arguments_),
    (id, revision, text) => projectCandidateRepairs.save(id, revision, text),
  );
  guardedIpc.handle(
    IPC_CHANNELS.CLOSE_REPAIR_CANDIDATE,
    (arguments_) => closeRepairCandidateArgumentsSchema.parse(arguments_),
    (id) => projectCandidateRepairs.close(id),
  );

  guardedIpc.handle(
    IPC_CHANNELS.CREATE_PROJECT,
    (arguments_) => createProjectArgumentsSchema.parse(arguments_),
    async (request: CreateProjectRequest) => {
      return createNativeEditorProject(request);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.TAKE_PENDING_PROJECT_IMPORT,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => pendingProjectImports.shift() ?? null,
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMPLETE_PROJECT_IMPORT,
    (arguments_) => completeProjectImportArgumentsSchema.parse(arguments_),
    (request) => {
      return importNativeDesktopProject(request);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.CLOSE_ACTIVE_PROJECT,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    async () => {
      await videoQueue.shutdown();
      await nativeEditorHandoff.current()?.flushWorkingSources();
      await closeNativeEditorHandoff();
      nativeEditorAdmission = null;
      return;
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_PATCH,
    (arguments_) => nativeProjectPatchArgumentsSchema.parse(arguments_),
    (...[projectSessionId, expectedRevision, patches, layoutCopySources]) => {
      // The main-owned worker alone performs revisioned mutations and Save;
      // never expose a path to a parallel Project writer.
      if (!nativeEditorAdmission)
        throw new Error('Native Project mutation is not enabled for this editor.');
      const benchmarking = process.argv.includes(FIELD_BENCHMARK_FLAG);
      const reject = benchmarking && fieldBenchmarkRejectNextPatch;
      fieldBenchmarkRejectNextPatch = false;
      const patch = nativeEditorAdmission.applyRevisionedPatches(
        projectSessionId,
        expectedRevision,
        // Exercise a real atomic native rejection at the current revision.
        // Never inject a rejection after an accepted mutation.
        reject
          ? [{ op: 'replace', path: '/stages/benchmark-missing-owner/label', value: 'Rejected' }]
          : patches,
        layoutCopySources,
      );
      const targets = reject
        ? { allVideos: false, assetIds: new Set<string>() }
        : videoSettingsPatchTargets(patches);
      const finalizeVideoSettings = async <T extends { accepted?: boolean }>(
        result: T,
      ): Promise<T> => {
        if (result?.accepted && (targets.allVideos || targets.assetIds.size > 0)) {
          try {
            await refreshNativeCandidateCapabilities(projectSessionId);
            const ids = targets.allVideos
              ? activeProjectSessions.activeVideoAssetIds(projectSessionId)
              : [...targets.assetIds];
            for (const id of ids) {
              if (!activeProjectSessions.hasActiveAsset(projectSessionId, id)) continue;
              const job = videoJob(projectSessionId, id);
              if (job) {
                videoQueue.request(job, false, videoPreviewFor(job.revision), { debounce: true });
              }
            }
          } catch (error) {
            console.warn('Video settings preparation refresh unavailable', error);
          }
        }
        return result;
      };
      if (!benchmarking) return patch.then(finalizeVideoSettings);
      fieldBenchmarkNativePatchCalls++;
      const delayMs = fieldBenchmarkAcknowledgmentDelayMs;
      return (async () => {
        try {
          return await finalizeVideoSettings(await patch);
        } finally {
          // Test acknowledgment queueing without delaying local paint.
          if (delayMs > 0) await new Promise((resolve) => setTimeout(resolve, delayMs));
        }
      })();
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_SAVE_UNIT,
    (arguments_) => nativeProjectSaveUnitArgumentsSchema.parse(arguments_),
    async (projectSessionId, expectedRevision, saveUnitIds, options) => {
      if (!nativeEditorAdmission)
        throw new Error('Native Project Save is not enabled for this editor.');
      const result = await nativeEditorAdmission.saveUnit(
        projectSessionId,
        expectedRevision,
        saveUnitIds,
        options,
      );
      const assets = Object.keys(options?.structuralPathsByOwner ?? {}).filter((owner) =>
        owner.startsWith('assets/'),
      );
      if (result.accepted && assets.length) {
        // Publication is committed. A preparation failure must never roll it back.
        try {
          await refreshNativeCandidateCapabilities(projectSessionId);
          for (const owner of assets) {
            const id = owner.slice('assets/'.length);
            if (!activeProjectSessions.hasActiveAsset(projectSessionId, id)) continue;
            const job = videoJob(projectSessionId, id);
            if (job) videoQueue.request(job, false, videoPreviewFor(job.revision));
          }
        } catch (error) {
          console.warn('Video preparation unavailable', error);
        }
      }
      return result;
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_SAVE_TEXT,
    (arguments_) => nativeProjectSaveTextArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, path, diskRevision, text, keepMine) => {
      if (!nativeEditorAdmission)
        throw new Error('Native Project text Save is not enabled for this editor.');
      return nativeEditorAdmission.saveText(
        projectSessionId,
        expectedRevision,
        path,
        diskRevision,
        text,
        keepMine,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_STAGE_TEXT,
    (arguments_) => nativeProjectStageTextArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, path, diskRevision, text) => {
      if (!nativeEditorAdmission)
        throw new Error('Native Project text staging is not enabled for this editor.');
      return nativeEditorAdmission.stageText(
        projectSessionId,
        expectedRevision,
        path,
        diskRevision,
        text,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_FLUSH_WORKING_SOURCES,
    (arguments_) => projectSessionArgumentsSchema.parse(arguments_),
    (projectSessionId) => {
      if (!nativeEditorAdmission)
        throw new Error('Working-source publication requires an admitted Project.');
      return nativeEditorAdmission.flushWorkingSources(projectSessionId);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_RECONCILE,
    (arguments_) => nativeProjectReconcileArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, owner) => {
      if (!nativeEditorAdmission)
        throw new Error('Native Project reconciliation is not enabled for this editor.');
      return nativeEditorAdmission.reconcile(projectSessionId, expectedRevision, owner);
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_IMPORT_WORKING_SOURCES,
    (arguments_) => nativeProjectWorkingSourceImportArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision) => {
      if (!nativeEditorAdmission)
        throw new Error('Working-source import requires an active native Project.');
      return nativeEditorAdmission.importLiveWorkingSources(projectSessionId, expectedRevision);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_USE_DISK_UNIT,
    (arguments_) => nativeProjectUseDiskUnitArgumentsSchema.parse(arguments_),
    (...[projectSessionId, expectedRevision, saveUnitId, mode]) => {
      if (!nativeEditorAdmission)
        throw new Error('Native Project Use Disk is not enabled for this editor.');
      return nativeEditorAdmission.useDiskUnit(
        projectSessionId,
        expectedRevision,
        saveUnitId,
        mode === 'discard',
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_VALIDATE,
    (arguments_) => nativeProjectFullValidateArgumentsSchema.parse(arguments_),
    async (
      projectSessionId,
      expectedRevision,
      fullStages,
      projectionRevision?: number,
      knownDiagnosticsId?: string,
      includePrediction?: boolean,
    ) => {
      if (!nativeEditorAdmission)
        throw new Error('Native Project validation is not enabled for this editor.');
      const result = await nativeEditorAdmission.validate(
        projectSessionId,
        expectedRevision,
        fullStages,
        projectionRevision,
        (result) => {
          if (
            result.validationStatus === 'pending' &&
            activeProjectSessions.isCurrent(projectSessionId) &&
            mainWindow &&
            !mainWindow.isDestroyed() &&
            !mainWindow.webContents.isDestroyed()
          )
            mainWindow.webContents.send(IPC_CHANNELS.NATIVE_PROJECT_VALIDATION_EVENT, result);
        },
        includePrediction,
      );
      if (
        result.validationStatus === 'complete' &&
        knownDiagnosticsId &&
        result.diagnosticsId === knownDiagnosticsId
      )
        return { ...result, diagnostics: [], diagnosticsUnchanged: true as const };
      return result;
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_SEMANTIC_GRAPH,
    (arguments_) => nativeProjectSemanticGraphArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, knownGraphGeneration) => {
      if (!nativeEditorAdmission)
        throw new Error('Native Project graph queries are not enabled for this editor.');
      if (process.argv.includes(FIELD_BENCHMARK_FLAG)) fieldBenchmarkGraphCalls++;
      return nativeEditorAdmission.semanticGraph(
        projectSessionId,
        expectedRevision,
        knownGraphGeneration,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_SPEECH_TEXT,
    (arguments_) => nativeProjectSpeechTextArgumentsSchema.parse(arguments_),
    (projectSessionId, assetId, key) => {
      if (!nativeEditorAdmission) throw new Error('Speech text is not enabled for this editor.');
      return nativeEditorAdmission.speechText(projectSessionId, assetId, key);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_PREPARE_FOCUSED_WORKING,
    (arguments_) => nativeProjectPrepareFocusedWorkingArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, request, shaderVariant) => {
      if (!nativeEditorAdmission)
        throw new Error('Native focused preparation is not enabled for this editor.');
      const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      enginePreviewServer.setProjectFilePath(
        path.join(projectRoot, 'project.yaml'),
        projectSessionId,
      );
      return nativeEditorAdmission.prepareFocusedWorking(
        projectSessionId,
        expectedRevision,
        request,
        shaderVariant,
        enginePreviewServer,
        (id) => {
          const job = videoJob(projectSessionId, id);
          return job
            ? videoQueue.request(job, true, videoPreviewFor(job.revision)).state
            : 'failed';
        },
        (ids) => videoQueue.settle(ids.flatMap((id) => videoJob(projectSessionId, id) ?? [])),
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_INSPECT_MODEL_ASSET,
    (arguments_) => nativeProjectInspectModelAssetArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, assetId) => {
      if (!nativeEditorAdmission)
        throw new Error('Native Model inspection requires an admitted Project.');
      return nativeEditorAdmission.inspectModelAsset(projectSessionId, expectedRevision, assetId);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_PLAN_MODEL_STAGE_IMPORT,
    (arguments_) => nativeProjectPlanModelStageImportArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, request) => {
      if (!nativeEditorAdmission)
        throw new Error('Native Model Stage import requires an admitted Project.');
      return nativeEditorAdmission.planModelStageImport(
        projectSessionId,
        expectedRevision,
        request,
      );
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_EXTRACT_MODEL_TEXTURE,
    (arguments_) => nativeProjectExtractModelTextureArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, request) => {
      if (!nativeEditorAdmission)
        throw new Error('Model texture extraction requires an admitted Project.');
      return nativeEditorAdmission.extractModelTexture(projectSessionId, expectedRevision, request);
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_DISCARD_MODEL_TEXTURE,
    (arguments_) => nativeProjectDiscardModelTextureArgumentsSchema.parse(arguments_),
    (projectSessionId, projectRelativePath) =>
      nativeEditorAdmission?.discardModelTextureExtraction(projectSessionId, projectRelativePath),
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_PREPARE_RUNTIME,
    (arguments_) => nativeProjectPrepareRuntimeArgumentsSchema.parse(arguments_),
    async (
      projectSessionId,
      expectedRevision,
      shaderVariant,
      previewLocale,
      videoQuality?,
      profileId?,
    ) => {
      if (!nativeEditorAdmission)
        throw new Error('Native runtime preparation is not enabled for this editor.');
      return publishNativeRuntimePreview(
        nativeEditorAdmission,
        enginePreviewServer,
        activeProjectSessions.requireActiveProjectRoot(projectSessionId),
        projectSessionId,
        expectedRevision,
        shaderVariant,
        previewLocale,
        videoQuality,
        profileId,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_STAGE_RUNTIME_VIDEO,
    (arguments_) => nativeProjectStageRuntimeVideoArgumentsSchema.parse(arguments_),
    async (projectSessionId, assetId, cinematic = false) => {
      const job = videoJob(projectSessionId, assetId);
      if (!job) {
        return {
          status: 'failed' as const,
          message: `Video Asset '${assetId}' could not be resolved for Play.`,
        };
      }
      const status = videoQueue.request(
        { ...job, operation: 'prepare-preview' },
        true,
        videoPreviewFor(job.revision),
        'play-demand',
      );
      if (status.state === 'cancelled') {
        return {
          status: 'cancelled' as const,
          message: status.message ?? 'Video preparation was cancelled.',
        };
      }
      if (status.state === 'failed') {
        return {
          status: 'failed' as const,
          message: status.message ?? 'Video preparation failed.',
          failureKind: status.failureKind,
        };
      }
      if (status.state !== 'ready') {
        return { status: 'pending' as const };
      }
      const { asset } = activeProjectSessions.requireActiveAsset(projectSessionId, assetId);
      const subtitles = (asset.videoSubtitles ?? []).map((track) => {
        const { asset: text } = activeProjectSessions.requireActiveAsset(
          projectSessionId,
          track.asset.$ref.id,
        );
        if (text.kind !== 'text') throw new Error('Invalid video subtitle Asset.');
        return { locale: track.locale, sourcePath: text.sourcePath };
      });
      const raw = await invokeNovelTeaNativeOperation('stage-runtime-video', {
        subtitles,
        projectRoot: job.projectRoot,
        assetId,
        sourcePath: job.sourcePath,
        revision: job.revision,
        cinematic,
        ...(job.maxWidth ? { maxWidth: job.maxWidth } : {}),
        ...(job.maxHeight ? { maxHeight: job.maxHeight } : {}),
      });
      if (
        !raw ||
        typeof raw !== 'object' ||
        (raw as { ok?: unknown }).ok !== true ||
        typeof (raw as { preparedVideo?: unknown }).preparedVideo !== 'object' ||
        !Array.isArray((raw as { files?: unknown }).files)
      ) {
        const errorText =
          raw && typeof raw === 'object' && typeof (raw as { error?: unknown }).error === 'string'
            ? (raw as { error: string }).error
            : 'Unable to stage prepared video for Play.';
        return { status: 'failed' as const, message: errorText };
      }
      const payload = raw as {
        preparedVideo: Record<string, unknown>;
        files: Array<{
          runtimePath: string;
          sourcePath?: string;
          text?: string;
          sha256: string;
          byteSize: number;
        }>;
      };
      const videoHandle = await enginePreviewServer.registerRuntimeVideo({
        projectSessionId,
        preparedVideo: payload.preparedVideo,
        files: payload.files,
      });
      return { status: 'ready' as const, videoHandle };
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_RELEASE_RUNTIME,
    (arguments_) => nativeProjectReleaseRuntimeArgumentsSchema.parse(arguments_),
    (projectSessionId, artifactHandle) =>
      enginePreviewServer.releaseRuntimeArtifact(artifactHandle, projectSessionId),
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_TEST_READINESS,
    (arguments_) => nativeProjectRunTestArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, testId) => {
      if (!nativeEditorAdmission) throw new Error('No native Project is admitted.');
      return nativeEditorAdmission.testReadiness(projectSessionId, expectedRevision, testId);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_RUN_TEST,
    (arguments_) => nativeProjectRunTestArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision, testId) => {
      if (!nativeEditorAdmission)
        throw new Error('Native authored Tests are not enabled for this editor.');
      return nativeEditorAdmission.runTest(projectSessionId, expectedRevision, testId);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_RUN_SUITE,
    (arguments_) => nativeProjectRunSuiteArgumentsSchema.parse(arguments_),
    (projectSessionId, expectedRevision) => {
      if (!nativeEditorAdmission)
        throw new Error('Native authored Test suite is not enabled for this editor.');
      return nativeEditorAdmission.runSuite(projectSessionId, expectedRevision);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_PREPARE_EXPORT,
    (arguments_) => nativeProjectPrepareExportArgumentsSchema.parse(arguments_),
    async (projectSessionId, expectedRevision, mode, profileId) => {
      if (!nativeEditorAdmission)
        throw new Error('Native export assessment is not enabled for this editor.');
      activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      try {
        const dirtyOwners = nativeEditorAdmission.pendingExportOwners(
          projectSessionId,
          expectedRevision,
        );
        if (dirtyOwners.length > 0) return { status: 'needs-save' as const, dirtyOwners };
        if (mode === 'platform' && !profileId)
          throw new Error('Native platform export profile is required.');
        return await nativeEditorAdmission.assessCleanExport(
          projectSessionId,
          expectedRevision,
          mode === 'platform' ? profileId! : null,
        );
      } catch (error) {
        // Export *assessment* is observational. A concurrent native patch or
        // settings autosave may supersede the requested revision before or
        // during preflight. Return a retry signal instead of surfacing a
        // transient IPC exception (and red UI error) to the user.
        if (isSupersededExportAssessmentError(error)) return { status: 'superseded' as const };
        throw error;
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.NATIVE_PROJECT_EXPORT_PACKAGE,
    (arguments_) => nativeProjectExportPackageArgumentsSchema.parse(arguments_),
    async (projectSessionId, expectedRevision, outputPath, allowLocalizationWarnings) => {
      if (!nativeEditorAdmission)
        throw new Error('Native package export is not enabled for this editor.');
      const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      const authorize = await nativeEditorAdmission.prepareCleanExportFence(
        projectSessionId,
        expectedRevision,
      );
      return exportSavedRuntimePackage(
        projectRoot,
        outputPath,
        allowLocalizationWarnings,
        authorize,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.EXPORT_PROJECT_TO_PLATFORM,
    (arguments_) => exportProjectToPlatformArgumentsSchema.parse(arguments_),
    async (projectSessionId, request) => {
      const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      if (!nativeEditorAdmission)
        throw new Error('Native platform export requires an admitted Project.');
      const controller = nativeEditorAdmission;
      return exportSavedPlatform(
        projectSessionId,
        projectRoot,
        request,
        () => controller.prepareCleanExportFence(projectSessionId, request.expectedRevision),
        (progress) =>
          mainWindow?.webContents.send(IPC_CHANNELS.PLATFORM_EXPORT_PROGRESS_EVENT, progress),
      );
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.CANCEL_PLATFORM_EXPORT,
    (arguments_) => cancelPlatformExportArgumentsSchema.parse(arguments_),
    (projectSessionId, operationId) => {
      activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      return cancelSavedPlatformExport(projectSessionId, operationId);
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.LIST_PLAYER_TEMPLATES,
    (arguments_) => listPlayerTemplatesArgumentsSchema.parse(arguments_),
    (query) => listPlayerTemplates(query),
  );
  guardedIpc.handle(
    IPC_CHANNELS.INSPECT_PLAYER_TEMPLATE,
    (arguments_) => inspectPlayerTemplateArgumentsSchema.parse(arguments_),
    (templateId, buildId) => inspectPlayerTemplate(templateId, buildId),
  );
  guardedIpc.handle(
    IPC_CHANNELS.INSTALL_PLAYER_TEMPLATE,
    (arguments_) => installPlayerTemplateArgumentsSchema.parse(arguments_),
    (request) => installPlayerTemplate(request),
  );
  guardedIpc.handle(
    IPC_CHANNELS.DOWNLOAD_PLAYER_TEMPLATE,
    (arguments_) => downloadPlayerTemplateArgumentsSchema.parse(arguments_),
    (request) => downloadPlayerTemplateForRelease(`v${NOVELTEA_VERSION}`, request),
  );
  guardedIpc.handle(
    IPC_CHANNELS.REMOVE_PLAYER_TEMPLATE,
    (arguments_) => removePlayerTemplateArgumentsSchema.parse(arguments_),
    (templateId, buildId) => removePlayerTemplate(templateId, buildId),
  );
  guardedIpc.handle(
    IPC_CHANNELS.RESOLVE_PLAYER_TEMPLATE,
    (arguments_) => resolvePlayerTemplateArgumentsSchema.parse(arguments_),
    (request) => resolvePlayerTemplate(request),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMPILE_SHADERS,
    (arguments_) => compileShadersArgumentsSchema.parse(arguments_),
    (projectSessionId, shaderProject, options) => {
      const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      return compileShaders(shaderProject, {
        ...options,
        projectRoot,
        outputRoot: path.join(projectRoot, '.noveltea', 'build'),
        cacheRoot: path.join(projectRoot, '.noveltea', 'cache'),
      });
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.VIDEO_PREPARATION_STATUS,
    (arguments_) => videoPreparationStatusArgumentsSchema.parse(arguments_),
    (session, assetId, demand) => {
      const job = videoJob(session, assetId);
      if (!job) return { state: 'idle' };
      return demand
        ? videoQueue.request(job, true, videoPreviewFor(job.revision))
        : videoQueue.status(job);
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.VIDEO_PREPARATION_SNAPSHOT,
    (arguments_) => videoPreparationSnapshotArgumentsSchema.parse(arguments_),
    (session?: string | null) => videoQueue.snapshot(session ?? undefined),
  );
  guardedIpc.handle(
    IPC_CHANNELS.VIDEO_PREPARATION_CANCEL,
    (arguments_) => videoPreparationAssetActionArgumentsSchema.parse(arguments_),
    (session, assetId) => {
      const job = videoJob(session, assetId);
      if (!job) return { state: 'idle' };
      return videoQueue.cancel(job);
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.VIDEO_PREPARATION_RESUME,
    (arguments_) => videoPreparationAssetActionArgumentsSchema.parse(arguments_),
    (session, assetId) => {
      const job = videoJob(session, assetId);
      if (!job) return { state: 'idle' };
      return videoQueue.resume(job, true);
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.VIDEO_PREPARATION_RETRY,
    (arguments_) => videoPreparationAssetActionArgumentsSchema.parse(arguments_),
    (session, assetId) => {
      const job = videoJob(session, assetId);
      if (!job) return { state: 'idle' };
      return videoQueue.retry(job);
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.VIDEO_PREPARATION_RESUME_CANCELLED,
    (arguments_) => videoPreparationResumeCancelledArgumentsSchema.parse(arguments_),
    (session: string, assetIds?: string[]) => ({
      resumed: videoQueue.resumeCancelled(session, assetIds),
    }),
  );
  guardedIpc.handle(
    IPC_CHANNELS.VIDEO_PREPARATION_SET_PAUSED,
    (arguments_) => videoPreparationSetPausedArgumentsSchema.parse(arguments_),
    async (paused) => {
      const updated = videoQueue.setPaused(paused);
      const current = await loadNovelTeaUserPreferences();
      await saveNovelTeaUserPreferences({
        ...current,
        backgroundProcessing: updated,
      });
      return updated;
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.VIDEO_PREPARE_FOR_EXPORT,
    (arguments_) => videoPrepareForExportArgumentsSchema.parse(arguments_),
    async (projectSessionId, assetId, profileId?) => {
      const { root, asset, referenceResolution, videoSettings, platformVideoOverrides } =
        activeProjectSessions.requireActiveAsset(projectSessionId, assetId);
      const revision = videoAssetRevision(asset);
      if (asset.kind !== 'video' || !revision) {
        return {
          ok: false,
          failureKind: 'invalid-content' as const,
          error: 'Asset is not a valid Video Asset.',
        };
      }
      const platformEncoding =
        profileId && platformVideoOverrides.has(profileId)
          ? platformVideoOverrides.get(profileId)
          : undefined;
      const effective = resolveEffectiveVideoEncoding({
        projectSettings: videoSettings,
        assetEncoding: asset.videoEncoding,
        platformEncoding,
        referenceResolution,
        workingHeight: workingHeight ?? DEFAULT_VIDEO_CACHE_PREFERENCES.workingHeight,
      });
      try {
        const raw = (await invokeNovelTeaNativeOperation('prepare-export-video', {
          projectRoot: root,
          sourcePath: asset.sourcePath,
          revision,
          quality: effective.quality.value,
          maxWidth: effective.distributionBounds?.width ?? 0,
          maxHeight: effective.distributionBounds?.height ?? 0,
        })) as {
          ok?: boolean;
          contentHash?: string;
          videoBytes?: number;
          alphaBytes?: number;
          totalBytes?: number;
          width?: number;
          height?: number;
          endpointMs?: number;
          failureKind?: import('./shared/background-processing').MediaFailureKind;
          error?: string;
        };
        if (!raw.ok || !raw.contentHash) {
          return {
            ok: false,
            failureKind: raw.failureKind ?? 'infrastructure',
            error: raw.error ?? 'Export video preparation failed.',
          };
        }
        return {
          ok: true,
          contentHash: raw.contentHash,
          videoBytes: raw.videoBytes ?? 0,
          alphaBytes: raw.alphaBytes ?? 0,
          totalBytes: raw.totalBytes ?? 0,
          width: raw.width,
          height: raw.height,
          endpointMs: raw.endpointMs,
          previewUrl: projectPreparedVideoUrl(projectSessionId, raw.contentHash),
        };
      } catch (error) {
        return {
          ok: false,
          failureKind: 'infrastructure' as const,
          error: error instanceof Error ? error.message : String(error),
        };
      }
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.VIDEO_INSPECT_EXPORT_CACHE,
    (arguments_) => videoInspectExportCacheArgumentsSchema.parse(arguments_),
    async (projectSessionId, assetId, profileIds?) => {
      const { root, asset, referenceResolution, videoSettings, platformVideoOverrides } =
        activeProjectSessions.requireActiveAsset(projectSessionId, assetId);
      const revision = videoAssetRevision(asset);
      if (asset.kind !== 'video' || !revision) {
        return { ok: false, entries: {}, error: 'Asset is not a valid Video Asset.' };
      }
      const requested = profileIds && profileIds.length > 0 ? profileIds : [null];
      const targets = requested.map((id) => {
        const key = id ?? 'runtime';
        const platformEncoding =
          id && platformVideoOverrides.has(id) ? platformVideoOverrides.get(id) : undefined;
        const effective = resolveEffectiveVideoEncoding({
          projectSettings: videoSettings,
          assetEncoding: asset.videoEncoding,
          platformEncoding,
          referenceResolution,
          workingHeight: workingHeight ?? DEFAULT_VIDEO_CACHE_PREFERENCES.workingHeight,
        });
        return {
          id: key,
          quality: effective.quality.value,
          maxWidth: effective.distributionBounds?.width ?? 0,
          maxHeight: effective.distributionBounds?.height ?? 0,
        };
      });
      try {
        const raw = (await invokeNovelTeaNativeOperation('inspect-export-video-cache', {
          projectRoot: root,
          sourcePath: asset.sourcePath,
          revision,
          targets,
        })) as import('./shared/prepared-media-contracts').ExportVideoCacheInspectResult;
        return raw.ok ? raw : { ok: false, entries: {}, error: raw.error };
      } catch (error) {
        return {
          ok: false,
          entries: {},
          error: error instanceof Error ? error.message : String(error),
        };
      }
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.PROBE_VIDEO_TIMELINE,
    (arguments_) => probeVideoTimelineArgumentsSchema.parse(arguments_),
    (projectSessionId, request) => {
      const job = videoJob(projectSessionId, request.assetId);
      const timing = job && videoQueue.timing(job);
      return probeProjectVideoTimeline(
        activeProjectSessions,
        projectSessionId,
        request,
        undefined,
        undefined,
        job && timing ? { revision: job.revision, timing } : undefined,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.SAVE_PROJECT_EDITOR_METADATA,
    (arguments_) => saveProjectEditorMetadataArgumentsSchema.parse(arguments_),
    async (projectSessionId, editorState, _recoveryFileOwnershipHints) => {
      try {
        // This writes only .noveltea/editor/state.json, never tracked source or
        // the native working Project. Native replay remains authoritative.
        return await saveProjectEditorMetadata(
          activeProjectSessions.requireActiveProjectRoot(projectSessionId),
          editorState,
          () => activeProjectSessions.requireActiveProjectRoot(projectSessionId),
        );
      } catch (error) {
        return {
          ok: false,
          success: false,
          diagnostics: [],
          error: error instanceof Error ? error.message : 'Project session is stale or unknown.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.SAVE_PROJECT_COPY_AS,
    (arguments_) => saveProjectCopyAsArgumentsSchema.parse(arguments_),
    async (projectSessionId, project, _workingProjectAssetPaths, _scriptSourcePaths) => {
      try {
        const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);

        if (!nativeEditorAdmission?.isAdmitted(projectSessionId))
          throw new Error('Native Project Copy requires an admitted Project.');
        const controller = nativeEditorAdmission;
        await controller.flushWorkingSources(projectSessionId);
        return await saveNativeProjectCopyAs(
          mainWindow,
          projectRoot,
          project,
          () => controller.verifySavedCopySources(projectSessionId),
          () => controller.copyRecovery(projectSessionId),
        );
      } catch (error) {
        return {
          ok: false,
          success: false,
          diagnostics: [],
          error: error instanceof Error ? error.message : 'Project session is stale or unknown.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.IMPORT_ASSETS,
    (arguments_) => importAssetsArgumentsSchema.parse(arguments_),
    async (projectSessionId, options) => {
      try {
        const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
        return await importAssets(
          mainWindow,
          path.join(projectRoot, 'project.yaml'),
          options,
          () => activeProjectSessions.requireActiveProjectRoot(projectSessionId),
          (assetPath, bytes) =>
            nativeEditorAdmission!.stageAsset(projectSessionId, assetPath, bytes),
          (paths) => nativeEditorAdmission!.discardStagedAssets(projectSessionId, paths),
        );
      } catch (error) {
        return {
          ok: false,
          success: false,
          assets: [],
          diagnostics: [],
          error: error instanceof Error ? error.message : 'Project session is stale or unknown.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.REIMPORT_ASSET,
    (arguments_) => reimportAssetArgumentsSchema.parse(arguments_),
    async (projectSessionId, projectRelativePath) => {
      try {
        const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
        return await reimportAsset(
          mainWindow,
          path.join(projectRoot, 'project.yaml'),
          projectRelativePath,
          () => activeProjectSessions.requireActiveProjectRoot(projectSessionId),
          (assetPath, bytes) =>
            nativeEditorAdmission!.stageAsset(projectSessionId, assetPath, bytes),
        );
      } catch (error) {
        return {
          ok: false,
          success: false,
          diagnostics: [],
          error: error instanceof Error ? error.message : 'Project session is stale or unknown.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.AUDIT_PROJECT_ASSETS,
    (arguments_) => auditProjectAssetsArgumentsSchema.parse(arguments_),
    async (projectSessionId, _project) => {
      try {
        const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
        return await auditProjectAssets(
          path.join(projectRoot, 'project.yaml'),
          await nativeEditorAdmission!.currentWorkingProject(projectSessionId),
          () => activeProjectSessions.requireActiveProjectRoot(projectSessionId),
        );
      } catch (error) {
        const message =
          error instanceof Error ? error.message : 'Project session is stale or unknown.';
        return {
          ok: false,
          success: false,
          untrackedFiles: [],
          skippedUnstableFiles: [],
          diagnostics: [{ severity: 'error' as const, path: '/assets', message }],
          error: message,
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.IMPORT_UNTRACKED_PROJECT_ASSETS,
    (arguments_) => projectAssetPathsArgumentsSchema.parse(arguments_),
    async (projectSessionId, projectRelativePaths) => {
      try {
        const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
        return await importUntrackedProjectAssets(
          path.join(projectRoot, 'project.yaml'),
          projectRelativePaths,
          () => activeProjectSessions.requireActiveProjectRoot(projectSessionId),
        );
      } catch (error) {
        return {
          ok: false,
          success: false,
          diagnostics: [],
          error: error instanceof Error ? error.message : 'Project session is stale or unknown.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.ORGANIZE_UNTRACKED_PROJECT_ASSET,
    (arguments_) => organizeUntrackedProjectAssetArgumentsSchema.parse(arguments_),
    async (projectSessionId, project, projectRelativePath, action) => {
      try {
        const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
        return await organizeUntrackedProjectAsset(
          path.join(projectRoot, 'project.yaml'),
          await nativeEditorAdmission!.currentWorkingProject(projectSessionId),
          projectRelativePath,
          action,
          () => activeProjectSessions.requireActiveProjectRoot(projectSessionId),
          (fromPath, toPath) =>
            nativeEditorAdmission!.organizeUntrackedAsset(projectSessionId, fromPath, toPath),
        );
      } catch (error) {
        return {
          ok: false,
          success: false,
          diagnostics: [],
          error: error instanceof Error ? error.message : 'Project session is stale or unknown.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.LIST_PROJECT_ATTACHMENT_FILES,
    (arguments_) => listProjectAttachmentFilesArgumentsSchema.parse(arguments_),
    async (projectSessionId) => ({
      files: await listProjectAttachmentFiles(
        activeProjectSessions.requireActiveProjectRoot(projectSessionId),
      ),
    }),
  );
  guardedIpc.handle(
    IPC_CHANNELS.IMPORT_PROJECT_ATTACHMENT_FILES,
    (arguments_) => importProjectAttachmentFilesArgumentsSchema.parse(arguments_),
    async (request) => {
      const root = activeProjectSessions.requireActiveProjectRoot(request.projectSessionId);
      return importProjectAttachmentFiles(
        mainWindow,
        root,
        request,
        () => activeProjectSessions.requireActiveProjectRoot(request.projectSessionId),
        (files) => nativeEditorAdmission!.publishAttachments(request.projectSessionId, files),
      );
    },
  );
  guardedIpc.handle(
    IPC_CHANNELS.INSPECT_PROJECT_ATTACHMENT_FILE,
    (arguments_) => inspectProjectAttachmentFileArgumentsSchema.parse(arguments_),
    (projectSessionId, relativePath) =>
      inspectProjectAttachmentFile(
        activeProjectSessions.requireActiveProjectRoot(projectSessionId),
        relativePath,
      ),
  );
  guardedIpc.handle(
    IPC_CHANNELS.OPEN_PROJECT_ATTACHMENT_FILE,
    (arguments_) => openProjectAttachmentFileArgumentsSchema.parse(arguments_),
    (projectSessionId, relativePath, action) =>
      openProjectAttachmentFile(
        activeProjectSessions.requireActiveProjectRoot(projectSessionId),
        relativePath,
        action,
      ),
  );

  guardedIpc.handle(
    IPC_CHANNELS.TRASH_PROJECT_ASSET_FILES,
    (arguments_) => projectAssetPathsArgumentsSchema.parse(arguments_),
    async (projectSessionId, projectRelativePaths) => {
      try {
        activeProjectSessions.requireActiveProjectRoot(projectSessionId);

        return nativeEditorAdmission!.trashOrDiscardAssetFiles(
          projectSessionId,
          projectRelativePaths,
        );
      } catch (error) {
        return {
          ok: false,
          success: false,
          diagnostics: [],
          error: error instanceof Error ? error.message : 'Project session is stale or unknown.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.RESTORE_PROJECT_ASSET_FILES,
    (arguments_) => restoreProjectAssetFilesArgumentsSchema.parse(arguments_),
    async (projectSessionId, moves) => {
      try {
        activeProjectSessions.requireActiveProjectRoot(projectSessionId);

        await nativeEditorAdmission!.transitionAssetFiles(projectSessionId, {
          kind: 'restore',
          moves,
        });
        return { ok: true, success: true, diagnostics: [], restored: moves };
      } catch (error) {
        return {
          ok: false,
          success: false,
          diagnostics: [],
          error: error instanceof Error ? error.message : 'Project session is stale or unknown.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.PURGE_PROJECT_TRASH,
    (arguments_) => projectSessionArgumentsSchema.parse(arguments_),
    async (projectSessionId) => {
      try {
        const projectRoot = activeProjectSessions.requireActiveProjectRoot(projectSessionId);
        return await purgeProjectTrash(path.join(projectRoot, 'project.yaml'), () =>
          activeProjectSessions.requireActiveProjectRoot(projectSessionId),
        );
      } catch (error) {
        return {
          ok: false,
          success: false,
          diagnostics: [],
          error: error instanceof Error ? error.message : 'Project session is stale or unknown.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.START_PROJECT_WORKSPACE_WATCHER,
    (arguments_) => projectSessionArgumentsSchema.parse(arguments_),
    (projectSessionId) => {
      try {
        activeProjectSessions.requireActiveProjectRoot(projectSessionId);
        const controller = nativeEditorHandoff.current();
        if (!controller?.isAdmitted(projectSessionId))
          throw new Error('Native Project observer requires the current admitted session.');
        nativeEditorObservers.get(controller)!.start(projectSessionId);
        const owners = controller.pendingValidationSourceOwners(projectSessionId);
        if (
          owners.length &&
          mainWindow &&
          !mainWindow.isDestroyed() &&
          !mainWindow.webContents.isDestroyed()
        )
          mainWindow.webContents.send(IPC_CHANNELS.PROJECT_WORKSPACE_WATCH_EVENT, {
            projectSessionId,
            changedPaths: [],
            authoringChangedPaths: [],
            assetChangedPaths: [],
            sourceChangedPaths: owners
              .filter((owner) => owner.startsWith('source:'))
              .map((owner) => owner.slice(7)),
            nativeReconciliationOwners: owners,
          });
        return { ok: true, success: true, diagnostics: [] };
      } catch (error) {
        const message =
          error instanceof Error ? error.message : 'Project session is stale or unknown.';
        return {
          ok: false,
          success: false,
          diagnostics: [{ severity: 'error' as const, path: '/project.yaml', message }],
          error: message,
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.STOP_PROJECT_WORKSPACE_WATCHER,
    (arguments_) => projectSessionArgumentsSchema.parse(arguments_),
    (projectSessionId) => {
      try {
        activeProjectSessions.requireActiveProjectRoot(projectSessionId);

        nativeEditorObservers.get(nativeEditorHandoff.current()!)?.close();
        return { ok: true, success: true, diagnostics: [] };
      } catch (error) {
        const message =
          error instanceof Error ? error.message : 'Project session is stale or unknown.';
        return {
          ok: false,
          success: false,
          diagnostics: [{ severity: 'error' as const, path: '/project.yaml', message }],
          error: message,
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.RESOLVE_PROJECT_ORIGINAL_ASSET_URL,
    (arguments_) => projectAssetIdentityArgumentsSchema.parse(arguments_),
    async (projectSessionId, assetId) => {
      await refreshNativeCandidateCapabilities(projectSessionId);
      return resolveProjectOriginalAssetUrl(activeProjectSessions, projectSessionId, assetId);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.READ_PROJECT_MASK_RASTER,
    (arguments_) => projectAssetIdentityArgumentsSchema.parse(arguments_),
    async (projectSessionId, assetId) => {
      await refreshNativeCandidateCapabilities(projectSessionId);
      return readProjectMaskRaster(activeProjectSessions, projectSessionId, assetId);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.GENERATE_PROJECT_AUDIO_VISEMES,
    (arguments_) => generateProjectAudioVisemesArgumentsSchema.parse(arguments_),
    async (projectSessionId, assetId, contentHash, workingSidecar) => {
      await refreshNativeCandidateCapabilities(projectSessionId);
      return generateProjectAudioVisemes(
        activeProjectSessions,
        projectSessionId,
        assetId,
        contentHash,
        workingSidecar,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.INSPECT_PROJECT_AUDIO_WAVEFORM,
    (arguments_) => projectAssetIdentityArgumentsSchema.parse(arguments_),
    async (projectSessionId, assetId) => {
      await refreshNativeCandidateCapabilities(projectSessionId);
      return inspectProjectAudioWaveform(activeProjectSessions, projectSessionId, assetId);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.READ_PROJECT_AUDIO_WAVEFORM_BYTES,
    (arguments_) => projectAudioWaveformBytesArgumentsSchema.parse(arguments_),
    async (projectSessionId, assetId, contentHash, sampleRate) => {
      await refreshNativeCandidateCapabilities(projectSessionId);
      return readProjectAudioWaveformBytes(
        activeProjectSessions,
        projectSessionId,
        assetId,
        contentHash,
        sampleRate,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.INSPECT_PROJECT_ASSET_METADATA,
    (arguments_) => projectAssetIdentityArgumentsSchema.parse(arguments_),
    async (projectSessionId, assetId) => {
      await refreshNativeCandidateCapabilities(projectSessionId);
      return assetMetadataInspectionService.inspect(projectSessionId, assetId);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.REQUEST_IMAGE_THUMBNAIL,
    (arguments_) => imageThumbnailArgumentsSchema.parse(arguments_),
    (request) => imageThumbnailService.request(request, 'interactive'),
  );

  guardedIpc.handle(
    IPC_CHANNELS.PREWARM_IMAGE_THUMBNAILS,
    (arguments_) => imageThumbnailPrewarmArgumentsSchema.parse(arguments_),
    (request) => imageThumbnailService.prewarm(request),
  );

  guardedIpc.handle(
    IPC_CHANNELS.CANCEL_IMAGE_THUMBNAIL_PREWARM,
    (arguments_) => cancelImageThumbnailPrewarmArgumentsSchema.parse(arguments_),
    (request) => imageThumbnailService.cancelPrewarm(request),
  );

  guardedIpc.handle(
    IPC_CHANNELS.CLEAR_EDITOR_CACHE,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => imageThumbnailService.clearEditorCache(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.INSPECT_VIDEO_CACHE,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    async () => {
      const preferences = await loadNovelTeaUserPreferences();
      const budgetBytes = normalizeVideoCachePreferences(preferences.videoCache).maxBytes;
      const projectRoot = activeProjectSessions.currentProjectRoot();
      if (!projectRoot) {
        return {
          ok: true as const,
          stats: {
            budgetBytes,
            totalBytes: 0,
            retainedBytes: 0,
            freedBytes: 0,
            leasedBytes: 0,
            inFlightBytes: 0,
            obsoleteBytes: 0,
            overshootBytes: 0,
            overshoot: false,
            totalEntries: 0,
            retainedEntries: 0,
            evictedEntries: 0,
            evictedObsoleteEntries: 0,
            protectedLeasedEntries: 0,
            protectedInFlightEntries: 0,
            deferredReclaimEntries: 0,
          },
        };
      }
      return inspectPreparedMediaCache({
        projectRoot,
        budgetBytes,
        protectedKeys: enginePreviewServer.activePreparedMediaKeys(),
      });
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.CLEAR_VIDEO_CACHE,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    async () => {
      const preferences = await loadNovelTeaUserPreferences();
      const budgetBytes = normalizeVideoCachePreferences(preferences.videoCache).maxBytes;
      const projectRoot = activeProjectSessions.currentProjectRoot();
      if (!projectRoot) {
        return {
          ok: true as const,
          stats: {
            budgetBytes,
            totalBytes: 0,
            retainedBytes: 0,
            freedBytes: 0,
            leasedBytes: 0,
            inFlightBytes: 0,
            obsoleteBytes: 0,
            overshootBytes: 0,
            overshoot: false,
            totalEntries: 0,
            retainedEntries: 0,
            evictedEntries: 0,
            evictedObsoleteEntries: 0,
            protectedLeasedEntries: 0,
            protectedInFlightEntries: 0,
            deferredReclaimEntries: 0,
          },
        };
      }
      const result = await clearPreparedMediaCache({
        projectRoot,
        budgetBytes,
        protectedKeys: enginePreviewServer.activePreparedMediaKeys(),
      });
      if (result.ok) videoQueue.invalidate();
      return result;
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.LIST_PROJECT_SOURCE_FILES,
    (arguments_) => listProjectSourceFilesArgumentsSchema.parse(arguments_),
    async (request: ListProjectSourceFilesRequest) => {
      await refreshNativeCandidateCapabilities(request.projectSessionId);
      return activeProjectSessions.listProjectSourceFiles(request);
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.PROJECT_SOURCE_USAGES,
    (arguments_) => projectSourceUsagesArgumentsSchema.parse(arguments_),
    (request: ProjectSourceUsageRequest) =>
      nativeEditorAdmission!.sourceUsages(request.projectSessionId, request.path),
  );

  guardedIpc.handle(
    IPC_CHANNELS.MUTATE_PROJECT_SOURCES,
    (arguments_) => mutateProjectSourcesArgumentsSchema.parse(arguments_),
    async (request: ProjectSourceStructuralRequest) => {
      try {
        return await nativeEditorAdmission!.mutateProjectSources(request);
      } catch (error) {
        return {
          ok: false,
          success: false,
          error: error instanceof Error ? error.message : 'Project source operation failed.',
        };
      }
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.READ_PROJECT_TEXT_SOURCES,
    (arguments_) => readProjectTextSourcesArgumentsSchema.parse(arguments_),
    (request: ReadProjectTextSourcesRequest) => activeProjectSessions.read(request),
  );

  guardedIpc.handle(
    IPC_CHANNELS.READ_ENGINE_SHADER_SOURCE,
    (arguments_) => readEngineShaderSourceArgumentsSchema.parse(arguments_),
    (sourceIdentity: string) => readEngineShaderSource(sourceIdentity),
  );

  const comfyUiProjectFilePath = (projectSessionId: string | null) =>
    projectSessionId
      ? path.join(activeProjectSessions.requireActiveProjectRoot(projectSessionId), 'project.yaml')
      : undefined;
  const requireComfyUiProjectFilePath = (projectSessionId: string | null) => {
    if (!projectSessionId)
      throw new Error('ComfyUI Project operation requires an active Project session.');
    return comfyUiProjectFilePath(projectSessionId)!;
  };

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_LOAD_USER_CONFIG,
    (arguments_) => noArgumentsSchema.parse(arguments_),
    () => loadComfyUiUserConfig(),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_SAVE_USER_CONFIG,
    (arguments_) => comfyUiUserConfigArgumentsSchema.parse(arguments_),
    (config) => saveComfyUiUserConfig(config),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_CHECK_CONNECTION,
    (arguments_) => comfyUiConfigArgumentsSchema.parse(arguments_),
    (config) => checkComfyUiConnection(config),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_GET_QUEUE,
    (arguments_) => comfyUiConfigArgumentsSchema.parse(arguments_),
    (config) => getComfyUiQueue(config),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_LIST_WORKFLOW_LIBRARY,
    (arguments_) => comfyUiListWorkflowLibraryArgumentsSchema.parse(arguments_),
    (projectSessionId, request) =>
      listComfyUiWorkflowLibrary({
        ...request,
        projectFilePath: comfyUiProjectFilePath(projectSessionId),
      }),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_COPY_WORKFLOW,
    (arguments_) => comfyUiCopyWorkflowArgumentsSchema.parse(arguments_),
    (projectSessionId, request) => {
      const requiresProject =
        request.targetSource === 'project' || request.workflowKey.startsWith('project:');
      return copyComfyUiWorkflow({
        ...request,
        projectFilePath: requiresProject
          ? requireComfyUiProjectFilePath(projectSessionId)
          : comfyUiProjectFilePath(projectSessionId),
      });
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_DELETE_WORKFLOW,
    (arguments_) => comfyUiDeleteWorkflowArgumentsSchema.parse(arguments_),
    (projectSessionId, request) =>
      deleteComfyUiWorkflow({
        ...request,
        projectFilePath: request.workflowKey.startsWith('project:')
          ? requireComfyUiProjectFilePath(projectSessionId)
          : comfyUiProjectFilePath(projectSessionId),
      }),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_RENAME_WORKFLOW,
    (arguments_) => comfyUiRenameWorkflowArgumentsSchema.parse(arguments_),
    (projectSessionId, request) =>
      renameComfyUiWorkflow({
        ...request,
        projectFilePath: request.workflowKey.startsWith('project:')
          ? requireComfyUiProjectFilePath(projectSessionId)
          : comfyUiProjectFilePath(projectSessionId),
      }),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_IMPORT_WORKFLOW_TO_LIBRARY,
    (arguments_) => comfyUiImportWorkflowArgumentsSchema.parse(arguments_),
    (request) => importComfyUiWorkflowToLibrary(request),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_REPAIR_WORKFLOW_IN_LIBRARY,
    (arguments_) => comfyUiRepairWorkflowArgumentsSchema.parse(arguments_),
    (projectSessionId, request) =>
      repairComfyUiWorkflowInLibrary({
        ...request,
        projectFilePath: request.workflowKey.startsWith('project:')
          ? requireComfyUiProjectFilePath(projectSessionId)
          : comfyUiProjectFilePath(projectSessionId),
      }),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_REVEAL_WORKFLOW,
    (arguments_) => comfyUiRevealWorkflowArgumentsSchema.parse(arguments_),
    (projectSessionId, workflowKey) =>
      revealComfyUiWorkflow(
        workflowKey,
        workflowKey.startsWith('project:')
          ? requireComfyUiProjectFilePath(projectSessionId)
          : comfyUiProjectFilePath(projectSessionId),
        { showItemInFolder: (itemPath) => shell.showItemInFolder(itemPath) },
      ),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_VERIFY_WORKFLOW_LIBRARY,
    (arguments_) => comfyUiVerifyWorkflowArgumentsSchema.parse(arguments_),
    (projectSessionId, request) =>
      verifyComfyUiWorkflowLibrary({
        ...request,
        projectFilePath: comfyUiProjectFilePath(projectSessionId),
      }),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_ANALYZE_WORKFLOW_IMPORT,
    (arguments_) => comfyUiAnalyzeWorkflowArgumentsSchema.parse(arguments_),
    (projectSessionId, request) =>
      analyzeComfyUiWorkflowImport({
        ...request,
        projectFilePath: comfyUiProjectFilePath(projectSessionId),
      }),
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_GENERATE_IMAGE,
    (arguments_) => comfyUiGenerateImageArgumentsSchema.parse(arguments_),
    (projectSessionId, config, request) => {
      const projectFilePath = requireComfyUiProjectFilePath(projectSessionId);
      return generateComfyUiImage(
        mainWindow,
        config,
        { ...request, projectFilePath },
        () => activeProjectSessions.isCurrent(projectSessionId),
        projectSessionId,
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_EDIT_IMAGE,
    (arguments_) => comfyUiEditImageArgumentsSchema.parse(arguments_),
    (projectSessionId, config, request) => {
      const projectFilePath = requireComfyUiProjectFilePath(projectSessionId);
      return editComfyUiImage(
        mainWindow,
        activeProjectSessions,
        projectSessionId,
        projectFilePath,
        config,
        request,
        () => activeProjectSessions.isCurrent(projectSessionId),
      );
    },
  );

  guardedIpc.handle(
    IPC_CHANNELS.COMFYUI_CANCEL_JOB,
    (arguments_) => comfyUiCancelJobArgumentsSchema.parse(arguments_),
    (projectSessionId, config) => {
      activeProjectSessions.requireActiveProjectRoot(projectSessionId);
      return cancelComfyUiJob(config, projectSessionId);
    },
  );

  const window = createWindow();
  if (process.argv.includes(FIELD_BENCHMARK_FLAG)) {
    void runPackagedFieldBenchmark(window, {
      setAcknowledgmentDelay: (milliseconds) => {
        fieldBenchmarkAcknowledgmentDelayMs = milliseconds;
      },
      patchCalls: () => fieldBenchmarkNativePatchCalls,
      graphCalls: () => fieldBenchmarkGraphCalls,
      rejectNextPatch: () => {
        fieldBenchmarkRejectNextPatch = true;
      },
    }).then((result) => {
      process.stdout.write(`${FIELD_BENCHMARK_PREFIX}${JSON.stringify(result)}\n`);
      // The parent deliberately kills the isolated process after this durable
      // acknowledgment witness; no graceful close or Save may intervene.
      if (result.success && process.env.NOVELTEA_FIELD_BENCHMARK_CRASH_PHASE === 'prepare') return;
      app.exit(result.success ? 0 : 1);
    });
  } else if (process.argv.includes(PACKAGE_SMOKE_FLAG)) {
    void runPackageSmoke(window, enginePreviewServer).then((result) => {
      process.stdout.write(`${PACKAGE_SMOKE_PREFIX}${JSON.stringify(result)}\n`);
      app.exit(result.success ? 0 : 1);
    });
  }

  app.on('activate', () => {
    if (BrowserWindow.getAllWindows().length === 0) {
      createWindow();
    }
  });
});

const drainNativeEditorQuit = createNativeEditorQuitDrain(
  async () => {
    const results = await Promise.allSettled([
      videoQueue.shutdown(),
      projectCandidateRepairs.revokeAll(),
      closeNativeEditorHandoff(),
    ]);
    for (const result of results)
      if (result.status === 'rejected')
        console.error('Failed to drain native Project shutdown:', result.reason);
  },
  () => app.quit(),
  (error) => console.error('Failed to drain native Project shutdown:', error),
);
app.on('before-quit', (event) => {
  if (!workingSourceExit.ready) {
    event.preventDefault();
    workingSourceExit.request(() => app.quit());
    return;
  }
  if (!drainNativeEditorQuit(event)) return;
  activeProjectSessions.dispose();
  void enginePreviewServer.stop();
});

app.on('window-all-closed', () => {
  if (process.platform !== 'darwin') {
    app.quit();
  }
});
