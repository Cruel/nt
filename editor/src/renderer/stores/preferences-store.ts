import { create } from 'zustand';
import { persist } from 'zustand/middleware';
import type { CodeEditorThemeId } from '@/components/source/source-editor-theme-types';
import type { EditorLanguage } from '@/i18n';
import type { ComfyUiConfig } from '../../shared/comfyui';
import { defaultComfyUiConfig, normalizeComfyUiConfig } from '../../shared/comfyui';
import {
  DEFAULT_PREVIEW_DISPLAY_PREFERENCE,
  normalizePreviewDisplayPreference,
  type PreviewDisplayPreference,
} from '../../shared/preview-display';
import {
  normalizeEditorPreviewLayoutPreference,
  type EditorPreviewLayoutPreference,
} from '@/components/editor-preview-layout';
import {
  defaultWorldViewportStyle,
  normalizeWorldViewportStyle,
  type WorldViewportStyle,
  normalizeRmlUiRasterSnapMode,
  type RmlUiRasterSnapMode,
} from '../../shared/preview-protocol';
import {
  DEFAULT_CAMERA_PREVIEW,
  normalizeCameraPreview,
  type CameraPreviewPreferences,
} from '../../shared/camera-preview-preferences';
import {
  isDefaultEditorHotkeyBinding,
  normalizeEditorHotkeyOverrides,
  validateEditorHotkeyBinding,
  type EditorHotkeyId,
  type EditorHotkeyOverrides,
} from '../../shared/editor-hotkeys';
import type { HotkeyChord } from '@tanstack/hotkeys';
import type { NovelTeaUserPreferences } from '../../shared/user-config';
import {
  DEFAULT_TERMINAL_PREFERENCES,
  normalizeTerminalPreferences,
  type TerminalPreferences,
} from '../../shared/terminal-preferences';
import {
  DEFAULT_REPAIR_PREFERENCES,
  normalizeRepairPreferences,
  validRepairModelId,
  type RepairHarness,
  type RepairPreferences,
} from '../../shared/repair-harness';
import {
  DEFAULT_BACKGROUND_PROCESSING_PREFERENCES,
  normalizeBackgroundProcessingPreferences,
  type BackgroundProcessingPreferences,
} from '../../shared/background-processing';
import {
  DEFAULT_VIDEO_CACHE_PREFERENCES,
  normalizeVideoCachePreferences,
  type VideoCachePreferences,
} from '../../shared/video-cache-preferences';

export type Theme = 'system' | 'light' | 'dark';
export type ProblemsSeverityFilters = Record<'error' | 'warning' | 'info', boolean>;
export const DEFAULT_PROBLEMS_SEVERITY_FILTERS: ProblemsSeverityFilters = {
  error: true,
  warning: true,
  info: false,
};

export interface ExportPreferences {
  defaultOutputDirectory: string;
  selectedProfileIds: Record<string, string>;
  profileOutputDirectories: Record<string, string>;
  profileTemplateTokens: Record<string, string>;
  profileSigningProfileIds: Record<string, string>;
}

export const DEFAULT_EXPORT_PREFERENCES: ExportPreferences = {
  defaultOutputDirectory: '',
  selectedProfileIds: {},
  profileOutputDirectories: {},
  profileTemplateTokens: {},
  profileSigningProfileIds: {},
};

// Only the current project-ID / provisional-project-path representation is
// readable. Historical bare filesystem keys are discarded, not migrated.
const exportProjectKeyPattern = /^(?:project-id:[^:]+|project-path:.+)$/u;
const exportProfileKeyPattern = /^(?:project-id:[^:]+|project-path:.+)::[^:]+$/u;

function currentExportKeys(
  entries: Record<string, string> | undefined,
  pattern: RegExp,
): Record<string, string> {
  return Object.fromEntries(
    Object.entries(entries ?? {}).filter(
      ([key, value]) => pattern.test(key) && typeof value === 'string',
    ),
  );
}

