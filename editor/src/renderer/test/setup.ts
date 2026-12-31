import '@testing-library/jest-dom';
import { beforeEach, vi } from 'vite-plus/test';
import { DEFAULT_EDITOR_LANGUAGE, editorI18n, initEditorI18n } from '@/i18n';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { NOVELTEA_VERSION } from '../../shared/product-version';
import type { ReadProjectTextSourcesRequest } from '../../shared/project-text-sources';
import {
  emptyEditorProjectState,
  stripEditorProjectState,
} from '../../shared/project-schema/editor-project-state';

await initEditorI18n({ language: DEFAULT_EDITOR_LANGUAGE });

beforeEach(() => {
  void editorI18n.changeLanguage(DEFAULT_EDITOR_LANGUAGE);
});

if (!window.PointerEvent) {
  Object.defineProperty(window, 'PointerEvent', {
    value: MouseEvent,
    writable: true,
    configurable: true,
  });
}

// JSDOM does not provide ResizeObserver, but react-resizable-panels requires it to mount.
if (!window.ResizeObserver) {
  class ResizeObserverMock implements ResizeObserver {
    observe() {}
    unobserve() {}
    disconnect() {}
  }
  Object.defineProperty(window, 'ResizeObserver', {
    value: ResizeObserverMock,
    writable: true,
    configurable: true,
  });
  Object.defineProperty(globalThis, 'ResizeObserver', {
    value: ResizeObserverMock,
    writable: true,
    configurable: true,
  });
}

if (!HTMLElement.prototype.scrollIntoView) {
  Object.defineProperty(HTMLElement.prototype, 'scrollIntoView', {
    value: vi.fn(),
    writable: true,
    configurable: true,
  });
}

// CodeMirror measures text ranges during deferred layout. JSDOM has no layout
// engine, so expose the same empty geometry used for unlaid-out elements.
if (!Range.prototype.getClientRects) {
  Object.defineProperty(Range.prototype, 'getClientRects', {
    value: () => Object.assign([], { item: () => null }),
    configurable: true,
  });
}
if (!Range.prototype.getBoundingClientRect) {
  Object.defineProperty(Range.prototype, 'getBoundingClientRect', {
    value: () => new DOMRect(),
    configurable: true,
  });
}

Object.defineProperty(window, 'matchMedia', {
  value: vi.fn().mockImplementation((query: string) => ({
    matches: false,
    media: query,
    onchange: null,
    addEventListener: vi.fn(),
    removeEventListener: vi.fn(),
    addListener: vi.fn(),
    removeListener: vi.fn(),
    dispatchEvent: vi.fn(),
  })),
  writable: true,
  configurable: true,
});

