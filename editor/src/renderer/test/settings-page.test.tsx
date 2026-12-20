import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { SettingsPage } from '@/routes/settings';
import { SettingsTabEditor } from '@/editors/utility/SettingsTabEditor';
import { usePreferencesStore } from '@/stores/preferences-store';
import { useComfyUiStore } from '@/comfyui/comfyui-store';
import { useTemplateRegistryStore } from '@/export/template-registry-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { invokeWorkbenchTargetHandler } from '@/workbench/workbench-navigation';
import { captureWorkbenchTabState, clearWorkbenchTabStates } from '@/workbench/workbench-tab-state';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import type {
  ComfyUiWorkflowActiveEntry,
  ComfyUiWorkflowClassification,
} from '../../shared/comfyui-workflows';
import { NOVELTEA_VERSION } from '../../shared/product-version';
import {
  defaultUserExportConfig,
  type InstalledTemplate,
} from '../../shared/project-schema/platform-export-contracts';

vi.mock('@/components/source/SourceEditor', () => ({
  SourceEditor: ({ value, themeId }: { value: string; themeId?: string }) => (
    <textarea aria-label="source-editor-preview" data-theme-id={themeId} readOnly value={value} />
  ),
}));

function activeWorkflow(
  id: string,
  classification: ComfyUiWorkflowClassification,
): ComfyUiWorkflowActiveEntry {
  return {
    workflowKey: `user:${id}.manifest.json`,
    source: 'user',
    id,
    label: id,
    classification,
    definition: {
      schemaVersion: 1,
      id,
      label: id,
      provider: 'comfyui',
      classification,
      workflowFile: `${id}.workflow.json`,
      contract: {
        inputs: {},
        outputs: { images: { mediaType: 'image', required: true, cardinality: 'many' } },
      },
      requiredNodeClasses: [],
      bindings: {},
      outputBindings: {
        images: [{ nodeId: '9' }],
      },
      manifestFile: `${id}.manifest.json`,
    },
    offlineStatus: 'valid',
    onlineStatus: 'unverified',
    runnable: true,
    diagnostics: [],
    verificationDiagnostics: [],
  };
}

async function renderSettingsPage() {
  await act(async () => {
    render(<SettingsPage />);
  });
}

function selectSettingsCategory(name: string) {
  fireEvent.click(
    within(screen.getByRole('navigation', { name: 'Settings categories' })).getByRole('button', {
      name,
    }),
  );
}

const settingsTab: WorkbenchTab = {
  id: 'tab:settings',
  title: 'Settings',
  editorType: 'settings',
  resource: { kind: 'tool', stableId: 'utility:settings' },
};