export function normalizeExportPreferences(
  value: Partial<ExportPreferences> | null | undefined,
): ExportPreferences {
  return {
    ...DEFAULT_EXPORT_PREFERENCES,
    ...value,
    selectedProfileIds: currentExportKeys(value?.selectedProfileIds, exportProjectKeyPattern),
    profileOutputDirectories: currentExportKeys(
      value?.profileOutputDirectories,
      exportProfileKeyPattern,
    ),
    profileTemplateTokens: currentExportKeys(value?.profileTemplateTokens, exportProfileKeyPattern),
    profileSigningProfileIds: currentExportKeys(
      value?.profileSigningProfileIds,
      exportProfileKeyPattern,
    ),
  };
}

export function normalizePreviewFpsCap(value: number) {
  return Number.isFinite(value) ? Math.min(1000, Math.max(0, Math.trunc(value))) : 0;
}

export interface EditorPreviewSplitSizes {
  vertical: number | null;
  horizontal: number | null;
}

export const DEFAULT_EDITOR_PREVIEW_SPLIT_SIZES: EditorPreviewSplitSizes = {
  vertical: null,
  horizontal: null,
};

export function normalizeEditorPreviewSplitSizes(
  value: Partial<EditorPreviewSplitSizes> | null | undefined,
): EditorPreviewSplitSizes {
  const normalize = (size: unknown) =>
    typeof size === 'number' && Number.isFinite(size) && size > 0 && size < 100 ? size : null;
  return {
    vertical: normalize(value?.vertical),
    horizontal: normalize(value?.horizontal),
  };
}

type EditorLocalComfyUiPreferences = Pick<ComfyUiConfig, 'enabled' | 'connectionCheckIntervalMs'>;

function editorLocalComfyUiPreferences(config: ComfyUiConfig): EditorLocalComfyUiPreferences {
  return {
    enabled: config.enabled,
    connectionCheckIntervalMs: config.connectionCheckIntervalMs,
  };
}

function sharedPreferencesSnapshot(state: ResettableEditorPreferences): NovelTeaUserPreferences {
  return {
    theme: state.theme,
    language: state.language,
    codeEditorTheme: state.codeEditorTheme,
    developerMode: state.developerMode,
    restoreLastProjectOnStart: state.restoreLastProjectOnStart,
    showPreviewFpsCounter: state.showPreviewFpsCounter,
    showEmptyRmlUiContexts: state.showEmptyRmlUiContexts,
    previewFpsCap: state.previewFpsCap,
    previewRmlUiRasterSnap: state.previewRmlUiRasterSnap,
    worldViewportStyle: state.worldViewportStyle,
    canvasViewportStyle: state.canvasViewportStyle,
    cameraPreview: state.cameraPreview,
    hotkeys: state.hotkeys,
    defaultProjectDirectory: state.defaultProjectDirectory,
    comfyUi: editorLocalComfyUiPreferences(state.comfyUiConfig),
    previewDisplay: state.previewDisplay,
    editorPreviewLayout: state.editorPreviewLayout,
    showCategorizedEditorHeaders: state.showCategorizedEditorHeaders,
    materialLibraryLivePreviews: state.materialLibraryLivePreviews,
    terminal: state.terminal,
    repair: state.repair,
    exportPreferences: state.exportPreferences,
    videoCache: state.videoCache,
    backgroundProcessing: state.backgroundProcessing,
  };
}