Object.defineProperty(window, 'noveltea', {
  value: {
    getAppInfo: vi.fn().mockResolvedValue({
      version: NOVELTEA_VERSION,
      electronVersion: '42.0.0',
      platform: 'linux',
      arch: 'x64',
      packaged: false,
      frameless: false,
      nativeFrame: true,
      preferredSystemLanguages: ['en-US'],
      systemLocale: 'en-US',
    }),
    getDefaultProjectDirectory: vi.fn().mockResolvedValue('/home/test/Documents/NovelTea'),
    selectDirectory: vi.fn().mockResolvedValue('/home/test/Documents/NovelTea/custom-project'),
    validateDirectory: vi.fn().mockResolvedValue(true),
    selectProjectDirectory: vi.fn().mockResolvedValue('/mock/project'),
    selectPackageOutputPath: vi.fn().mockResolvedValue('/mock/project/export.ntpkg'),
    selectTemplateArchivePath: vi.fn().mockResolvedValue('/mock/template.tar.gz'),
    showItemInFolder: vi.fn().mockResolvedValue(undefined),
    previewExportedPackage: vi.fn().mockResolvedValue({
      ok: false,
      success: false,
      diagnostics: [
        {
          severity: 'warning',
          category: 'preview',
          path: '/mock/project/export.ntpkg',
          message: 'Package preview is not wired yet.',
        },
      ],
    }),
    openExternal: vi.fn().mockResolvedValue(undefined),
    zoomIn: vi.fn().mockResolvedValue(1.1),
    zoomOut: vi.fn().mockResolvedValue(0.9),
    resetZoom: vi.fn().mockResolvedValue(1),
    minimizeAppWindow: vi.fn().mockResolvedValue(undefined),
    toggleMaximizeAppWindow: vi.fn().mockResolvedValue(false),
    requestAppWindowExit: vi.fn().mockResolvedValue(undefined),
    completeAppWindowExit: vi.fn().mockResolvedValue(undefined),
    onAppWindowBeforeClose: vi.fn().mockReturnValue(() => {}),
    onEditorShortcut: vi.fn().mockReturnValue(() => {}),
    syncHotkeyOverrides: vi.fn().mockResolvedValue(undefined),
    setHotkeyRecording: vi.fn().mockResolvedValue(undefined),
    onNativeProjectValidation: vi.fn().mockReturnValue(() => {}),
    isAppWindowMaximized: vi.fn().mockResolvedValue(false),
    setNativeWindowFrame: vi.fn().mockImplementation((nativeFrame: boolean) =>
      Promise.resolve({
        version: NOVELTEA_VERSION,
        electronVersion: '42.0.0',
        platform: 'linux',
        arch: 'x64',
        packaged: false,
        frameless: !nativeFrame,
        nativeFrame,
        preferredSystemLanguages: ['en-US'],
        systemLocale: 'en-US',
      }),
    ),
    ensureTerminalState: vi.fn().mockResolvedValue({
      sessions: [
        {
          id: '00000000-0000-4000-8000-000000000001',
          label: 'Terminal 1',
          sequence: 1,
          status: 'running',
          commandState: 'unknown',
          currentCommandStartedAt: null,
          latestCommand: null,
          latestAttention: null,
          initialCwd: '/mock/project',
          lastKnownCwd: '/mock/project',
          createdAt: '2026-09-19T00:00:00.000Z',
          originProject: null,
          output: '',
          error: null,
          exitCode: null,
        },
      ],
      selectedSessionId: '00000000-0000-4000-8000-000000000001',
    }),
    createTerminalSession: vi.fn(),
    probeRepairHarnesses: vi.fn(),
    repairModelCatalog: vi.fn(),
    launchRepairHarness: vi.fn(),
    selectTerminalSession: vi.fn(),
    closeTerminalSession: vi.fn(),
    relaunchTerminalSession: vi.fn(),
    writeTerminal: vi.fn().mockResolvedValue(undefined),
    resizeTerminal: vi.fn().mockResolvedValue(undefined),
    showTerminalNotification: vi.fn().mockResolvedValue(true),
    onTerminalEvent: vi.fn().mockReturnValue(() => {}),
    onTerminalNotificationClick: vi.fn().mockReturnValue(() => {}),
    getEnginePreviewSession: vi.fn().mockResolvedValue({
      url: 'http://127.0.0.1:5000/?sessionToken=test-token',
      origin: 'http://127.0.0.1:5000',
      sessionToken: 'test-token',
    }),
    getBuiltinPreviewSession: vi.fn().mockResolvedValue({
      url: 'http://localhost:5000/?sessionToken=builtin-token&builtin=viewport-demo',
      origin: 'http://localhost:5000',
      sessionToken: 'builtin-token',
    }),
    reloadEnginePreview: vi.fn().mockResolvedValue({
      url: 'http://127.0.0.1:5001/?sessionToken=test-token-2',
      origin: 'http://127.0.0.1:5001',
      sessionToken: 'test-token-2',
    }),
    createProject: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      projectPath: '/home/test/Documents/NovelTea/new-project',
      projectFilePath: '/home/test/Documents/NovelTea/new-project/project.yaml',
    }),
    takePendingProjectImport: vi.fn().mockResolvedValue(null),
    completeProjectImport: vi.fn().mockResolvedValue({
      success: true,
      projectPath: '/home/test/Documents/NovelTea/imported-project',
      projectFilePath: '/home/test/Documents/NovelTea/imported-project/project.yaml',
    }),
    onProjectImportRequested: vi.fn().mockReturnValue(() => {}),
    openProject: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
      contentProject: stripEditorProjectState(createAuthoringProject()),
      savedContentProject: stripEditorProjectState(createAuthoringProject()),
      editorState: emptyEditorProjectState(),
      repairs: [],
      diagnostics: [],
    }),
    validateProject: vi.fn().mockResolvedValue({ ok: true, success: true, diagnostics: [] }),
    listProjectSourceFiles: vi.fn().mockResolvedValue({ files: [], folders: [] }),
    projectSourceUsages: vi.fn().mockResolvedValue({ usages: [] }),
    mutateProjectSources: vi.fn().mockResolvedValue({ ok: true, success: true, changedPaths: [] }),
    writeProjectSource: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      sourceId: 'source',
      contentHash: `sha256:${'a'.repeat(64)}`,
    }),
    readProjectTextSources: vi
      .fn()
      .mockImplementation(async (request: ReadProjectTextSourcesRequest) => ({
        entries: request.entries.map((entry) => ({
          status: 'unavailable' as const,
          readKey: entry.readKey,
          projectRelativePath: entry.projectRelativePath,
          expectedContentHash: entry.expectedContentHash,
          code: 'read-failed',
          boundaryCode: 'project-trust.source-revision-mismatch',
          message: 'Project text source is unavailable in the renderer test harness.',
        })),
      })),
    readEngineShaderSource: vi
      .fn()
      .mockImplementation(async (sourceIdentity: string) =>
        sourceIdentity === 'engine:/vs_quad.sc'
          ? '#include "bgfx_shader.sh"\nvoid main() { gl_Position = mul(u_modelViewProj, vec4(1.0)); }\n'
          : null,
      ),
    onNativeProjectTestProgress: vi.fn().mockReturnValue(() => {}),
    nativeProjectReleaseRuntime: vi.fn().mockResolvedValue(true),
    nativeProjectPrepareExport: vi.fn().mockResolvedValue({ status: 'cancelled' }),
    nativeProjectExportPackage: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      diagnostics: [],
      byteCount: 1,
    }),
    exportProjectToPlatform: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      cancelled: false,
      operationId: 'mock',
      diagnostics: [],
    }),
    onPlatformExportProgress: vi.fn().mockReturnValue(() => undefined),
    cancelPlatformExport: vi.fn().mockResolvedValue({ cancelled: true }),
    listPlayerTemplates: vi.fn().mockResolvedValue([]),
    inspectPlayerTemplate: vi.fn().mockResolvedValue(null),
    installPlayerTemplate: vi.fn().mockResolvedValue({ success: false, diagnostics: [] }),
    downloadPlayerTemplate: vi.fn().mockResolvedValue({ success: false, diagnostics: [] }),
    removePlayerTemplate: vi.fn().mockResolvedValue({ removed: false }),
    resolvePlayerTemplate: vi.fn().mockResolvedValue({ success: false, diagnostics: [] }),
    loadUserExportConfig: vi.fn().mockResolvedValue({
      format: 'noveltea.user-export-config',
      formatVersion: 1,
      toolchains: {},
      signingProfiles: [],
    }),
    saveUserExportConfig: vi.fn().mockImplementation(async (value) => value),
    loadUserPreferences: vi.fn().mockResolvedValue({}),
    saveUserPreferences: vi.fn().mockImplementation(async (value) => value),
    compileShaders: vi
      .fn()
      .mockResolvedValue({ ok: true, success: true, diagnostics: [], outputs: [] }),
    videoPreparationStatus: vi.fn().mockResolvedValue({ state: 'idle' }),
    nativeProjectStageRuntimeVideo: vi.fn().mockResolvedValue({ status: 'pending' }),
    videoPreparationSnapshot: vi.fn().mockResolvedValue({
      preset: 'balanced',
      paused: false,
      activeCount: 0,
      queuedCount: 0,
      cancelledCount: 0,
      failedCount: 0,
      readyCount: 0,
      aggregateProgress: null,
      tasks: [],
    }),
    cancelVideoPreparation: vi.fn().mockResolvedValue({ state: 'cancelled' }),
    resumeVideoPreparation: vi.fn().mockResolvedValue({ state: 'queued' }),
    retryVideoPreparation: vi.fn().mockResolvedValue({ state: 'queued' }),
    resumeCancelledVideoPreparations: vi.fn().mockResolvedValue({ resumed: 0 }),
    setBackgroundProcessingPaused: vi
      .fn()
      .mockImplementation(async (paused: boolean) => ({ resourcePreset: 'balanced', paused })),
    prepareVideoForExport: vi.fn().mockResolvedValue({
      ok: true,
      contentHash: '0'.repeat(64),
      videoBytes: 1024,
      alphaBytes: 0,
      totalBytes: 1024,
      width: 640,
      height: 360,
      endpointMs: 1000,
    }),
    inspectExportVideoCache: vi.fn().mockResolvedValue({ ok: true, entries: {} }),
    onVideoPreparationEvent: vi.fn().mockReturnValue(() => undefined),
    probeVideoTimeline: vi.fn().mockRejectedValue(new Error('No video timeline test fixture.')),
    saveProjectContent: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
      diagnostics: [],
    }),
    saveProjectEditorMetadata: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      diagnostics: [],
    }),
    saveProjectCopyAs: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      projectPath: '/mock/project-copy',
      projectFilePath: '/mock/project-copy/game.json',
      diagnostics: [],
    }),
    closeActiveProject: vi.fn().mockResolvedValue(undefined),
    importAssets: vi.fn().mockResolvedValue({ success: true, assets: [], diagnostics: [] }),
    reimportAsset: vi.fn().mockResolvedValue({ success: true, asset: null, diagnostics: [] }),
    auditProjectAssets: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      untrackedFiles: [],
      skippedUnstableFiles: [],
      diagnostics: [],
    }),
    importUntrackedProjectAssets: vi
      .fn()
      .mockResolvedValue({ ok: true, success: true, assets: [], diagnostics: [] }),
    organizeUntrackedProjectAsset: vi
      .fn()
      .mockResolvedValue({ ok: true, success: true, diagnostics: [] }),
    listProjectAttachmentFiles: vi.fn().mockResolvedValue({ files: [] }),
    importProjectAttachmentFiles: vi
      .fn()
      .mockResolvedValue({ paths: [], reused: [], canceled: true }),
    inspectProjectAttachmentFile: vi.fn().mockResolvedValue({ path: '', exists: false }),
    openProjectAttachmentFile: vi.fn().mockResolvedValue(undefined),
    trashProjectAssetFiles: vi
      .fn()
      .mockResolvedValue({ ok: true, success: true, moved: [], diagnostics: [] }),
    restoreProjectAssetFiles: vi
      .fn()
      .mockResolvedValue({ ok: true, success: true, restored: [], diagnostics: [] }),
    purgeProjectTrash: vi.fn().mockResolvedValue({ ok: true, success: true, diagnostics: [] }),
    startProjectWorkspaceWatcher: vi
      .fn()
      .mockResolvedValue({ ok: true, success: true, diagnostics: [] }),
    stopProjectWorkspaceWatcher: vi
      .fn()
      .mockResolvedValue({ ok: true, success: true, diagnostics: [] }),
    onProjectWorkspaceChanged: vi.fn().mockReturnValue(() => {}),
    nativeProjectImportWorkingSources: vi.fn().mockResolvedValue({
      result: {
        accepted: true,
        error: '',
        snapshot: { workingRevision: 0 },
        affectedRecords: [],
        diagnosticsAdded: [],
        diagnosticsRemoved: [],
      },
      warnings: [],
      textSources: {},
      pendingFields: {},
    }),
    observeRepairCandidate: vi.fn().mockResolvedValue(null),
    onRepairCandidateStatus: vi.fn().mockReturnValue(() => {}),
    readProjectMaskRaster: vi.fn().mockResolvedValue(null),
    generateProjectAudioVisemes: vi.fn().mockResolvedValue(null),
    inspectProjectAudioWaveform: vi.fn().mockResolvedValue({
      ok: true,
      url: 'noveltea-asset://source/session/audio',
      contentHash: `sha256:${'0'.repeat(64)}`,
      byteSize: 1,
      durationSeconds: null,
      channels: null,
    }),
    readProjectAudioWaveformBytes: vi.fn().mockResolvedValue(null),
    resolveProjectOriginalAssetUrl: vi.fn().mockResolvedValue({
      ok: true,
      url: 'noveltea-asset://source/session/logo',
      contentHash: `sha256:${'0'.repeat(64)}`,
      byteSize: 1,
    }),
    inspectProjectAssetMetadata: vi.fn().mockResolvedValue({
      ok: true,
      status: 'ready',
      kind: 'image',
      contentHash: `sha256:${'a'.repeat(64)}`,
      groups: [],
    }),
    requestImageThumbnail: vi.fn().mockResolvedValue({
      ok: true,
      url: 'noveltea-thumbnail://image/aa/'.concat('a'.repeat(64), '.webp'),
      cacheKey: 'a'.repeat(64),
      sourceRevision: `sha256:${'b'.repeat(64)}`,
      profile: 'list',
      width: 96,
      height: 72,
      cacheStatus: 'hit',
      sourceLimited: false,
      cacheEpoch: 0,
    }),
    prewarmImageThumbnails: vi.fn().mockResolvedValue({
      ok: true,
      accepted: 0,
      deduplicated: 0,
      rejected: 0,
    }),
    cancelImageThumbnailPrewarm: vi.fn().mockResolvedValue({ ok: true, canceled: 0 }),
    clearEditorCache: vi.fn().mockResolvedValue({ ok: true, cacheEpoch: 1 }),
    inspectVideoCache: vi.fn().mockResolvedValue({
      ok: true,
      stats: {
        budgetBytes: 2048 * 1024 * 1024,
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
    }),
    clearVideoCache: vi.fn().mockResolvedValue({
      ok: true,
      stats: {
        budgetBytes: 2048 * 1024 * 1024,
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
    }),
    onEditorCacheEpoch: vi.fn().mockImplementation((callback) => {
      (
        window as typeof window & {
          __novelteaEditorCacheEpochListener?: typeof callback;
        }
      ).__novelteaEditorCacheEpochListener = callback;
      return () => {};
    }),
    loadComfyUiUserConfig: vi.fn().mockResolvedValue({
      format: 'noveltea.comfyui-user-config',
      formatVersion: 1,
      serverUrl: 'http://127.0.0.1:8000',
      requestTimeoutMs: 15000,
      defaultWorkflows: {
        'image.generate': 'flux2-klein-text-to-image',
        'image.edit': 'flux2-klein-image-edit',
      },
    }),
    saveComfyUiUserConfig: vi.fn().mockImplementation(async (value) => value),
    checkComfyUiConnection: vi.fn().mockResolvedValue({
      state: 'ready',
      serverUrl: 'http://127.0.0.1:8000',
      checkedAt: 'now',
      message: 'ComfyUI ready',
      queueRemaining: 0,
    }),
    getComfyUiQueue: vi.fn().mockResolvedValue({
      promptId: null,
      workflowId: null,
      state: 'idle',
      queueRemaining: 0,
      currentNode: null,
      progressValue: null,
      progressMax: null,
      message: 'ComfyUI queue idle',
    }),
    listComfyUiWorkflowLibrary: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      diagnostics: [],
      entries: [],
      activeWorkflows: [],
      overriddenEntries: [],
      summary: {
        sources: [],
        totalCount: 0,
        activeCount: 0,
        overriddenCount: 0,
        invalidCount: 0,
        verifiedCount: 0,
        failedVerificationCount: 0,
      },
    }),
    copyComfyUiWorkflow: vi
      .fn()
      .mockResolvedValue({ ok: true, success: true, action: 'copied', diagnostics: [] }),
    deleteComfyUiWorkflow: vi
      .fn()
      .mockResolvedValue({ ok: true, success: true, deleted: [], diagnostics: [] }),
    renameComfyUiWorkflow: vi.fn().mockResolvedValue({ ok: true, success: true, diagnostics: [] }),
    importComfyUiWorkflowToLibrary: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      diagnostics: [],
      workflowKey: 'user:mock.manifest.json',
      workflowFile: 'mock.workflow.json',
      manifestFile: 'mock.manifest.json',
    }),
    repairComfyUiWorkflowInLibrary: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      diagnostics: [],
      workflowKey: 'user:mock.manifest.json',
      workflowFile: 'mock.workflow.json',
      manifestFile: 'mock.manifest.json',
    }),
    revealComfyUiWorkflow: vi.fn().mockResolvedValue(true),
    verifyComfyUiWorkflowLibrary: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      checkedAt: 'now',
      verified: [],
      failed: [],
      skipped: [],
      entries: [],
      diagnostics: [],
    }),
    analyzeComfyUiWorkflowImport: vi
      .fn()
      .mockResolvedValue({ ok: true, diagnostics: [], roleCandidates: {} }),
    generateComfyUiImage: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      promptId: 'prompt-1',
      diagnostics: [],
      assets: [
        {
          asset: {
            originalPath: 'comfyui:generated.png',
            originalName: 'generated.png',
            projectRelativePath: 'assets/generated/generated.png',
            kind: 'image',
            extension: '.png',
            mimeType: 'image/png',
            byteSize: 4,
            contentHash: 'sha256:mock',
            importedAt: 'now',
          },
          previewUrl: 'data:image/png;base64,bW9jaw==',
          absolutePath: '/mock/project/assets/generated/generated.png',
          projectRelativePath: 'assets/generated/generated.png',
          promptId: 'prompt-1',
          workflowId: 'flux2-klein-text-to-image',
          seed: 1,
          prompt: 'mock prompt',
          createdAt: 'now',
        },
      ],
    }),
    editComfyUiImage: vi.fn().mockResolvedValue({
      ok: true,
      success: true,
      promptId: 'prompt-2',
      diagnostics: [],
      assets: [
        {
          asset: {
            originalPath: 'comfyui:edit.png',
            originalName: 'edit.png',
            projectRelativePath: 'assets/generated/edit.png',
            kind: 'image',
            extension: '.png',
            mimeType: 'image/png',
            byteSize: 4,
            contentHash: 'sha256:mock-edit',
            importedAt: 'now',
          },
          previewUrl: 'data:image/png;base64,ZWRpdA==',
          absolutePath: '/mock/project/assets/generated/edit.png',
          projectRelativePath: 'assets/generated/edit.png',
          promptId: 'prompt-2',
          workflowId: 'flux2-klein-image-edit',
          seed: 2,
          prompt: 'edit prompt',
          createdAt: 'now',
        },
      ],
    }),
    cancelComfyUiJob: vi.fn().mockResolvedValue({ ok: true, success: true }),
    onComfyUiProgress: vi.fn().mockReturnValue(() => {}),
  },
  writable: true,
  configurable: true,
});
