import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { nativeExportAssessmentFixture } from './native-export-assessment-fixture';
import {
  defaultExportProfile,
  runtimeExportProfileForPlatform,
} from '../../shared/project-schema/authoring-export';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { PackageExportDialog } from '@/export/PackageExportDialog';
import { usePackageExportStore } from '@/export/package-export-store';
import { useTemplateRegistryStore } from '@/export/template-registry-store';
import { useCommandStore } from '@/commands/command-store';
import { projectEdits } from '@/commands/project-editing';
import { startProjectConfigurationAutosave } from '@/project/project-configuration-autosave';
import { usePreferencesStore } from '@/stores/preferences-store';
import { useProjectStore } from '@/project/project-store';
import { editorI18n } from '@/i18n';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultPlatformExportProfile } from '../../shared/project-schema/platform-export-contracts';
import {
  WORKSPACE_TOOLBAR_COMMAND_EVENT,
  WORKSPACE_SAVE_SETTLED_EVENT,
} from '@/workspace/workspace-toolbar-events';

function exportableProject(withPlatformProfile = true) {
  const project = createAuthoringProject({ id: 'dialog-export', name: 'Dialog Export' });
  const room = defaultRoomData('Foyer');
  room.description.source = { kind: 'inline', text: 'Ready.' };
  project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: room };
  project.entrypoint = { kind: 'room', id: 'foyer' };
  project.assets.icon = {
    id: 'icon',
    label: 'Icon',
    data: {
      kind: 'image',
      source: { type: 'project-file', path: 'assets/images/icon.png' },
      aliases: [],
      imageMetadata: { width: 1024, height: 1024, hasAlpha: true, orientation: 1 },
    },
  };
  (project.settings.app as Record<string, unknown>).icon = {
    $ref: { collection: 'assets', id: 'icon' },
  };
  if (withPlatformProfile) {
    const profile = defaultPlatformExportProfile('linux');
    project.export.profiles = [profile];
  }
  return project;
}

function installedLinuxTemplate() {
  const sha = 'a'.repeat(64);
  return {
    status: 'installed' as const,
    entry: {
      format: 'noveltea.template-registry' as const,
      formatVersion: 1 as const,
      templateId: 'linux-x64',
      buildId: 'build-1',
      descriptorSha256: sha,
      archiveSha256: sha,
      installedAt: new Date(0).toISOString(),
      origin: 'test',
      trust: 'official' as const,
      verified: true,
    },
    descriptor: {
      format: 'noveltea.player-template' as const,
      formatVersion: 1 as const,
      templateId: 'linux-x64',
      buildId: 'build-1',
      engineVersion: '1',
      platform: 'linux' as const,
      architecture: 'x64' as const,
      minimumPlatformVersion: 'test',
      graphicsBackends: ['opengl' as const],
      shaderVariants: ['glsl-330' as const],
      compiledProjectFormatVersion: 1,
      playerRuntimeApiVersion: 1,
      compiledFeatures: [],
      capabilities: ['external-url' as const],
      buildFlavor: 'release' as const,
      playerVariant: 'standard' as const,
      packageAccessModes: ['sidecar' as const],
      files: [{ path: 'player', size: 1, mode: 493, sha256: sha, role: 'player' as const }],
      runtimeDependencies: [],
      artifacts: {
        archive: 'template.tar',
        symbols: 'symbols.tar',
        sbom: 'SBOM.json',
        notices: 'licenses/index.json',
      },
      provenance: { provider: 'github-attestation' as const, source: 'test' },
      host: { assembly: 'any' as const, requiresToolchain: false, tools: [] },
    },
  };
}

function renderExport(
  project = exportableProject(),
  initialMode: 'runtime' | 'platform' = 'runtime',
) {
  if (!useProjectStore.getState().document) admitNativeRendererCommandFixture(project);
  function LiveExport() {
    const document = useProjectStore((state) => state.document);
    return (
      <PackageExportDialog
        embedded
        initialMode={initialMode}
        open
        onOpenChange={vi.fn()}
        project={(document ?? project) as ReturnType<typeof exportableProject>}
        projectRoot="/project"
        projectFilePath="/project/project.yaml"
      />
    );
  }
  return render(<LiveExport />);
}