function sharedPreferencesState(
  persisted: NovelTeaUserPreferences,
  current: PreferencesState,
): Partial<PreferencesState> {
  const comfyUi =
    persisted.comfyUi && typeof persisted.comfyUi === 'object'
      ? (persisted.comfyUi as Partial<EditorLocalComfyUiPreferences>)
      : {};
  const candidate = persisted as Partial<ResettableEditorPreferences>;
  return {
    ...(candidate.theme === 'system' || candidate.theme === 'light' || candidate.theme === 'dark'
      ? { theme: candidate.theme }
      : {}),
    ...(typeof candidate.language === 'string' ? { language: candidate.language } : {}),
    ...(typeof candidate.codeEditorTheme === 'string'
      ? { codeEditorTheme: candidate.codeEditorTheme }
      : {}),
    ...(typeof candidate.developerMode === 'boolean'
      ? { developerMode: candidate.developerMode }
      : {}),
    ...(typeof candidate.restoreLastProjectOnStart === 'boolean'
      ? { restoreLastProjectOnStart: candidate.restoreLastProjectOnStart }
      : {}),
    ...(typeof candidate.showPreviewFpsCounter === 'boolean'
      ? { showPreviewFpsCounter: candidate.showPreviewFpsCounter }
      : {}),
    ...(typeof candidate.showEmptyRmlUiContexts === 'boolean'
      ? { showEmptyRmlUiContexts: candidate.showEmptyRmlUiContexts }
      : {}),
    previewFpsCap: normalizePreviewFpsCap(Number(candidate.previewFpsCap ?? current.previewFpsCap)),
    previewRmlUiRasterSnap: normalizeRmlUiRasterSnapMode(
      candidate.previewRmlUiRasterSnap ?? current.previewRmlUiRasterSnap,
    ),
    cameraPreview: normalizeCameraPreview(candidate.cameraPreview),
    hotkeys: normalizeEditorHotkeyOverrides(candidate.hotkeys),
    worldViewportStyle: normalizeWorldViewportStyle(candidate.worldViewportStyle),
    canvasViewportStyle: normalizeWorldViewportStyle(
      candidate.canvasViewportStyle ?? candidate.worldViewportStyle,
    ),
    ...(candidate.defaultProjectDirectory === null ||
    typeof candidate.defaultProjectDirectory === 'string'
      ? { defaultProjectDirectory: candidate.defaultProjectDirectory }
      : {}),
    comfyUiConfig: normalizeComfyUiConfig({
      ...current.comfyUiConfig,
      ...(typeof comfyUi.enabled === 'boolean' ? { enabled: comfyUi.enabled } : {}),
      ...(typeof comfyUi.connectionCheckIntervalMs === 'number'
        ? { connectionCheckIntervalMs: comfyUi.connectionCheckIntervalMs }
        : {}),
    }),
    previewDisplay: normalizePreviewDisplayPreference(
      candidate.previewDisplay ?? current.previewDisplay,
    ),
    editorPreviewLayout: normalizeEditorPreviewLayoutPreference(
      candidate.editorPreviewLayout ?? current.editorPreviewLayout,
    ),
    ...(typeof candidate.showCategorizedEditorHeaders === 'boolean'
      ? { showCategorizedEditorHeaders: candidate.showCategorizedEditorHeaders }
      : {}),
    ...(typeof candidate.materialLibraryLivePreviews === 'boolean'
      ? { materialLibraryLivePreviews: candidate.materialLibraryLivePreviews }
      : {}),
    terminal: normalizeTerminalPreferences(candidate.terminal ?? current.terminal),
    repair: normalizeRepairPreferences(candidate.repair ?? current.repair),
    exportPreferences: normalizeExportPreferences(
      candidate.exportPreferences ?? current.exportPreferences,
    ),
    videoCache: normalizeVideoCachePreferences(candidate.videoCache ?? current.videoCache),
    backgroundProcessing: normalizeBackgroundProcessingPreferences(
      candidate.backgroundProcessing ?? current.backgroundProcessing,
    ),
  };
}

export interface ResettableEditorPreferences {
  theme: Theme;
  language: EditorLanguage;
  codeEditorTheme: CodeEditorThemeId;
  developerMode: boolean;
  restoreLastProjectOnStart: boolean;
  showPreviewFpsCounter: boolean;
  showEmptyRmlUiContexts: boolean;
  previewFpsCap: number;
  previewRmlUiRasterSnap: RmlUiRasterSnapMode;
  worldViewportStyle: WorldViewportStyle;
  canvasViewportStyle: WorldViewportStyle;
  cameraPreview: CameraPreviewPreferences;
  hotkeys: EditorHotkeyOverrides;
  defaultProjectDirectory: string | null;
  comfyUiConfig: ComfyUiConfig;
  previewDisplay: PreviewDisplayPreference;
  editorPreviewLayout: EditorPreviewLayoutPreference;
  showCategorizedEditorHeaders: boolean;
  materialLibraryLivePreviews: boolean;
  editorPreviewSplitSizes: EditorPreviewSplitSizes;
  problemsSeverityFilters: ProblemsSeverityFilters;
  terminal: TerminalPreferences;
  repair: RepairPreferences;
  exportPreferences: ExportPreferences;
  videoCache: VideoCachePreferences;
  backgroundProcessing: BackgroundProcessingPreferences;
}