describe('SettingsPage code editor theme selector', () => {
  beforeEach(() => {
    vi.spyOn(window.noveltea, 'getAppInfo').mockReturnValue(
      new Promise(() => {}) as ReturnType<typeof window.noveltea.getAppInfo>,
    );
    usePreferencesStore.getState().resetToDefaults();
    usePreferencesStore.setState({
      theme: 'system',
      language: 'system',
      codeEditorTheme: 'noveltea',
      developerMode: false,
      restoreLastProjectOnStart: true,
      showPreviewFpsCounter: false,
      editorPreviewLayout: 'automatic',
      lastProjectPath: null,
      defaultProjectDirectory: null,
      comfyUiConfig: {
        enabled: false,
        serverUrl: 'http://127.0.0.1:8000',
        defaultWorkflows: {
          'image.generate': 'flux2-klein-text-to-image',
          'image.edit': 'flux2-klein-image-edit',
        },
        requestTimeoutMs: 15000,
        connectionCheckIntervalMs: 10000,
      },
    });
    useComfyUiStore.getState().hydrateFromPreferences();
    useTemplateRegistryStore.setState({
      templates: [],
      loaded: false,
      loading: false,
      error: null,
    });
    useWorkbenchStore.getState().resetWorkbench();
    clearWorkbenchTabStates();
    vi.spyOn(window.noveltea, 'getDefaultProjectDirectory').mockResolvedValue(
      '/home/test/Documents/NovelTea',
    );
    vi.spyOn(window.noveltea, 'selectDirectory').mockResolvedValue('/tmp/NovelTea');
    vi.spyOn(window.noveltea, 'validateDirectory').mockResolvedValue(true);
  });

  it('presents installed templates as borderless rows with accessible destructive actions', async () => {
    useTemplateRegistryStore.setState({
      templates: [
        {
          descriptor: {
            templateId: 'windows-x64-devtools',
            buildId: 'v1.0.0',
            platform: 'windows',
            architecture: 'x64',
            buildFlavor: 'release',
          } as InstalledTemplate['descriptor'],
          entry: { trust: 'local-untrusted' } as InstalledTemplate['entry'],
          status: 'untrusted',
        },
      ],
      loaded: true,
    });
    await renderSettingsPage();
    selectSettingsCategory('Player Templates');

    const section = document.querySelector('[data-workbench-anchor="settings.templates"]');
    expect(section?.tagName).toBe('SECTION');
    expect(section?.querySelector('[data-slot="card"]')).toBeNull();
    expect(within(section as HTMLElement).getByText('Windows')).toBeInTheDocument();
    const deleteButton = screen.getByRole('button', {
      name: 'Delete windows-x64-devtools@v1.0.0',
    });
    expect(deleteButton).toHaveClass('text-destructive');
    expect(deleteButton.querySelector('svg')).toHaveClass('lucide-trash-2');
  });

  it('edits 3D viewport preferences without a project and keeps diagnostics transient', async () => {
    await renderSettingsPage();
    selectSettingsCategory('Viewport');
    const section = document.querySelector(
      '[data-workbench-anchor="settings.viewport3d"]',
    ) as HTMLElement;
    const viewport = within(section);
    expect(viewport.getByRole('slider', { name: 'Gizmo size' })).toHaveValue('80');
    fireEvent.change(viewport.getByRole('slider', { name: 'Gizmo size' }), {
      target: { value: '100' },
    });
    expect(usePreferencesStore.getState().worldViewportStyle.gizmoSize).toBe(100);
    fireEvent.click(viewport.getByRole('radio', { name: 'Silhouette' }));
    expect(viewport.getByRole('checkbox', { name: 'Show occluded bounds edges' })).toBeDisabled();
    fireEvent.click(viewport.getByRole('checkbox', { name: 'Show hit regions' }));
    expect(viewport.getByRole('checkbox', { name: 'Show hit regions' })).toBeChecked();
    fireEvent.click(viewport.getByRole('button', { name: 'Restore defaults' }));
    expect(usePreferencesStore.getState().worldViewportStyle).toMatchObject({
      gizmoSize: 80,
      selectionStyle: 'both',
    });
    expect(viewport.getByRole('checkbox', { name: 'Show hit regions' })).toBeChecked();
    selectSettingsCategory('Appearance');
    selectSettingsCategory('Viewport');
    expect(screen.getByRole('checkbox', { name: 'Show hit regions' })).not.toBeChecked();
  });

  it('shows template install validation diagnostics instead of silently failing', async () => {
    vi.mocked(window.noveltea.installPlayerTemplate).mockResolvedValueOnce({
      success: false,
      diagnostics: [
        {
          code: 'template-install-failed',
          path: '/archive',
          message: 'Template archive must contain template.json at its root.',
        },
      ],
    });
    await renderSettingsPage();
    selectSettingsCategory('Player Templates');

    fireEvent.click(screen.getByRole('button', { name: 'Install…' }));

    expect(await screen.findByRole('alert')).toHaveTextContent(
      'Template archive must contain template.json at its root.',
    );
    expect(window.noveltea.installPlayerTemplate).toHaveBeenCalledWith({
      archivePath: '/mock/template.tar.gz',
      origin: '/mock/template.tar.gz',
    });
  });

  it('shows template install failures when the IPC call rejects', async () => {
    vi.mocked(window.noveltea.installPlayerTemplate).mockRejectedValueOnce(
      new Error('Unable to read template archive.'),
    );
    await renderSettingsPage();
    selectSettingsCategory('Player Templates');

    fireEvent.click(screen.getByRole('button', { name: 'Install…' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('Unable to read template archive.');
  });

  it('opens a preview dialog and applies the cycled theme', async () => {
    await renderSettingsPage();

    fireEvent.click(screen.getByRole('button', { name: /NovelTea/i }));
    expect(screen.getByRole('dialog')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Next editor theme' }));
    expect(screen.getByLabelText('source-editor-preview')).toHaveAttribute(
      'data-theme-id',
      'abcdef',
    );

    fireEvent.click(screen.getByRole('button', { name: 'Apply Theme' }));
    expect(usePreferencesStore.getState().codeEditorTheme).toBe('abcdef');
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
  });

  it('does not persist preview cycling when cancelled', async () => {
    await renderSettingsPage();

    fireEvent.click(screen.getByRole('button', { name: /NovelTea/i }));
    fireEvent.click(screen.getByRole('button', { name: 'Next editor theme' }));
    fireEvent.click(within(screen.getByRole('dialog')).getByRole('button', { name: 'Cancel' }));

    expect(usePreferencesStore.getState().codeEditorTheme).toBe('noveltea');
  });

  it('renders the editor language selector options', async () => {
    await renderSettingsPage();

    fireEvent.click(screen.getByRole('combobox', { name: 'Language' }));
    expect(screen.getByRole('option', { name: 'Pseudo-localized' })).toBeInTheDocument();
    expect(screen.getByRole('option', { name: 'Portuguese (Brazil)' })).toBeInTheDocument();
  });

  it('selects the owning category for a workbench settings target', async () => {
    await act(async () => {
      render(<SettingsPage tabId="tab:settings" />);
    });

    act(() => {
      invokeWorkbenchTargetHandler('tab:settings', {
        id: 'settings.comfyui',
        requestId: 1,
      });
    });

    expect(screen.getByRole('button', { name: 'ComfyUI' })).toHaveAttribute('aria-current', 'page');
    expect(screen.getByRole('switch', { name: 'Enable ComfyUI integration' })).toBeInTheDocument();
    act(() => {
      invokeWorkbenchTargetHandler('tab:settings', { id: 'settings.viewport3d', requestId: 2 });
    });
    expect(screen.getByRole('button', { name: 'Viewport' })).toHaveAttribute(
      'aria-current',
      'page',
    );
    expect(screen.getByRole('slider', { name: 'Gizmo size' })).toBeInTheDocument();
    act(() => {
      invokeWorkbenchTargetHandler('tab:settings', {
        id: 'settings.shortcuts.viewport.toggleCameraPreview',
        requestId: 3,
      });
    });
    expect(screen.getByRole('button', { name: 'Keyboard Shortcuts' })).toHaveAttribute(
      'aria-current',
      'page',
    );
    expect(
      document.querySelector(
        '[data-workbench-anchor="settings.shortcuts.viewport.toggleCameraPreview"]',
      ),
    ).toBeInTheDocument();
  });

  it('edits bounded Terminal preferences and validates typed fallback directories', async () => {
    await renderSettingsPage();
    selectSettingsCategory('Terminal');

    const fontSize = screen.getByRole('spinbutton', { name: 'Font size' });
    fireEvent.change(fontSize, { target: { value: '1' } });
    expect(fontSize).toHaveValue(1);
    expect(fontSize).toHaveAttribute('aria-invalid', 'true');
    expect(usePreferencesStore.getState().terminal.fontSize).toBe(13);
    fireEvent.change(fontSize, { target: { value: '12' } });
    expect(fontSize).toHaveValue(12);
    expect(fontSize).toHaveAttribute('aria-invalid', 'false');
    expect(usePreferencesStore.getState().terminal.fontSize).toBe(12);
    fireEvent.change(fontSize, { target: { value: '99' } });
    expect(fontSize).toHaveValue(99);
    expect(fontSize).toHaveAttribute('aria-invalid', 'true');
    expect(usePreferencesStore.getState().terminal.fontSize).toBe(12);
    fireEvent.change(fontSize, { target: { value: '' } });
    expect(fontSize).toHaveValue(null);
    expect(fontSize).toHaveAttribute('aria-invalid', 'true');
    expect(usePreferencesStore.getState().terminal.fontSize).toBe(12);

    const scrollback = screen.getByRole('spinbutton', { name: 'Scrollback lines' });
    fireEvent.change(scrollback, { target: { value: '1' } });
    expect(scrollback).toHaveValue(1);
    expect(scrollback).toHaveAttribute('aria-invalid', 'true');
    expect(usePreferencesStore.getState().terminal.scrollback).toBe(10_000);
    fireEvent.change(scrollback, { target: { value: '1200' } });
    expect(scrollback).toHaveValue(1200);
    expect(scrollback).toHaveAttribute('aria-invalid', 'false');
    expect(usePreferencesStore.getState().terminal.scrollback).toBe(1200);

    const fallback = screen.getByRole('textbox', { name: 'Fallback working directory' });
    fireEvent.change(fallback, { target: { value: '/tmp/Terminal Work' } });
    fireEvent.blur(fallback);
    await waitFor(() =>
      expect(window.noveltea.validateDirectory).toHaveBeenCalledWith('/tmp/Terminal Work'),
    );
    expect(usePreferencesStore.getState().terminal.fallbackCwd).toBe('/tmp/Terminal Work');

    vi.mocked(window.noveltea.validateDirectory).mockResolvedValueOnce(false);
    fireEvent.change(fallback, { target: { value: '/missing directory' } });
    fireEvent.blur(fallback);
    expect(await screen.findByText('Choose an existing directory.')).toBeInTheDocument();
    expect(usePreferencesStore.getState().terminal.fallbackCwd).toBe('/tmp/Terminal Work');

    fireEvent.click(screen.getByRole('switch', { name: 'Desktop notifications' }));
    expect(usePreferencesStore.getState().terminal.desktopNotifications).toBe(false);
  });

  it('does not let stale fallback cwd validation undo Reset', async () => {
    let resolveValidation!: (valid: boolean) => void;
    vi.mocked(window.noveltea.validateDirectory).mockReturnValueOnce(
      new Promise((resolve) => {
        resolveValidation = resolve;
      }),
    );
    await renderSettingsPage();
    selectSettingsCategory('Terminal');

    const fallback = screen.getByRole('textbox', { name: 'Fallback working directory' });
    fireEvent.change(fallback, { target: { value: '/tmp/pending' } });
    fireEvent.blur(fallback);
    await waitFor(() =>
      expect(window.noveltea.validateDirectory).toHaveBeenCalledWith('/tmp/pending'),
    );

    fireEvent.click(screen.getByRole('button', { name: 'Reset Terminal fallback directory' }));
    expect(fallback).toHaveValue('');
    expect(usePreferencesStore.getState().terminal.fallbackCwd).toBeNull();

    resolveValidation(true);
    await act(async () => Promise.resolve());
    expect(usePreferencesStore.getState().terminal.fallbackCwd).toBeNull();
    expect(fallback).toHaveValue('');
  });

  it('restores the selected category after the settings tab remounts', async () => {
    const firstRender = render(<SettingsTabEditor tab={settingsTab} />);
    selectSettingsCategory('Preview');
    expect(screen.getByRole('button', { name: 'Preview' })).toHaveAttribute('aria-current', 'page');

    act(() => {
      captureWorkbenchTabState(settingsTab.id);
    });
    firstRender.unmount();

    render(<SettingsTabEditor tab={settingsTab} />);
    expect(screen.getByRole('button', { name: 'Preview' })).toHaveAttribute('aria-current', 'page');
  });

  it('confirms before resetting every settings category', async () => {
    vi.mocked(window.noveltea.getAppInfo).mockResolvedValue({
      version: NOVELTEA_VERSION,
      electronVersion: '42.0.0',
      platform: 'linux',
      arch: 'x64',
      packaged: false,
      frameless: false,
      nativeFrame: true,
      preferredSystemLanguages: ['en-US'],
      systemLocale: 'en-US',
    });
    usePreferencesStore.setState({
      theme: 'dark',
      developerMode: true,
      previewFpsCap: 30,
      editorPreviewLayout: 'horizontal',
      hotkeys: {
        'file.save': 'Mod+Alt+S',
      },
      terminal: {
        fontFamily: 'Fira Code',
        fontSize: 18,
        lineHeight: 1.2,
        fallbackCwd: '/tmp/Terminal Work',
        scrollback: 20000,
        desktopNotifications: false,
      },
    });
    await renderSettingsPage();

    const resetAction = screen.getByRole('button', { name: 'Reset Settings' });
    expect(resetAction.closest('aside')).not.toBeNull();
    fireEvent.click(resetAction);

    const dialog = screen.getByRole('dialog');
    expect(within(dialog).getByText('Reset all editor settings?')).toBeInTheDocument();
    expect(usePreferencesStore.getState().theme).toBe('dark');

    fireEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(usePreferencesStore.getState().theme).toBe('dark');

    fireEvent.click(screen.getByRole('button', { name: 'Reset Settings' }));
    fireEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Reset All Settings' }),
    );

    await waitFor(() =>
      expect(usePreferencesStore.getState()).toMatchObject({
        theme: 'system',
        developerMode: false,
        previewFpsCap: 0,
        previewDisplay: { mode: 'project' },
        editorPreviewLayout: 'automatic',
        hotkeys: {},
        terminal: {
          fontFamily: 'JetBrains Mono, monospace',
          fontSize: 13,
          lineHeight: 1,
          fallbackCwd: null,
          scrollback: 10000,
          desktopNotifications: true,
        },
      }),
    );
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'Reset Settings' })).toBeDisabled(),
    );
  });

  it('keeps Reset All Settings disabled until shared export configuration finishes loading', async () => {
    let resolveConfig!: (value: ReturnType<typeof defaultUserExportConfig>) => void;
    vi.mocked(window.noveltea.loadUserExportConfig).mockReturnValue(
      new Promise((resolve) => {
        resolveConfig = resolve;
      }),
    );

    await renderSettingsPage();
    const reset = screen.getByRole('button', { name: 'Reset Settings' });
    expect(reset).toBeDisabled();

    resolveConfig({
      ...defaultUserExportConfig(),
      toolchains: { androidSdk: '/opt/android' },
    });
    await waitFor(() => expect(reset).toBeEnabled());
  });

  it('includes shared export and signing configuration in Reset All Settings', async () => {
    vi.mocked(window.noveltea.loadUserExportConfig).mockResolvedValue({
      ...defaultUserExportConfig(),
      toolchains: { androidSdk: '/opt/android' },
      signingProfiles: [
        {
          id: 'windows-release',
          label: 'Windows Release',
          target: 'windows',
          command: 'signtool',
          args: ['sign', '{executable}'],
          verifyCommand: 'signtool',
          verifyArgs: ['verify', '{executable}'],
        },
      ],
    });
    await renderSettingsPage();

    const reset = await screen.findByRole('button', { name: 'Reset Settings' });
    expect(reset).toBeEnabled();
    fireEvent.click(reset);
    fireEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Reset All Settings' }),
    );

    await waitFor(() =>
      expect(window.noveltea.saveUserExportConfig).toHaveBeenCalledWith(defaultUserExportConfig()),
    );
  });

  it('opens the same confirmation for the reset-settings workbench command', async () => {
    await act(async () => {
      render(<SettingsPage tabId="tab:settings" />);
    });

    act(() => {
      invokeWorkbenchTargetHandler('tab:settings', {
        id: 'settings.reset',
        requestId: 2,
      });
    });

    expect(screen.getByRole('dialog')).toHaveTextContent('Reset all editor settings?');
  });

  it('toggles the preview FPS counter preference', async () => {
    await renderSettingsPage();
    selectSettingsCategory('Preview');

    fireEvent.click(screen.getByRole('switch', { name: 'Show FPS counter' }));
    expect(usePreferencesStore.getState().showPreviewFpsCounter).toBe(true);
  });

  it('changes the preview RmlUi pixel snapping preference', async () => {
    await renderSettingsPage();
    selectSettingsCategory('Preview');

    fireEvent.click(screen.getByRole('combobox', { name: 'RmlUi pixel snapping' }));
    const option = screen.getByRole('option', { name: 'Text only' });
    fireEvent.pointerDown(option, { pointerType: 'mouse', button: 0 });
    fireEvent.click(option);

    expect(usePreferencesStore.getState().previewRmlUiRasterSnap).toBe('text');
  });

  it('toggles developer mode', async () => {
    await renderSettingsPage();
    selectSettingsCategory('Workspace');

    fireEvent.click(screen.getByRole('switch', { name: 'Developer mode' }));
    expect(usePreferencesStore.getState().developerMode).toBe(true);
  });

  it('shows and changes the default project directory preference', async () => {
    render(<SettingsPage />);
    selectSettingsCategory('Workspace');

    await waitFor(() =>
      expect(screen.getByLabelText('Default project directory')).toHaveValue(
        '/home/test/Documents/NovelTea',
      ),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Change…' }));

    await waitFor(() =>
      expect(usePreferencesStore.getState().defaultProjectDirectory).toBe('/tmp/NovelTea'),
    );
    expect(screen.getByLabelText('Default project directory')).toHaveValue('/tmp/NovelTea');
  });

  it('resets the default project directory to the app default', async () => {
    usePreferencesStore.getState().setDefaultProjectDirectory('/tmp/NovelTea');
    render(<SettingsPage />);
    selectSettingsCategory('Workspace');

    expect(screen.getByLabelText('Default project directory')).toHaveValue('/tmp/NovelTea');
    fireEvent.click(screen.getByRole('button', { name: 'Reset default project directory' }));

    await waitFor(() =>
      expect(screen.getByLabelText('Default project directory')).toHaveValue(
        '/home/test/Documents/NovelTea',
      ),
    );
    expect(usePreferencesStore.getState().defaultProjectDirectory).toBe(null);
  });

  it('rejects default project directories containing spaces', async () => {
    vi.mocked(window.noveltea.selectDirectory).mockResolvedValue('/tmp/NovelTea Projects');
    render(<SettingsPage />);
    selectSettingsCategory('Workspace');

    fireEvent.click(screen.getByRole('button', { name: 'Change…' }));

    expect(
      await screen.findByText('Project directory paths must not contain spaces.'),
    ).toBeInTheDocument();
    expect(usePreferencesStore.getState().defaultProjectDirectory).toBe(null);
  });

  it('keeps ComfyUI enablement editor-local while saving shared connection and default state', async () => {
    vi.mocked(window.noveltea.listComfyUiWorkflowLibrary).mockResolvedValue({
      ok: true,
      success: true,
      diagnostics: [],
      entries: [],
      activeWorkflows: [
        activeWorkflow('custom-workflow', 'image.generate'),
        activeWorkflow('custom-edit-workflow', 'image.edit'),
      ],
      overriddenEntries: [],
      summary: {
        sources: [],
        totalCount: 2,
        activeCount: 2,
        overriddenCount: 0,
        invalidCount: 0,
        verifiedCount: 0,
        failedVerificationCount: 0,
      },
    });

    render(<SettingsPage />);
    selectSettingsCategory('ComfyUI');

    fireEvent.click(screen.getByRole('switch', { name: 'Enable ComfyUI integration' }));
    await waitFor(() =>
      expect(window.noveltea.checkComfyUiConnection).toHaveBeenCalledWith(
        expect.objectContaining({ enabled: true }),
      ),
    );
    vi.mocked(window.noveltea.checkComfyUiConnection).mockClear();

    fireEvent.change(screen.getByLabelText('Server URL'), {
      target: { value: 'http://127.0.0.1:8000/' },
    });
    await waitFor(() =>
      expect(screen.getByLabelText('Default generate workflow')).toHaveValue(
        'flux2-klein-text-to-image',
      ),
    );
    fireEvent.change(screen.getByLabelText('Default generate workflow'), {
      target: { value: 'custom-workflow' },
    });
    fireEvent.change(screen.getByLabelText('Default edit workflow'), {
      target: { value: 'custom-edit-workflow' },
    });

    expect(usePreferencesStore.getState().comfyUiConfig).toMatchObject({
      enabled: true,
      serverUrl: 'http://127.0.0.1:8000',
      defaultWorkflows: {
        'image.generate': 'custom-workflow',
        'image.edit': 'custom-edit-workflow',
      },
    });
    await waitFor(() =>
      expect(window.noveltea.saveComfyUiUserConfig).toHaveBeenLastCalledWith(
        expect.objectContaining({
          serverUrl: 'http://127.0.0.1:8000',
          defaultWorkflows: {
            'image.generate': 'custom-workflow',
            'image.edit': 'custom-edit-workflow',
          },
        }),
      ),
    );
    expect(vi.mocked(window.noveltea.saveComfyUiUserConfig).mock.lastCall?.[0]).not.toHaveProperty(
      'enabled',
    );
    expect(vi.mocked(window.noveltea.saveComfyUiUserConfig).mock.lastCall?.[0]).not.toHaveProperty(
      'connectionCheckIntervalMs',
    );

    fireEvent.click(screen.getByRole('button', { name: 'Manage ComfyUI Workflows' }));
    expect(useWorkbenchStore.getState().tabsById['tab:comfyui-workflows']).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'Test Connection' }));
    await waitFor(() =>
      expect(window.noveltea.checkComfyUiConnection).toHaveBeenCalledWith(
        expect.objectContaining({ enabled: true }),
      ),
    );
  });

  it('derives future classifications and visibly preserves an unavailable configured default', async () => {
    vi.mocked(window.noveltea.listComfyUiWorkflowLibrary).mockResolvedValue({
      ok: true,
      success: true,
      diagnostics: [],
      entries: [],
      activeWorkflows: [activeWorkflow('audio-live', 'audio.generate')],
      overriddenEntries: [],
      summary: {
        sources: [],
        totalCount: 1,
        activeCount: 1,
        overriddenCount: 0,
        invalidCount: 0,
        verifiedCount: 0,
        failedVerificationCount: 0,
      },
    });
    usePreferencesStore.getState().setComfyUiConfig({
      defaultWorkflows: {
        ...usePreferencesStore.getState().comfyUiConfig.defaultWorkflows,
        'audio.generate': 'audio-missing',
      },
    });

    render(<SettingsPage />);
    selectSettingsCategory('ComfyUI');

    const selector = await screen.findByLabelText('audio.generate');
    expect(selector).toHaveValue('audio-missing');
    expect(
      screen.getByText("Configured workflow 'audio-missing' is currently unavailable."),
    ).toBeInTheDocument();
    fireEvent.change(selector, { target: { value: 'audio-live' } });
    await waitFor(() =>
      expect(window.noveltea.saveComfyUiUserConfig).toHaveBeenLastCalledWith(
        expect.objectContaining({
          defaultWorkflows: expect.objectContaining({ 'audio.generate': 'audio-live' }),
        }),
      ),
    );
  });
});

