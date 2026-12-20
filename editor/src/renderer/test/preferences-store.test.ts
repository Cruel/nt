import { describe, it, expect, beforeEach, vi } from 'vite-plus/test';
import {
  initializeSharedPreferencesPersistence,
  selectEditorPreferencesAreDefaults,
  usePreferencesStore,
} from '@/stores/preferences-store';

describe('preferences-store', () => {
  beforeEach(() => {
    usePreferencesStore.getState().resetToDefaults();
    usePreferencesStore.getState().setLastProjectPath(null);
  });

  it('has default values', () => {
    const state = usePreferencesStore.getState();
    expect(state.theme).toBe('system');
    expect(state.language).toBe('system');
    expect(state.codeEditorTheme).toBe('noveltea');
    expect(state.restoreLastProjectOnStart).toBe(true);
    expect(state.showPreviewFpsCounter).toBe(false);
    expect(state.previewFpsCap).toBe(0);
    expect(state.previewRmlUiRasterSnap).toBe('all');
    expect(state.materialLibraryLivePreviews).toBe(true);
    expect(state.lastProjectPath).toBe(null);
    expect(state.defaultProjectDirectory).toBe(null);
    expect(state.terminal).toEqual({
      fontFamily: 'JetBrains Mono, monospace',
      fontSize: 13,
      lineHeight: 1,
      fallbackCwd: null,
      scrollback: 10_000,
      desktopNotifications: true,
    });
    expect(state.exportPreferences.defaultOutputDirectory).toBe('');
    expect(state.exportPreferences.selectedProfileIds).toEqual({});
    expect(state.exportPreferences.profileOutputDirectories).toEqual({});
    expect(state.exportPreferences.profileTemplateTokens).toEqual({});
    expect(state.exportPreferences.profileSigningProfileIds).toEqual({});
  });

  it('updates theme', () => {
    usePreferencesStore.getState().setTheme('dark');
    expect(usePreferencesStore.getState().theme).toBe('dark');
  });

  it('persists Problems filters independently and restores their defaults', async () => {
    expect(usePreferencesStore.getState().problemsSeverityFilters).toEqual({
      error: true,
      warning: true,
      info: false,
    });
    usePreferencesStore.getState().toggleProblemsSeverity('warning');
    usePreferencesStore.getState().toggleProblemsSeverity('info');
    const persisted = localStorage.getItem('noveltea-preferences')!;
    expect(JSON.parse(persisted).state.problemsSeverityFilters).toEqual({
      error: true,
      warning: false,
      info: true,
    });
    usePreferencesStore.getState().resetToDefaults();
    localStorage.setItem('noveltea-preferences', persisted);
    await usePreferencesStore.persist.rehydrate();
    expect(usePreferencesStore.getState().problemsSeverityFilters).toEqual({
      error: true,
      warning: false,
      info: true,
    });
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(false);
    usePreferencesStore.getState().resetToDefaults();
    expect(usePreferencesStore.getState().problemsSeverityFilters).toEqual({
      error: true,
      warning: true,
      info: false,
    });
  });

  it('normalizes viewport preferences and resets only their category', () => {
    const state = usePreferencesStore.getState();
    state.setTheme('dark');
    state.setWorldViewportStyle({ gizmoSize: 999, pickTolerance: -1, editableColor: 'invalid' });
    expect(usePreferencesStore.getState().worldViewportStyle).toMatchObject({
      gizmoSize: 200,
      pickTolerance: 0,
      editableColor: '#ff9d32',
    });
    expect(
      JSON.parse(localStorage.getItem('noveltea-preferences')!).state.worldViewportStyle,
    ).toBeUndefined();
    state.setCanvasViewportStyle({ gizmoSize: 60 });
    state.resetWorldViewportStyle();
    expect(usePreferencesStore.getState().canvasViewportStyle.gizmoSize).toBe(60);
    expect(usePreferencesStore.getState().worldViewportStyle.gizmoSize).toBe(80);
    expect(usePreferencesStore.getState().theme).toBe('dark');
  });

  it('restores viewport style and coalesces its durable writes', async () => {
    vi.mocked(window.noveltea.loadUserPreferences).mockResolvedValueOnce({
      worldViewportStyle: {
        gizmoOpacity: 0.5,
        outlineWidth: 99,
        readOnlyColor: '#ABCDEF',
        showHitRegions: true,
      },
    });
    const dispose = await initializeSharedPreferencesPersistence();
    const save = vi.mocked(window.noveltea.saveUserPreferences);
    save.mockClear();
    expect(usePreferencesStore.getState().worldViewportStyle).toMatchObject({
      gizmoOpacity: 0.5,
      outlineWidth: 10,
      readOnlyColor: '#abcdef',
    });
    expect(usePreferencesStore.getState().canvasViewportStyle).toEqual(
      usePreferencesStore.getState().worldViewportStyle,
    );
    expect(usePreferencesStore.getState().worldViewportStyle).not.toHaveProperty('showHitRegions');
    for (const gizmoSize of [85, 90, 100])
      usePreferencesStore.getState().setWorldViewportStyle({ gizmoSize });
    usePreferencesStore.getState().setCanvasViewportStyle({ gizmoSize: 60 });
    expect(save).not.toHaveBeenCalled();
    dispose();
    expect(save).toHaveBeenCalledTimes(1);
    expect(save).toHaveBeenCalledWith(
      expect.objectContaining({
        worldViewportStyle: expect.objectContaining({ gizmoSize: 100 }),
        canvasViewportStyle: expect.objectContaining({ gizmoSize: 60 }),
      }),
    );
  });

  it('migrates shared camera visibility and persists separate 2D and 3D flags', async () => {
    const load = vi.mocked(window.noveltea.loadUserPreferences);
    const save = vi.mocked(window.noveltea.saveUserPreferences);
    load.mockResolvedValueOnce({
      cameraPreview: { enabled: true, size: 40, edge: 'left', offset: 0.25 },
    });
    const dispose = await initializeSharedPreferencesPersistence();
    expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
      canvasEnabled: true,
      worldEnabled: true,
      size: 40,
      edge: 'left',
      offset: 0.25,
    });
    expect(usePreferencesStore.getState().cameraPreview).not.toHaveProperty('enabled');
    save.mockClear();
    usePreferencesStore.getState().setCameraPreview({ canvasEnabled: false });
    const saved = save.mock.calls.at(-1)![0];
    expect(saved.cameraPreview).toMatchObject({
      canvasEnabled: false,
      worldEnabled: true,
      size: 40,
      edge: 'left',
      offset: 0.25,
    });
    dispose();
    usePreferencesStore.getState().resetToDefaults();
    load.mockResolvedValueOnce(saved);
    const disposeReloaded = await initializeSharedPreferencesPersistence();
    expect(usePreferencesStore.getState().cameraPreview).toEqual(saved.cameraPreview);
    disposeReloaded();
  });

  it('detects defaults and resets all preferences without clearing the recent project', () => {
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(true);
    usePreferencesStore.getState().setTheme('dark');
    usePreferencesStore.getState().setEditorPreviewSplitSize('vertical', 45);
    usePreferencesStore.getState().setExportPreferences({
      profileOutputDirectories: { release: '/tmp/release' },
    });
    usePreferencesStore.getState().setLastProjectPath('/tmp/project.ntp');

    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(false);
    usePreferencesStore.getState().resetToDefaults();

    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(true);
    expect(usePreferencesStore.getState().lastProjectPath).toBe('/tmp/project.ntp');
  });

  it('updates language', () => {
    usePreferencesStore.getState().setLanguage('pseudo');
    expect(usePreferencesStore.getState().language).toBe('pseudo');
  });

  it('toggles restoring the last project on startup', () => {
    usePreferencesStore.getState().setRestoreLastProjectOnStart(false);
    expect(usePreferencesStore.getState().restoreLastProjectOnStart).toBe(false);
  });

  it('toggles the preview FPS counter', () => {
    usePreferencesStore.getState().setShowPreviewFpsCounter(true);
    expect(usePreferencesStore.getState().showPreviewFpsCounter).toBe(true);
  });

  it('stores the editor-wide Material library live-preview preference', () => {
    usePreferencesStore.getState().setMaterialLibraryLivePreviews(false);
    expect(usePreferencesStore.getState().materialLibraryLivePreviews).toBe(false);
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(false);
  });

  it('stores and normalizes the editor-wide preview FPS cap', () => {
    usePreferencesStore.getState().setPreviewFpsCap(59.9);
    expect(usePreferencesStore.getState().previewFpsCap).toBe(59);
    usePreferencesStore.getState().setPreviewFpsCap(5000);
    expect(usePreferencesStore.getState().previewFpsCap).toBe(1000);
    usePreferencesStore.getState().setPreviewFpsCap(-10);
    expect(usePreferencesStore.getState().previewFpsCap).toBe(0);
  });

  it('stores the editor-wide RmlUi raster snapping mode', () => {
    usePreferencesStore.getState().setPreviewRmlUiRasterSnap('text');
    expect(usePreferencesStore.getState().previewRmlUiRasterSnap).toBe('text');
  });

  it('updates the code editor theme', () => {
    usePreferencesStore.getState().setCodeEditorTheme('monokai');
    expect(usePreferencesStore.getState().codeEditorTheme).toBe('monokai');
  });

  it('updates the last project path', () => {
    usePreferencesStore.getState().setLastProjectPath('/tmp/project.ntp');
    expect(usePreferencesStore.getState().lastProjectPath).toBe('/tmp/project.ntp');
  });

  it('normalizes terminal preferences and resets them with editor settings', () => {
    usePreferencesStore.getState().setTerminalPreferences({
      fontFamily: 'Fira Code',
      fontSize: 99,
      lineHeight: 9,
      fallbackCwd: '/tmp/Terminal Work',
      scrollback: 1,
      desktopNotifications: false,
    });
    expect(usePreferencesStore.getState().terminal).toEqual({
      fontFamily: 'Fira Code',
      fontSize: 32,
      lineHeight: 3,
      fallbackCwd: '/tmp/Terminal Work',
      scrollback: 100,
      desktopNotifications: false,
    });
    usePreferencesStore.getState().resetToDefaults();
    expect(usePreferencesStore.getState().terminal.fontSize).toBe(13);
    expect(usePreferencesStore.getState().terminal.lineHeight).toBe(1);
    expect(usePreferencesStore.getState().terminal.scrollback).toBe(10_000);
    expect(usePreferencesStore.getState().terminal.desktopNotifications).toBe(true);
  });

  it('updates the default project directory', () => {
    usePreferencesStore.getState().setDefaultProjectDirectory('/tmp/NovelTea');
    expect(usePreferencesStore.getState().defaultProjectDirectory).toBe('/tmp/NovelTea');
    usePreferencesStore.getState().setDefaultProjectDirectory(null);
    expect(usePreferencesStore.getState().defaultProjectDirectory).toBe(null);
  });

  it('keeps ComfyUI preferences out of browser-local persistence', () => {
    usePreferencesStore.getState().setComfyUiConfig({
      enabled: true,
      serverUrl: 'https://comfy.example.test',
      requestTimeoutMs: 2345,
      connectionCheckIntervalMs: 6789,
      defaultWorkflows: { 'image.generate': 'shared-default' },
    });

    const persisted = JSON.parse(localStorage.getItem('noveltea-preferences')!);
    expect(persisted.state.comfyUiConfig).toBeUndefined();
  });

  it('keeps export preferences out of browser-local persistence', () => {
    usePreferencesStore.getState().setExportPreferences({
      defaultOutputDirectory: '/tmp/exports',
      profileTemplateTokens: { 'project-id:game::release': 'windows/build-1' },
      profileSigningProfileIds: { 'project-id:game::release': 'windows-release' },
    });
    expect(usePreferencesStore.getState().exportPreferences).toMatchObject({
      defaultOutputDirectory: '/tmp/exports',
      profileTemplateTokens: { 'project-id:game::release': 'windows/build-1' },
      profileSigningProfileIds: { 'project-id:game::release': 'windows-release' },
    });
    const persisted = JSON.parse(localStorage.getItem('noveltea-preferences')!);
    expect(persisted.state.exportPreferences).toBeUndefined();
  });

  it('does not duplicate durable user preferences in localStorage', () => {
    usePreferencesStore.getState().setTheme('dark');
    usePreferencesStore.getState().setPreviewFpsCap(30);
    usePreferencesStore.getState().setPreviewRmlUiRasterSnap('geometry');
    const stored = localStorage.getItem('noveltea-preferences');
    expect(stored).toBeTruthy();
    const parsed = JSON.parse(stored!);
    expect(parsed.state.theme).toBeUndefined();
    expect(parsed.state.previewFpsCap).toBeUndefined();
    expect(parsed.state.previewRmlUiRasterSnap).toBeUndefined();
  });

  it('persists Terminal preferences through the shared user-preference file', async () => {
    const dispose = await initializeSharedPreferencesPersistence();
    const save = window.noveltea.saveUserPreferences as ReturnType<typeof vi.fn>;
    save.mockClear();

    usePreferencesStore.getState().setTerminalPreferences({
      fontFamily: 'Iosevka, monospace',
      fontSize: 17,
      lineHeight: 1.25,
      fallbackCwd: '/tmp/Terminal Work',
      scrollback: 20000,
      desktopNotifications: false,
    });

    expect(save).toHaveBeenCalledWith(
      expect.objectContaining({
        terminal: {
          fontFamily: 'Iosevka, monospace',
          fontSize: 17,
          lineHeight: 1.25,
          fallbackCwd: '/tmp/Terminal Work',
          scrollback: 20000,
          desktopNotifications: false,
        },
      }),
    );
    dispose();
  });

  it('persists only editor-wide per-harness model preferences through shared config', async () => {
    const dispose = await initializeSharedPreferencesPersistence();
    const save = window.noveltea.saveUserPreferences as ReturnType<typeof vi.fn>;
    save.mockClear();

    usePreferencesStore.getState().setRepairHarness('opencode');
    usePreferencesStore.getState().setRepairModel('opencode', 'openai/gpt-6#high');
    usePreferencesStore.getState().setRepairModel('codex', 'gpt-6');
    expect(save).toHaveBeenLastCalledWith(
      expect.objectContaining({
        repair: {
          preferredHarness: 'opencode',
          modelByHarness: {
            claude: '',
            codex: 'gpt-6',
            opencode: 'openai/gpt-6#high',
          },
        },
      }),
    );
    const persisted = JSON.parse(localStorage.getItem('noveltea-preferences')!);
    expect(persisted.state.repair).toBeUndefined();
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(false);
    usePreferencesStore.getState().resetToDefaults();
    expect(usePreferencesStore.getState().repair).toEqual({
      preferredHarness: null,
      modelByHarness: { claude: '', codex: '', opencode: '' },
    });
    dispose();
  });

  it('keeps file persistence active when initialization is mounted again', async () => {
    const firstDispose = await initializeSharedPreferencesPersistence();
    firstDispose();
    const secondDispose = await initializeSharedPreferencesPersistence();
    const save = window.noveltea.saveUserPreferences as ReturnType<typeof vi.fn>;
    save.mockClear();

    usePreferencesStore.getState().setTheme('dark');

    expect(save).toHaveBeenCalledWith(expect.objectContaining({ theme: 'dark' }));
    secondDispose();
  });

  it('persists sparse hotkey overrides, strips invalid entries, syncs main, and resets cleanly', async () => {
    vi.mocked(window.noveltea.loadUserPreferences).mockResolvedValueOnce({
      hotkeys: {
        'file.saveAll': 'Mod+Alt+S',
        'viewport.toggleCameraPreview': 'C',
        'unknown.command': 'Mod+K',
        'viewport.cancel': 'X',
        'file.save': 'S',
      },
      cameraPreview: {
        canvasEnabled: true,
        worldEnabled: false,
        size: 35,
        edge: 'top',
        offset: 0.5,
        shortcut: 'g',
      },
    });
    const sync = vi.mocked(window.noveltea.syncHotkeyOverrides);
    const save = vi.mocked(window.noveltea.saveUserPreferences);
    sync.mockClear();
    save.mockClear();

    const dispose = await initializeSharedPreferencesPersistence();
    expect(usePreferencesStore.getState().hotkeys).toEqual({
      'file.saveAll': 'Mod+Alt+S',
      'viewport.toggleCameraPreview': 'C',
    });
    expect(usePreferencesStore.getState().cameraPreview).not.toHaveProperty('shortcut');
    expect(sync).toHaveBeenCalledWith({
      'file.saveAll': 'Mod+Alt+S',
      'viewport.toggleCameraPreview': 'C',
    });
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(false);

    usePreferencesStore.getState().setHotkeyOverride('view.toggleSidebar', null);
    expect(usePreferencesStore.getState().hotkeys).toEqual({
      'file.saveAll': 'Mod+Alt+S',
      'viewport.toggleCameraPreview': 'C',
      'view.toggleSidebar': null,
    });
    expect(sync).toHaveBeenLastCalledWith({
      'file.saveAll': 'Mod+Alt+S',
      'viewport.toggleCameraPreview': 'C',
      'view.toggleSidebar': null,
    });
    expect(save).toHaveBeenLastCalledWith(
      expect.objectContaining({
        hotkeys: {
          'file.saveAll': 'Mod+Alt+S',
          'viewport.toggleCameraPreview': 'C',
          'view.toggleSidebar': null,
        },
      }),
    );

    // Rejects invalid or non-rebindable overrides without mutating state.
    usePreferencesStore.getState().setHotkeyOverride('viewport.cancel', 'X');
    usePreferencesStore.getState().setHotkeyOverride('file.save', 'S');
    expect(usePreferencesStore.getState().hotkeys['viewport.cancel']).toBeUndefined();
    expect(usePreferencesStore.getState().hotkeys['file.save']).toBeUndefined();

    usePreferencesStore.getState().resetHotkeyOverride('file.saveAll');
    expect(usePreferencesStore.getState().hotkeys).toEqual({
      'viewport.toggleCameraPreview': 'C',
      'view.toggleSidebar': null,
    });

    // Setting a command back to its declared default removes the sparse override entry.
    usePreferencesStore.getState().setHotkeyOverride('viewport.toggleCameraPreview', 'P');
    usePreferencesStore.getState().setHotkeyOverride('file.saveAll', null);
    expect(usePreferencesStore.getState().hotkeys).toEqual({
      'view.toggleSidebar': null,
    });
    usePreferencesStore.getState().setHotkeyOverride('view.toggleSidebar', 'Mod+B');
    expect(usePreferencesStore.getState().hotkeys).toEqual({});

    usePreferencesStore.getState().setHotkeyOverride('file.saveAll', 'Mod+Alt+S');
    usePreferencesStore.getState().resetToDefaults();
    expect(usePreferencesStore.getState().hotkeys).toEqual({});
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(true);
    usePreferencesStore.getState().setHotkeyOverride('file.save', 'Mod+S');
    usePreferencesStore.getState().setHotkeyOverride('file.saveAll', null);
    expect(usePreferencesStore.getState().hotkeys).toEqual({});
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(true);
    expect(sync).toHaveBeenLastCalledWith({});
    dispose();
  });

  it('normalizes and persists videoCache disk budget preferences', async () => {
    vi.mocked(window.noveltea.loadUserPreferences).mockResolvedValueOnce({
      videoCache: { workingHeight: 720, maxBytes: 1024 },
    });
    const dispose = await initializeSharedPreferencesPersistence();
    const save = vi.mocked(window.noveltea.saveUserPreferences);
    save.mockClear();

    // Below-minimum persisted value clamps to 64 MiB.
    expect(usePreferencesStore.getState().videoCache).toEqual({
      workingHeight: 720,
      maxBytes: 64 * 1024 * 1024,
    });
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(false);

    usePreferencesStore.getState().setVideoCachePreferences({ maxBytes: 512 * 1024 * 1024 });
    expect(usePreferencesStore.getState().videoCache).toEqual({
      workingHeight: 720,
      maxBytes: 512 * 1024 * 1024,
    });
    expect(save).toHaveBeenLastCalledWith(
      expect.objectContaining({
        videoCache: { workingHeight: 720, maxBytes: 512 * 1024 * 1024 },
      }),
    );

    // Above-maximum value clamps to 64 GiB.
    usePreferencesStore.getState().setVideoCachePreferences({ maxBytes: 999 * 1024 * 1024 * 1024 });
    expect(usePreferencesStore.getState().videoCache).toEqual({
      workingHeight: 720,
      maxBytes: 65_536 * 1024 * 1024,
    });

    usePreferencesStore.getState().resetToDefaults();
    expect(usePreferencesStore.getState().videoCache).toEqual({
      workingHeight: 720,
      maxBytes: 2048 * 1024 * 1024,
    });
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(true);
    dispose();
  });

  it('normalizes and persists backgroundProcessing resource preset and pause state', async () => {
    vi.mocked(window.noveltea.loadUserPreferences).mockResolvedValueOnce({
      backgroundProcessing: { resourcePreset: 'low', paused: true },
    });
    const dispose = await initializeSharedPreferencesPersistence();
    const save = vi.mocked(window.noveltea.saveUserPreferences);
    save.mockClear();

    expect(usePreferencesStore.getState().backgroundProcessing).toEqual({
      resourcePreset: 'low',
      paused: true,
    });
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(false);

    usePreferencesStore
      .getState()
      .setBackgroundProcessingPreferences({ resourcePreset: 'maximum', paused: false });
    expect(usePreferencesStore.getState().backgroundProcessing).toEqual({
      resourcePreset: 'maximum',
      paused: false,
    });
    expect(save).toHaveBeenLastCalledWith(
      expect.objectContaining({
        backgroundProcessing: { resourcePreset: 'maximum', paused: false },
      }),
    );

    usePreferencesStore.getState().resetToDefaults();
    expect(usePreferencesStore.getState().backgroundProcessing).toEqual({
      resourcePreset: 'balanced',
      paused: false,
    });
    expect(selectEditorPreferencesAreDefaults(usePreferencesStore.getState())).toBe(true);
    dispose();
  });
});