interface PreferencesState extends ResettableEditorPreferences {
  lastProjectPath: string | null;
  categorizedEditorSidebarCollapsed: boolean;
  setCameraPreview: (patch: Partial<CameraPreviewPreferences>) => void;
  setHotkeyOverride: (id: EditorHotkeyId, binding: HotkeyChord | null) => void;
  setHotkeyOverrides: (overrides: EditorHotkeyOverrides) => void;
  resetHotkeyOverride: (id: EditorHotkeyId) => void;
  resetAllHotkeys: () => void;
  setTheme: (theme: Theme) => void;
  toggleProblemsSeverity: (severity: keyof ProblemsSeverityFilters) => void;
  setLanguage: (language: EditorLanguage) => void;
  setCodeEditorTheme: (theme: CodeEditorThemeId) => void;
  setDeveloperMode: (enabled: boolean) => void;
  setRestoreLastProjectOnStart: (restore: boolean) => void;
  setShowPreviewFpsCounter: (show: boolean) => void;
  setShowEmptyRmlUiContexts: (show: boolean) => void;
  setPreviewFpsCap: (cap: number) => void;
  setPreviewRmlUiRasterSnap: (mode: RmlUiRasterSnapMode) => void;
  setWorldViewportStyle: (patch: Partial<WorldViewportStyle>) => void;
  resetWorldViewportStyle: () => void;
  setCanvasViewportStyle: (patch: Partial<WorldViewportStyle>) => void;
  resetCanvasViewportStyle: () => void;
  setLastProjectPath: (projectPath: string | null) => void;
  setCategorizedEditorSidebarCollapsed: (collapsed: boolean) => void;
  setDefaultProjectDirectory: (projectDirectory: string | null) => void;
  setComfyUiConfig: (patch: Partial<ComfyUiConfig>) => void;
  setPreviewDisplay: (preference: PreviewDisplayPreference) => void;
  setEditorPreviewLayout: (preference: EditorPreviewLayoutPreference) => void;
  setShowCategorizedEditorHeaders: (show: boolean) => void;
  setMaterialLibraryLivePreviews: (enabled: boolean) => void;
  setEditorPreviewSplitSize: (
    orientation: keyof EditorPreviewSplitSizes,
    previewSize: number,
  ) => void;
  setTerminalPreferences: (patch: Partial<TerminalPreferences>) => void;
  setRepairHarness: (harness: RepairHarness) => void;
  setRepairModel: (harness: RepairHarness, model: string) => void;
  setExportPreferences: (patch: Partial<ExportPreferences>) => void;
  setVideoCachePreferences: (patch: Partial<VideoCachePreferences>) => void;
  setBackgroundProcessingPreferences: (patch: Partial<BackgroundProcessingPreferences>) => void;
  resetToDefaults: () => void;
}

export function createDefaultEditorPreferences(): ResettableEditorPreferences {
  return {
    theme: 'system',
    language: 'system',
    codeEditorTheme: 'noveltea',
    developerMode: false,
    restoreLastProjectOnStart: true,
    showPreviewFpsCounter: false,
    showEmptyRmlUiContexts: false,
    previewFpsCap: 0,
    previewRmlUiRasterSnap: 'all',
    worldViewportStyle: defaultWorldViewportStyle(),
    canvasViewportStyle: defaultWorldViewportStyle(),
    cameraPreview: { ...DEFAULT_CAMERA_PREVIEW },
    hotkeys: {},
    defaultProjectDirectory: null,
    comfyUiConfig: defaultComfyUiConfig(),
    previewDisplay: { ...DEFAULT_PREVIEW_DISPLAY_PREFERENCE },
    editorPreviewLayout: 'automatic',
    showCategorizedEditorHeaders: true,
    materialLibraryLivePreviews: true,
    editorPreviewSplitSizes: { ...DEFAULT_EDITOR_PREVIEW_SPLIT_SIZES },
    problemsSeverityFilters: { ...DEFAULT_PROBLEMS_SEVERITY_FILTERS },
    terminal: { ...DEFAULT_TERMINAL_PREFERENCES },
    repair: normalizeRepairPreferences(DEFAULT_REPAIR_PREFERENCES),
    exportPreferences: normalizeExportPreferences(DEFAULT_EXPORT_PREFERENCES),
    videoCache: { ...DEFAULT_VIDEO_CACHE_PREFERENCES },
    backgroundProcessing: { ...DEFAULT_BACKGROUND_PROCESSING_PREFERENCES },
  };
}