beforeEach(() => {
  vi.clearAllMocks();
  usePackageExportStore.getState().clear();
  useProjectStore.getState().clearProject();
  useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
  useCommandStore.getState().resetCommandHistory();
  Object.defineProperty(window.noveltea, 'nativeProjectPrepareExport', {
    configurable: true,
    value: vi.fn(
      async (
        _session: string,
        _revision: number,
        mode: 'runtime' | 'platform',
        profileId?: string,
      ) => {
        const project = useProjectStore.getState().document as ReturnType<typeof exportableProject>;
        const profile =
          mode === 'platform' && profileId
            ? runtimeExportProfileForPlatform(
                project,
                project.export.profiles.find((item) => item.id === profileId)?.target ?? 'linux',
              )
            : defaultExportProfile(project);
        const assessment = nativeExportAssessmentFixture({
          sourceFingerprint: `fixture-native-revision-${_revision}`,
          manifestPreview: {
            projectName: project.project.name,
            projectVersion: project.project.version,
            entryCount: 2,
          },
          localization: {
            includedLocales: profile.localization.locales,
            sourceFallback: { messageCount: 0, assetCount: 0 },
          },
        });
        return {
          status: 'prepared' as const,
          assessment,
        };
      },
    ),
  });
  usePreferencesStore.getState().resetToDefaults();
  useTemplateRegistryStore.setState({
    templates: [],
    loaded: true,
    loading: false,
    error: null,
  });
  vi.mocked(window.noveltea.loadUserExportConfig).mockResolvedValue({
    toolchains: {},
    signingProfiles: [],
  });
  vi.mocked(window.noveltea.selectPackageOutputPath).mockResolvedValue(
    '/project/custom/dialog-export.ntpkg',
  );
  vi.mocked(window.noveltea.nativeProjectExportPackage).mockResolvedValue({
    ok: true,
    success: true,
    diagnostics: [],
    manifest: { entries: [{ path: 'game', size: 128 }] },
    byteCount: 256,
    checksums: { game: 'abcd' },
  });
});