describe('SettingsPage editor cache', () => {
  it('requires confirmation, reports success, and remains separate from reset settings', async () => {
    const clear = vi
      .spyOn(window.noveltea, 'clearEditorCache')
      .mockResolvedValue({ ok: true, cacheEpoch: 2 });
    await renderSettingsPage();
    selectSettingsCategory('Workspace');

    fireEvent.click(screen.getByRole('button', { name: 'Clear Editor Cache' }));
    expect(clear).not.toHaveBeenCalled();
    fireEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Clear Editor Cache' }),
    );
    await waitFor(() => expect(clear).toHaveBeenCalledTimes(1));
    expect(await screen.findByText('Editor cache cleared.')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Reset Settings' }));
    fireEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Reset All Settings' }),
    );
    expect(clear).toHaveBeenCalledTimes(1);
  });

  it('shows localized failure feedback inside the confirmation dialog', async () => {
    vi.spyOn(window.noveltea, 'clearEditorCache').mockResolvedValue({
      ok: false,
      message: 'sensitive cache path failure',
      cacheEpoch: 3,
    });
    await renderSettingsPage();
    selectSettingsCategory('Workspace');

    fireEvent.click(screen.getByRole('button', { name: 'Clear Editor Cache' }));
    const dialog = screen.getByRole('dialog');
    fireEvent.click(within(dialog).getByRole('button', { name: 'Clear Editor Cache' }));

    expect(
      await within(dialog).findByText('The editor cache could not be cleared.'),
    ).toBeInTheDocument();
    expect(screen.queryByText('sensitive cache path failure')).not.toBeInTheDocument();
  });

  it('configures video cache disk budget and clears video cache while reporting protected active items', async () => {
    vi.spyOn(window.noveltea, 'inspectVideoCache').mockResolvedValue({
      ok: true,
      stats: {
        budgetBytes: 2048 * 1024 * 1024,
        totalBytes: 256 * 1024 * 1024,
        retainedBytes: 256 * 1024 * 1024,
        freedBytes: 0,
        leasedBytes: 128 * 1024 * 1024,
        inFlightBytes: 0,
        obsoleteBytes: 0,
        overshootBytes: 0,
        overshoot: false,
        totalEntries: 2,
        retainedEntries: 2,
        evictedEntries: 0,
        evictedObsoleteEntries: 0,
        protectedLeasedEntries: 1,
        protectedInFlightEntries: 0,
        deferredReclaimEntries: 0,
      },
    });
    const clearVideo = vi.spyOn(window.noveltea, 'clearVideoCache').mockResolvedValue({
      ok: true,
      stats: {
        budgetBytes: 512 * 1024 * 1024,
        totalBytes: 256 * 1024 * 1024,
        retainedBytes: 128 * 1024 * 1024,
        freedBytes: 128 * 1024 * 1024,
        leasedBytes: 128 * 1024 * 1024,
        inFlightBytes: 0,
        obsoleteBytes: 0,
        overshootBytes: 0,
        overshoot: false,
        totalEntries: 2,
        retainedEntries: 1,
        evictedEntries: 1,
        evictedObsoleteEntries: 0,
        protectedLeasedEntries: 1,
        protectedInFlightEntries: 0,
        deferredReclaimEntries: 1,
      },
    });

    await renderSettingsPage();
    selectSettingsCategory('Workspace');

    const budgetInput = screen.getByLabelText('Video cache disk budget (MiB)');
    expect(budgetInput).toHaveValue(2048);
    fireEvent.change(budgetInput, { target: { value: '512' } });
    expect(usePreferencesStore.getState().videoCache.maxBytes).toBe(512 * 1024 * 1024);

    fireEvent.click(screen.getByRole('button', { name: 'Clear Video Cache' }));
    expect(clearVideo).not.toHaveBeenCalled();
    fireEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Clear Video Cache' }),
    );
    await waitFor(() => expect(clearVideo).toHaveBeenCalledTimes(1));
    expect(
      await screen.findByText(
        'Video cache cleared. 1 active item(s) remain protected until their preview or export ends.',
      ),
    ).toBeInTheDocument();
  });
});