export function selectEditorPreferencesAreDefaults(state: ResettableEditorPreferences): boolean {
  const defaults = createDefaultEditorPreferences();
  return (
    state.theme === defaults.theme &&
    state.language === defaults.language &&
    state.codeEditorTheme === defaults.codeEditorTheme &&
    state.developerMode === defaults.developerMode &&
    state.restoreLastProjectOnStart === defaults.restoreLastProjectOnStart &&
    state.showPreviewFpsCounter === defaults.showPreviewFpsCounter &&
    state.showEmptyRmlUiContexts === defaults.showEmptyRmlUiContexts &&
    state.previewFpsCap === defaults.previewFpsCap &&
    state.previewRmlUiRasterSnap === defaults.previewRmlUiRasterSnap &&
    JSON.stringify(state.worldViewportStyle) === JSON.stringify(defaults.worldViewportStyle) &&
    JSON.stringify(state.canvasViewportStyle) === JSON.stringify(defaults.canvasViewportStyle) &&
    JSON.stringify(state.cameraPreview) === JSON.stringify(defaults.cameraPreview) &&
    Object.keys(state.hotkeys).length === 0 &&
    state.defaultProjectDirectory === defaults.defaultProjectDirectory &&
    state.editorPreviewLayout === defaults.editorPreviewLayout &&
    state.showCategorizedEditorHeaders === defaults.showCategorizedEditorHeaders &&
    state.materialLibraryLivePreviews === defaults.materialLibraryLivePreviews &&
    JSON.stringify(state.comfyUiConfig) === JSON.stringify(defaults.comfyUiConfig) &&
    JSON.stringify(state.previewDisplay) === JSON.stringify(defaults.previewDisplay) &&
    JSON.stringify(state.editorPreviewSplitSizes) ===
      JSON.stringify(defaults.editorPreviewSplitSizes) &&
    JSON.stringify(state.problemsSeverityFilters) ===
      JSON.stringify(defaults.problemsSeverityFilters) &&
    JSON.stringify(state.terminal) === JSON.stringify(defaults.terminal) &&
    JSON.stringify(state.repair) === JSON.stringify(defaults.repair) &&
    JSON.stringify(state.exportPreferences) === JSON.stringify(defaults.exportPreferences) &&
    JSON.stringify(state.videoCache) === JSON.stringify(defaults.videoCache) &&
    JSON.stringify(state.backgroundProcessing) === JSON.stringify(defaults.backgroundProcessing)
  );
}