describe('PackageExportDialog', () => {
  it('keeps Export available and avoids re-preparing after redundant Save settled notifications', async () => {
    renderExport(exportableProject(false), 'runtime');
    const exportButton = screen.getByRole('button', { name: 'Export' });
    await waitFor(() => expect(exportButton).toBeEnabled());
    expect(window.noveltea.nativeProjectPrepareExport).toHaveBeenCalledTimes(1);

    for (let index = 0; index < 3; index++) {
      fireEvent(window, new Event(WORKSPACE_SAVE_SETTLED_EVENT));
      expect(exportButton).toBeEnabled();
    }
    await new Promise((resolve) => setTimeout(resolve, 300));
    expect(window.noveltea.nativeProjectPrepareExport).toHaveBeenCalledTimes(1);
    expect(exportButton).toBeEnabled();

    // An actual new native working generation must still be rechecked.
    const revision = useCommandStore.getState().nativeWorkingRevision!;
    act(() => useCommandStore.setState({ nativeWorkingRevision: revision + 1 }));
    fireEvent(window, new Event(WORKSPACE_SAVE_SETTLED_EVENT));
    await waitFor(() =>
      expect(window.noveltea.nativeProjectPrepareExport).toHaveBeenCalledTimes(2),
    );
    await waitFor(() => expect(exportButton).toBeEnabled());
  });

  it('synchronizes acknowledged runtime policy changes while retaining the Export tab', async () => {
    const project = exportableProject(false);
    admitNativeRendererCommandFixture(project);
    const view = render(
      <PackageExportDialog
        embedded
        initialMode="runtime"
        open
        onOpenChange={vi.fn()}
        project={project}
        projectRoot="/project"
        projectFilePath="/project/project.yaml"
      />,
    );
    const quality = document.getElementById('export-localization-quality') as HTMLSelectElement;
    expect(quality).toHaveValue('development');
    const revised = structuredClone(project);
    revised.export.runtime.localization.quality = 'release';
    view.rerender(
      <PackageExportDialog
        embedded
        initialMode="runtime"
        open
        onOpenChange={vi.fn()}
        project={revised}
        projectRoot="/project"
        projectFilePath="/project/project.yaml"
      />,
    );
    expect(quality).toHaveValue('release');
  });

  it('synchronizes updated platform profile fields without losing the selected profile', async () => {
    usePreferencesStore.getState().setDeveloperMode(true);
    const project = exportableProject();
    admitNativeRendererCommandFixture(project);
    const view = render(
      <PackageExportDialog
        embedded
        initialMode="platform"
        open
        onOpenChange={vi.fn()}
        project={project}
        projectRoot="/project"
        projectFilePath="/project/project.yaml"
      />,
    );
    const toggle = screen.getByRole('checkbox', { name: 'Exclude Unused Assets' });
    expect(toggle).toBeChecked();
    const revised = structuredClone(project);
    revised.export.profiles[0]!.excludeUnusedAssets = false;
    view.rerender(
      <PackageExportDialog
        embedded
        initialMode="platform"
        open
        onOpenChange={vi.fn()}
        project={revised}
        projectRoot="/project"
        projectFilePath="/project/project.yaml"
      />,
    );
    expect(toggle).not.toBeChecked();
    expect(screen.getByRole('button', { name: /Linux/ })).toBeInTheDocument();
  });

  it('builds subsequent packaging edits from the latest native-acknowledged Project state', async () => {
    usePreferencesStore.getState().setDeveloperMode(true);
    const project = exportableProject(false);
    admitNativeRendererCommandFixture(project);
    function LiveExport() {
      const document = useProjectStore((state) => state.document);
      return (
        <PackageExportDialog
          embedded
          initialMode="runtime"
          open
          onOpenChange={vi.fn()}
          project={document as ReturnType<typeof exportableProject>}
          projectRoot="/project"
          projectFilePath="/project/project.yaml"
        />
      );
    }
    render(<LiveExport />);
    const quality = document.getElementById('export-localization-quality') as HTMLSelectElement;
    const change = await projectEdits.execute({
      type: 'project.replaceAtPath',
      payload: { path: '/export/runtime/excludeUnusedAssets', value: false },
      label: 'External export policy change',
      originSaveUnitId: 'project:platform-export-profiles',
      persistencePolicy: 'manual-save',
    });
    expect(change.ok).toBe(true);
    await waitFor(() =>
      expect(screen.getByRole('checkbox', { name: 'Exclude Unused Assets' })).not.toBeChecked(),
    );
    fireEvent.change(quality, { target: { value: 'release' } });
    await waitFor(
      () =>
        expect(
          (useProjectStore.getState().document as ReturnType<typeof exportableProject>).export
            .runtime.localization.quality,
        ).toBe('release'),
      { timeout: 5000 },
    );
    expect(
      (useProjectStore.getState().document as ReturnType<typeof exportableProject>).export.runtime
        .excludeUnusedAssets,
    ).toBe(false);
  });

  it('keeps one stable readiness assessment while Quality Policy patches and autosaves', async () => {
    const initial = exportableProject(false);
    const native = admitNativeRendererCommandFixture(initial);
    const stop = startProjectConfigurationAutosave();
    function LiveExport() {
      const document = useProjectStore((state) => state.document);
      return (
        <PackageExportDialog
          embedded
          initialMode="runtime"
          open
          onOpenChange={vi.fn()}
          project={document as ReturnType<typeof exportableProject>}
          projectRoot="/project"
          projectFilePath="/project/project.yaml"
        />
      );
    }
    try {
      render(<LiveExport />);
      await waitFor(() =>
        expect(window.noveltea.nativeProjectPrepareExport).toHaveBeenCalledTimes(1),
      );
      const quality = document.getElementById('export-localization-quality') as HTMLSelectElement;
      const nextQuality = quality.value === 'release' ? 'development' : 'release';
      fireEvent.change(quality, { target: { value: nextQuality } });
      expect(quality).toHaveValue(nextQuality);

      await waitFor(() => expect(native.save).toHaveBeenCalledTimes(1), { timeout: 5000 });
      await waitFor(
        () => expect(window.noveltea.nativeProjectPrepareExport).toHaveBeenCalledTimes(2),
        { timeout: 5000 },
      );
      await new Promise((resolve) => setTimeout(resolve, 300));
      expect(window.noveltea.nativeProjectPrepareExport).toHaveBeenCalledTimes(2);
      expect(quality).toHaveValue(nextQuality);
      expect(
        (useProjectStore.getState().savedDocument as ReturnType<typeof exportableProject>).export
          .runtime.localization.quality,
      ).toBe(nextQuality);
      expect(screen.queryByText(/Stale native Project export revision/)).not.toBeInTheDocument();
    } finally {
      stop();
    }
  });

  it('retries a superseded preflight without showing a transient error', async () => {
    const original = window.noveltea.nativeProjectPrepareExport;
    const prepare = vi
      .fn()
      .mockResolvedValueOnce({ status: 'superseded' })
      .mockImplementation(original);
    Object.defineProperty(window.noveltea, 'nativeProjectPrepareExport', {
      configurable: true,
      value: prepare,
    });
    renderExport(exportableProject(false), 'runtime');
    await waitFor(() => expect(prepare).toHaveBeenCalledTimes(2), { timeout: 5000 });
    expect(screen.queryByText(/Stale native Project export revision/)).not.toBeInTheDocument();
  });

  it('shows native dirty owners as actionable export readiness instead of a remote error', async () => {
    const project = exportableProject(false);
    Object.defineProperty(window.noveltea, 'nativeProjectPrepareExport', {
      configurable: true,
      value: vi.fn().mockResolvedValue({
        status: 'needs-save',
        dirtyOwners: ['rooms/foyer'],
      }),
    });
    renderExport(project, 'runtime');
    expect(await screen.findByText('Save or resolve pending Project changes')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'rooms/foyer' })).toBeInTheDocument();
    const onCommand = vi.fn();
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, onCommand);
    fireEvent.click(screen.getByRole('button', { name: 'Save All' }));
    expect(onCommand).toHaveBeenCalledWith(
      expect.objectContaining({
        detail: { command: 'save-all', nativeExportOwners: ['rooms/foyer'] },
      }),
    );
    window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, onCommand);
    window.dispatchEvent(new Event(WORKSPACE_SAVE_SETTLED_EVENT));
    await waitFor(() =>
      expect(window.noveltea.nativeProjectPrepareExport).toHaveBeenCalledTimes(2),
    );
    expect(screen.getByRole('button', { name: 'Export' })).toBeDisabled();
    expect(screen.queryByText(/Error invoking remote method/)).not.toBeInTheDocument();
  });
  it('localizes inert Hotspot diagnostics in the runtime diagnostic preview', async () => {
    const project = exportableProject(false);
    const room = project.rooms.foyer!.data as ReturnType<typeof defaultRoomData>;
    room.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          nodes: [
            {
              id: 'background',
              visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'icon' } } },
              bounds: { x: 0, y: 0, width: 1920, height: 1080 },
              inputRegions: [{ id: 'draft-region', shape: 'bounds', highlight: { kind: 'none' } }],
            },
          ],
        },
      },
    ];
    room.regionBindings = [
      {
        slotId: 'default',
        node: { compositionInstances: [], terminal: ['background'] },
        regionId: 'draft-region',
        target: { kind: 'none' },
      },
    ];
    await editorI18n.changeLanguage('pt-BR');

    // The native preflight is authoritative; it sends the diagnostic code
    // rather than relying on an independent renderer-side validation pass.
    const nativePrepare = window.noveltea.nativeProjectPrepareExport;
    Object.defineProperty(window.noveltea, 'nativeProjectPrepareExport', {
      configurable: true,
      value: vi.fn(async (...args: Parameters<typeof nativePrepare>) => {
        const result = await nativePrepare(...args);
        if (
          result.status === 'cancelled' ||
          result.status === 'needs-save' ||
          result.status === 'superseded'
        )
          return result;
        const diagnostic = {
          code: 'hotspot.authoring.target.none',
          severity: 'info' as const,
          path: '/rooms/foyer/data/regionBindings/0/target',
          message: 'Hotspot has no target and will not be interactive.',
          category: 'Rooms',
        };
        return {
          ...result,
          assessment: {
            ...result.assessment,
            diagnostics: [...result.assessment.diagnostics, diagnostic],
            runtimeDiagnostics: [...result.assessment.runtimeDiagnostics, diagnostic],
          },
        };
      }),
    });

    renderExport(project, 'runtime');

    expect(
      await screen.findAllByText('O hotspot não tem alvo e não será interativo.'),
    ).not.toHaveLength(0);
    expect(
      screen.queryByText('Hotspot has no target and will not be interactive.'),
    ).not.toBeInTheDocument();
  });

  it('uses one unified Export surface with the built-in Runtime Package pinned in the sidebar', () => {
    renderExport(exportableProject(false), 'platform');

    expect(screen.queryByRole('heading', { name: 'Export' })).not.toBeInTheDocument();
    expect(screen.getByText('Profiles')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: /Runtime Package/ })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Add profile' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Duplicate profile' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Delete profile' })).toBeDisabled();
    expect(screen.getByText('No platform export profiles')).toBeInTheDocument();
    expect(screen.queryByText('Export Profiles')).not.toBeInTheDocument();
  });

  it('constrains long profile names to the sidebar without hiding their full labels', () => {
    const project = exportableProject(false);
    const profile = defaultPlatformExportProfile('android');
    profile.label = 'Android Emulator Debug with a very long name';
    project.export.profiles = [profile];
    renderExport(project, 'platform');

    const button = screen.getByRole('button', {
      name: /Android Emulator Debug with a very long name/,
    });
    expect(button).toHaveAttribute('title', profile.label);
    expect(button.querySelector('.truncate')).toHaveTextContent(profile.label);
    expect(button.parentElement).toHaveClass('min-w-0', 'grid-cols-1');
    const fieldset = button.closest('fieldset');
    expect(fieldset).toHaveClass('min-w-0', 'grid-cols-1');
    expect(fieldset?.parentElement).toHaveClass('min-w-0');
  });

  it('keeps runtime output local and defaults it under dist', async () => {
    renderExport();
    expect(screen.getByDisplayValue('/project/dist/dialog-export.ntpkg')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Browse…' }));
    await waitFor(() => expect(window.noveltea.selectPackageOutputPath).toHaveBeenCalled());
    expect(screen.getByDisplayValue('/project/custom/dialog-export.ntpkg')).toBeInTheDocument();
    await waitFor(() =>
      expect(
        usePreferencesStore.getState().exportPreferences.profileOutputDirectories,
      ).toMatchObject({
        'project-id:dialog-export::runtime-package': '/project/custom/dialog-export.ntpkg',
      }),
    );
  });

  it('does not promote unsupported bare path-keyed output directories on open', async () => {
    usePreferencesStore.getState().setExportPreferences({
      profileOutputDirectories: {
        '/project/project.yaml::runtime-package': '/project/prior/game.ntpkg',
      },
    });
    renderExport(exportableProject(false), 'runtime');

    expect(screen.getByDisplayValue('/project/dist/dialog-export.ntpkg')).toBeInTheDocument();
    expect(usePreferencesStore.getState().exportPreferences.profileOutputDirectories).toEqual({});
  });

  it('creates a profile as Name + Platform followed by the shared profile editor', async () => {
    const project = exportableProject(false);
    admitNativeRendererCommandFixture(project);
    renderExport(project, 'platform');

    fireEvent.click(screen.getByRole('button', { name: 'Add profile' }));
    expect(screen.getByRole('heading', { name: 'New Export Profile' })).toBeInTheDocument();
    expect(screen.getByLabelText('Name')).toHaveValue('Windows');
    expect(screen.getByLabelText('Platform')).toHaveValue('windows');
    expect(
      (useProjectStore.getState().document as ReturnType<typeof exportableProject>).export.profiles,
    ).toEqual([]);

    fireEvent.click(screen.getByRole('button', { name: 'Next' }));
    expect(screen.getByRole('heading', { name: 'Create Profile' })).toBeInTheDocument();
    expect(screen.getByText('Platform: Windows')).toBeInTheDocument();
    expect(screen.getByLabelText('Name')).toHaveValue('Windows');

    fireEvent.click(screen.getByRole('button', { name: 'Create Profile' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as ReturnType<typeof exportableProject>).export
          .profiles,
      ).toEqual([expect.objectContaining({ label: 'Windows', target: 'windows' })]),
    );
    expect(screen.getByRole('heading', { name: 'Windows' })).toBeInTheDocument();
  });

  it('edits an existing profile in-place and disables sidebar management until Done or Cancel', async () => {
    const project = exportableProject();
    admitNativeRendererCommandFixture(project);
    renderExport(project, 'platform');

    fireEvent.click(screen.getByRole('button', { name: 'Edit Profile' }));
    expect(screen.getByRole('heading', { name: 'Edit Profile' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Add profile' })).toBeDisabled();
    const name = screen.getByLabelText('Name');
    fireEvent.change(name, { target: { value: 'Linux Shipping' } });
    fireEvent.click(screen.getByRole('button', { name: 'Done' }));

    await waitFor(() =>
      expect(screen.getByRole('heading', { name: 'Linux Shipping' })).toBeInTheDocument(),
    );
    expect(screen.getByRole('button', { name: 'Add profile' })).toBeEnabled();
    expect(
      (useProjectStore.getState().document as ReturnType<typeof exportableProject>).export
        .profiles[0]?.label,
    ).toBe('Linux Shipping');
  });

  it('derives output from the current profile name until the user chooses a custom path', async () => {
    const project = exportableProject();
    admitNativeRendererCommandFixture(project);
    renderExport(project, 'platform');

    expect(screen.getByLabelText('Output directory')).toHaveValue('/project/dist/linux');
    fireEvent.click(screen.getByRole('button', { name: 'Edit Profile' }));
    fireEvent.change(screen.getByLabelText('Name'), { target: { value: 'Linux Shipping' } });
    fireEvent.click(screen.getByRole('button', { name: 'Done' }));
    await waitFor(() =>
      expect(screen.getByLabelText('Output directory')).toHaveValue('/project/dist/linux-shipping'),
    );

    fireEvent.change(screen.getByLabelText('Output directory'), {
      target: { value: '/custom/linux-output' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Edit Profile' }));
    fireEvent.change(screen.getByLabelText('Name'), { target: { value: 'Linux Renamed' } });
    fireEvent.click(screen.getByRole('button', { name: 'Done' }));
    await waitFor(() =>
      expect(screen.getByLabelText('Output directory')).toHaveValue('/custom/linux-output'),
    );
  });

  it('keeps Web base-path text editable but refuses Done until it is valid', async () => {
    const project = exportableProject();
    const web = defaultPlatformExportProfile('web');
    project.export.profiles = [web];
    admitNativeRendererCommandFixture(project);
    renderExport(project, 'platform');

    fireEvent.click(screen.getByRole('button', { name: 'Edit Profile' }));
    const input = screen.getByLabelText('Base path');
    fireEvent.change(input, { target: { value: '/game' } });
    expect(input).toHaveValue('/game');
    expect(
      screen.getByText('Base path must begin and end with / (for example /game/).'),
    ).toBeVisible();
    expect(screen.getByRole('button', { name: 'Done' })).toBeDisabled();

    fireEvent.change(input, { target: { value: '/game/' } });
    expect(screen.getByRole('button', { name: 'Done' })).toBeEnabled();
    fireEvent.click(screen.getByRole('button', { name: 'Done' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as ReturnType<typeof exportableProject>).export
          .profiles[0],
      ).toMatchObject({ web: { basePath: '/game/' } }),
    );
  });

  it('requires interactive acknowledgement before exporting localization warnings', async () => {
    const project = exportableProject(false);
    project.localization.locales.fr = { supported: true, parentLocale: null, fontStack: null };
    project.export.runtime.localization = {
      locales: ['fr'],
      defaultLocale: 'fr',
      quality: 'release',
    };
    const confirm = vi.spyOn(window, 'confirm').mockReturnValue(false);
    const nativePrepare = window.noveltea.nativeProjectPrepareExport;
    Object.defineProperty(window.noveltea, 'nativeProjectPrepareExport', {
      configurable: true,
      value: vi.fn(async (...args: Parameters<typeof nativePrepare>) => {
        const result = await nativePrepare(...args);
        if (
          result.status === 'cancelled' ||
          result.status === 'needs-save' ||
          result.status === 'superseded'
        )
          return result;
        const warning = {
          code: 'localization.export.message_missing',
          severity: 'warning' as const,
          path: '/localization/translations/fr/missing',
          message: 'French fallback retains source text.',
        };
        return {
          ...result,
          assessment: {
            ...result.assessment,
            diagnostics: [...result.assessment.diagnostics, warning],
            runtimeDiagnostics: [...result.assessment.runtimeDiagnostics, warning],
          },
        };
      }),
    });
    vi.mocked(window.noveltea.nativeProjectExportPackage).mockResolvedValue({
      ok: true,
      success: true,
      diagnostics: [],
      byteCount: 256,
      manifest: { format: 'noveltea.runtime-package', entries: [] },
    });
    renderExport(project, 'runtime');

    expect(await screen.findByText(/Source fallback retained:/)).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Export' }));
    await waitFor(() =>
      expect(confirm).toHaveBeenCalledWith(
        expect.stringContaining('localization quality warning(s)'),
      ),
    );

    confirm.mockReturnValue(true);
    fireEvent.click(screen.getByRole('button', { name: 'Export' }));
    await waitFor(() =>
      expect(window.noveltea.nativeProjectExportPackage).toHaveBeenCalledTimes(1),
    );
    confirm.mockRestore();
  });

  it('shows exceptional package controls only in Developer Mode', () => {
    const project = exportableProject();
    const first = renderExport(project);
    expect(screen.queryByText('Exclude Unused Assets')).not.toBeInTheDocument();
    first.unmount();

    usePreferencesStore.getState().setDeveloperMode(true);
    renderExport(project);
    expect(screen.getByText('Exclude Unused Assets')).toBeInTheDocument();
    expect(screen.getByRole('checkbox', { name: 'Exclude Unused Assets' })).toBeChecked();
  });

  it('uses the application template cache without rechecking on profile switches or remounts', async () => {
    const installed = installedLinuxTemplate();
    useTemplateRegistryStore.setState({
      templates: [installed],
      loaded: true,
      loading: false,
      error: null,
    });
    const project = exportableProject();
    const linux = project.export.profiles[0]!;
    const windows = defaultPlatformExportProfile('windows');
    project.export.profiles = [linux, windows];

    const first = renderExport(project, 'platform');
    expect(await screen.findByText('linux-x64@build-1')).toBeInTheDocument();
    expect(window.noveltea.listPlayerTemplates).not.toHaveBeenCalled();
    expect(window.noveltea.resolvePlayerTemplate).not.toHaveBeenCalled();

    fireEvent.click(screen.getByRole('button', { name: /Windows/ }));
    expect(await screen.findByRole('button', { name: 'Download' })).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: /Linux/ }));
    expect(screen.getByText('linux-x64@build-1')).toBeInTheDocument();
    expect(window.noveltea.listPlayerTemplates).not.toHaveBeenCalled();
    expect(window.noveltea.resolvePlayerTemplate).not.toHaveBeenCalled();

    first.unmount();
    renderExport(project, 'platform');
    expect(await screen.findByText('linux-x64@build-1')).toBeInTheDocument();
    expect(window.noveltea.listPlayerTemplates).not.toHaveBeenCalled();
    expect(window.noveltea.resolvePlayerTemplate).not.toHaveBeenCalled();
  });

  it('restores the last selected export profile after the Export tab remounts', async () => {
    const project = exportableProject();
    const linux = project.export.profiles[0]!;
    const windows = defaultPlatformExportProfile('windows');
    project.export.profiles = [linux, windows];

    const first = renderExport(project, 'platform');
    fireEvent.click(await screen.findByRole('button', { name: /Windows/ }));
    expect(screen.getByRole('heading', { name: 'Windows' })).toBeInTheDocument();
    expect(usePreferencesStore.getState().exportPreferences.selectedProfileIds).toMatchObject({
      'project-id:dialog-export': windows.id,
    });
    first.unmount();

    renderExport(project, 'platform');
    expect(await screen.findByRole('heading', { name: 'Windows' })).toBeInTheDocument();
  });

  it('keeps the Export action label stable while a developer packaging change is reassessed', async () => {
    usePreferencesStore.getState().setDeveloperMode(true);
    renderExport(exportableProject(), 'runtime');
    const toggle = await screen.findByRole('checkbox', { name: 'Exclude Unused Assets' });
    expect(await screen.findByRole('button', { name: 'Export' })).toBeInTheDocument();

    fireEvent.click(toggle);

    expect(screen.getByRole('button', { name: 'Export' })).toBeInTheDocument();
    expect(screen.queryByText('Checking Readiness…')).not.toBeInTheDocument();
    expect(screen.queryByText('Fix Errors Before Export')).not.toBeInTheDocument();
  });

  it('shows Download and Install actions inline when no compatible template is installed', async () => {
    renderExport(exportableProject(), 'platform');
    expect(await screen.findByRole('button', { name: 'Download' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Install…' })).toBeInTheDocument();
    expect(screen.getByText('A compatible installed player template is required.')).toBeVisible();
  });

  it('automatically uses the sole compatible template and only shows a chooser when needed', async () => {
    const installed = installedLinuxTemplate();
    useTemplateRegistryStore.setState({
      templates: [installed],
      loaded: true,
      loading: false,
      error: null,
    });
    renderExport(exportableProject(), 'platform');

    expect(await screen.findByText('linux-x64@build-1')).toBeInTheDocument();
    expect(screen.queryByRole('combobox', { name: /template/i })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Download' })).not.toBeInTheDocument();
  });

  it('forwards identity acknowledgement without granting unrequested localization overrides', async () => {
    useTemplateRegistryStore.setState({
      templates: [installedLinuxTemplate()],
      loaded: true,
      loading: false,
      error: null,
    });
    const project = exportableProject();
    project.settings.app!.applicationId = 'org.example.changed';
    project.settings.app!.saveNamespace = 'changed-save';
    project.editor = {
      ...project.editor,
      lastSuccessfulPlatformExportIdentity: {
        applicationId: 'org.example.previous',
        saveNamespace: 'previous-save',
        completedAt: '2026-12-01T00:00:00.000Z',
      },
    };
    renderExport(project, 'platform');
    const exportButton = screen.getByRole('button', { name: 'Export' });
    await waitFor(() => expect(exportButton).toBeEnabled());
    fireEvent.click(exportButton);
    expect(await screen.findByText('Confirm application identity change')).toBeInTheDocument();
    expect(window.noveltea.exportProjectToPlatform).not.toHaveBeenCalled();
    fireEvent.click(screen.getByRole('button', { name: 'Continue Export' }));
    await waitFor(() =>
      expect(window.noveltea.exportProjectToPlatform).toHaveBeenCalledWith(
        expect.any(String),
        expect.objectContaining({
          allowIdentityChange: true,
          allowLocalizationWarnings: false,
        }),
      ),
    );
  });

  it('populates signing identities from the shared user export configuration', async () => {
    vi.mocked(window.noveltea.loadUserExportConfig).mockResolvedValue({
      toolchains: {},
      signingProfiles: [
        {
          id: 'windows-release',
          label: 'Windows Release Certificate',
          target: 'windows',
          command: 'signtool',
          args: ['sign', '{executable}'],
          verifyCommand: 'signtool',
          verifyArgs: ['verify', '{executable}'],
        },
      ],
    });
    const project = exportableProject();
    const windows = defaultPlatformExportProfile('windows');
    project.export.profiles = [windows];
    renderExport(project, 'platform');

    const signing = await screen.findByLabelText('Signing identity');
    expect(signing).toHaveTextContent('Windows Release Certificate');
    expect(signing).toHaveTextContent('None / Unsigned');
  });
});