export const usePreferencesStore = create<PreferencesState>()(
  persist(
    (set) => ({
      ...createDefaultEditorPreferences(),
      lastProjectPath: null,
      categorizedEditorSidebarCollapsed: false,
      setTheme: (theme) => set({ theme }),
      toggleProblemsSeverity: (severity) =>
        set((state) => ({
          problemsSeverityFilters: {
            ...state.problemsSeverityFilters,
            [severity]: !state.problemsSeverityFilters[severity],
          },
        })),
      setLanguage: (language) => set({ language }),
      setCodeEditorTheme: (codeEditorTheme) => set({ codeEditorTheme }),
      setDeveloperMode: (developerMode) => set({ developerMode }),
      setRestoreLastProjectOnStart: (restore) => set({ restoreLastProjectOnStart: restore }),
      setShowPreviewFpsCounter: (show) => set({ showPreviewFpsCounter: show }),
      setShowEmptyRmlUiContexts: (show) => set({ showEmptyRmlUiContexts: show }),
      setPreviewFpsCap: (previewFpsCap) =>
        set({ previewFpsCap: normalizePreviewFpsCap(previewFpsCap) }),
      setPreviewRmlUiRasterSnap: (previewRmlUiRasterSnap) =>
        set({ previewRmlUiRasterSnap: normalizeRmlUiRasterSnapMode(previewRmlUiRasterSnap) }),
      setCameraPreview: (patch) =>
        set((state) => ({
          cameraPreview: normalizeCameraPreview({ ...state.cameraPreview, ...patch }),
        })),
      setHotkeyOverride: (id, binding) => {
        if (!validateEditorHotkeyBinding(id, binding).valid) return;
        set((state) => {
          if (isDefaultEditorHotkeyBinding(id, binding)) {
            if (!Object.hasOwn(state.hotkeys, id)) return state;
            const next = { ...state.hotkeys };
            delete next[id];
            return { hotkeys: next };
          }
          return {
            hotkeys: {
              ...state.hotkeys,
              [id]: binding,
            },
          };
        });
      },
      setHotkeyOverrides: (overrides) =>
        set({ hotkeys: normalizeEditorHotkeyOverrides(overrides) }),
      resetHotkeyOverride: (id) =>
        set((state) => {
          if (!Object.hasOwn(state.hotkeys, id)) return state;
          const next = { ...state.hotkeys };
          delete next[id];
          return { hotkeys: next };
        }),
      resetAllHotkeys: () => set({ hotkeys: {} }),
      setWorldViewportStyle: (patch) =>
        set((state) => ({
          worldViewportStyle: normalizeWorldViewportStyle({
            ...state.worldViewportStyle,
            ...patch,
          }),
        })),
      resetWorldViewportStyle: () => set({ worldViewportStyle: defaultWorldViewportStyle() }),
      setCanvasViewportStyle: (patch) =>
        set((state) => ({
          canvasViewportStyle: normalizeWorldViewportStyle({
            ...state.canvasViewportStyle,
            ...patch,
          }),
        })),
      resetCanvasViewportStyle: () => set({ canvasViewportStyle: defaultWorldViewportStyle() }),
      setLastProjectPath: (lastProjectPath) => set({ lastProjectPath }),
      setCategorizedEditorSidebarCollapsed: (categorizedEditorSidebarCollapsed) =>
        set({ categorizedEditorSidebarCollapsed }),
      setDefaultProjectDirectory: (defaultProjectDirectory) => set({ defaultProjectDirectory }),
      setComfyUiConfig: (patch) =>
        set((state) => ({
          comfyUiConfig: normalizeComfyUiConfig({
            ...state.comfyUiConfig,
            ...patch,
          }),
        })),
      setPreviewDisplay: (previewDisplay) =>
        set({ previewDisplay: normalizePreviewDisplayPreference(previewDisplay) }),
      setEditorPreviewLayout: (editorPreviewLayout) =>
        set({ editorPreviewLayout: normalizeEditorPreviewLayoutPreference(editorPreviewLayout) }),
      setShowCategorizedEditorHeaders: (showCategorizedEditorHeaders) =>
        set({ showCategorizedEditorHeaders }),
      setMaterialLibraryLivePreviews: (materialLibraryLivePreviews) =>
        set({ materialLibraryLivePreviews }),
      setEditorPreviewSplitSize: (orientation, previewSize) =>
        set((state) => ({
          editorPreviewSplitSizes: normalizeEditorPreviewSplitSizes({
            ...state.editorPreviewSplitSizes,
            [orientation]: previewSize,
          }),
        })),
      setTerminalPreferences: (patch) =>
        set((state) => ({
          terminal: normalizeTerminalPreferences({ ...state.terminal, ...patch }),
        })),
      setRepairHarness: (preferredHarness) =>
        set((state) => ({ repair: { ...state.repair, preferredHarness } })),
      setRepairModel: (harness, model) => {
        if (model !== '' && !validRepairModelId(model)) return;
        set((state) => ({
          repair: {
            ...state.repair,
            modelByHarness: { ...state.repair.modelByHarness, [harness]: model },
          },
        }));
      },
      setExportPreferences: (patch) =>
        set((state) => ({
          exportPreferences: normalizeExportPreferences({
            ...state.exportPreferences,
            ...patch,
          }),
        })),
      setVideoCachePreferences: (patch) =>
        set((state) => ({
          videoCache: normalizeVideoCachePreferences({
            ...state.videoCache,
            ...patch,
          }),
        })),
      setBackgroundProcessingPreferences: (patch) =>
        set((state) => ({
          backgroundProcessing: normalizeBackgroundProcessingPreferences({
            ...state.backgroundProcessing,
            ...patch,
          }),
        })),
      resetToDefaults: () => set(createDefaultEditorPreferences()),
    }),
    {
      name: 'noveltea-preferences',
      partialize: (state) => ({
        lastProjectPath: state.lastProjectPath,
        categorizedEditorSidebarCollapsed: state.categorizedEditorSidebarCollapsed,
        editorPreviewSplitSizes: state.editorPreviewSplitSizes,
        problemsSeverityFilters: state.problemsSeverityFilters,
      }),
      merge: (persisted, current) => {
        const persistedState =
          persisted && typeof persisted === 'object'
            ? (persisted as Partial<PreferencesState>)
            : {};
        return {
          ...current,
          ...(typeof persistedState.lastProjectPath === 'string' ||
          persistedState.lastProjectPath === null
            ? { lastProjectPath: persistedState.lastProjectPath }
            : {}),
          ...(typeof persistedState.categorizedEditorSidebarCollapsed === 'boolean'
            ? {
                categorizedEditorSidebarCollapsed: persistedState.categorizedEditorSidebarCollapsed,
              }
            : {}),
          editorPreviewSplitSizes: normalizeEditorPreviewSplitSizes(
            persistedState.editorPreviewSplitSizes,
          ),
          problemsSeverityFilters: {
            error:
              typeof persistedState.problemsSeverityFilters?.error === 'boolean'
                ? persistedState.problemsSeverityFilters.error
                : true,
            warning:
              typeof persistedState.problemsSeverityFilters?.warning === 'boolean'
                ? persistedState.problemsSeverityFilters.warning
                : true,
            info:
              typeof persistedState.problemsSeverityFilters?.info === 'boolean'
                ? persistedState.problemsSeverityFilters.info
                : false,
          },
        };
      },
    },
  ),
);

export async function initializeSharedPreferencesPersistence(): Promise<() => void> {
  const persisted = await window.noveltea.loadUserPreferences();
  usePreferencesStore.setState(sharedPreferencesState(persisted, usePreferencesStore.getState()));
  void window.noveltea.syncHotkeyOverrides?.(usePreferencesStore.getState().hotkeys);
  const initialSnapshot = sharedPreferencesSnapshot(usePreferencesStore.getState());
  let serialized = JSON.stringify(initialSnapshot);
  if (JSON.stringify(persisted) !== serialized)
    void window.noveltea.saveUserPreferences(initialSnapshot);

  let timer: ReturnType<typeof setTimeout> | undefined;
  let pending: NovelTeaUserPreferences | undefined;
  const flush = () => {
    clearTimeout(timer);
    timer = undefined;
    if (pending) {
      void window.noveltea.saveUserPreferences(pending);
      pending = undefined;
    }
  };
  const unsubscribe = usePreferencesStore.subscribe((state, previous) => {
    if (state.hotkeys !== previous.hotkeys) {
      void window.noveltea.syncHotkeyOverrides?.(state.hotkeys);
    }
    const snapshot = sharedPreferencesSnapshot(state);
    const next = JSON.stringify(snapshot);
    if (next === serialized) return;
    serialized = next;
    pending = snapshot;
    if (
      (state.worldViewportStyle !== previous.worldViewportStyle ||
        state.canvasViewportStyle !== previous.canvasViewportStyle) &&
      JSON.stringify({
        ...snapshot,
        worldViewportStyle: undefined,
        canvasViewportStyle: undefined,
      }) ===
        JSON.stringify({
          ...sharedPreferencesSnapshot(previous),
          worldViewportStyle: undefined,
          canvasViewportStyle: undefined,
        })
    ) {
      clearTimeout(timer);
      timer = setTimeout(flush, 150);
    } else flush();
  });
  window.addEventListener('pagehide', flush);
  return () => {
    unsubscribe();
    window.removeEventListener('pagehide', flush);
    flush();
  };
}
