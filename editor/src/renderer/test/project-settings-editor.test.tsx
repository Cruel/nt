import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import { ProjectSettingsEditor } from '@/editors/project/ProjectSettingsEditor';
import { installNativeValidationFixture } from '../test-support/native-validation-fixture';
import { useCommandStore } from '@/commands/command-store';
import {
  configurationTabShowsDirty,
  startProjectConfigurationAutosave,
  useConfigurationAutosaveStatus,
} from '@/project/project-configuration-autosave';
import { useProjectStore } from '@/project/project-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { invokeWorkbenchTargetHandler } from '@/workbench/workbench-navigation';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import { selectPendingSaveUnitIds, usePendingInputStore } from '@/workbench/pending-input-store';
import { getTabDirtyState } from '@/workbench/dirty-state';
import { captureWorkbenchTabState, clearWorkbenchTabStates } from '@/workbench/workbench-tab-state';
import {
  buildEditorProjectStateSnapshot,
  currentRecoveryDirtySaveUnitIds,
  setLoadedEditorProjectState,
} from '@/workbench/project-editor-state';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultSceneData } from '../../shared/project-schema/authoring-scenes';
import { defaultDialogueData } from '../../shared/project-schema/authoring-dialogues';
import { defaultInteractableData } from '../../shared/project-schema/authoring-interactables';
import { emptyEditorProjectState } from '../../shared/project-schema/editor-project-state';
import { defaultPlatformExportProfile } from '../../shared/project-schema/platform-export-contracts';
import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';

vi.mock('@/components/source/SourceEditor', () => ({
  SourceEditor: ({
    value,
    onChange,
    className,
  }: {
    value: string;
    onChange?: (value: string) => void;
    className?: string;
  }) => (
    <textarea
      aria-label="source-editor"
      className={className}
      value={value}
      onChange={(event) => onChange?.(event.currentTarget.value)}
    />
  ),
}));

const tab: WorkbenchTab = {
  id: 'tab:project-settings',
  title: 'Project Settings',
  editorType: 'project-settings',
  resource: { kind: 'project', stableId: 'project:settings' },
};

function selectProjectSettingsCategory(name: string) {
  fireEvent.click(
    within(screen.getByRole('navigation', { name: 'Project settings categories' })).getByRole(
      'button',
      { name },
    ),
  );
}

function project() {
  const next = createAuthoringProject({ name: 'Old Title' });
  next.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
  next.scenes.opening = {
    id: 'opening',
    label: 'Opening Scene',
    data: defaultSceneData('Opening Scene'),
  };
  next.dialogues.intro = {
    id: 'intro',
    label: 'Intro Dialogue',
    data: defaultDialogueData('Intro Dialogue'),
  };
  next.scripts.boot = {
    id: 'boot',
    label: 'Boot Script',
    data: {
      kind: 'script-module',
      source: { kind: 'project-file', path: 'scripts/bootstrap.lua' },
    },
  };
  next.layouts.main = { id: 'main', label: 'Main Layout', data: defaultLayoutData('Main Layout') };
  next.interactables.coin = {
    id: 'coin',
    label: 'Coin',
    data: defaultInteractableData('Coin'),
  };
  const credits = defaultInteractableData('Credits');
  credits.stackable = true;
  credits.stackLimit = 10;
  next.interactables.credits = { id: 'credits', label: 'Credits', data: credits };
  next.assets['main-font'] = {
    id: 'main-font',
    label: 'Main Font',
    data: {
      kind: 'font',
      source: { type: 'project-file', path: 'assets/fonts/main.ttf' },
      aliases: [],
      extension: '.ttf',
      imageMetadata: null,
    },
  };
  next.typography = {
    fontFamilies: {
      'main-font': {
        regular: { $ref: { collection: 'assets', id: 'main-font' } },
        syntheticStyles: true,
      },
    },
    fallbackFontStack: [],
    styles: {},
  };
  next.assets.logo = {
    id: 'logo',
    label: 'Logo',
    data: {
      kind: 'image',
      source: { type: 'project-file', path: 'assets/images/logo.png' },
      aliases: [],
      extension: '.png',
      imageMetadata: { width: 1024, height: 1024, hasAlpha: true, orientation: 1 },
    },
  };
  next.assets.pointer = {
    id: 'pointer',
    label: 'Pointer Cursor',
    data: {
      kind: 'image',
      source: { type: 'project-file', path: 'assets/images/pointer.png' },
      aliases: [],
      extension: '.png',
      imageMetadata: { width: 32, height: 24, hasAlpha: true, orientation: 1 },
    },
  };
  return next;
}

function currentRoomNavigationTransition() {
  return (useProjectStore.getState().document as ReturnType<typeof project> | null)?.settings
    .presentation.roomNavigationTransition;
}

beforeEach(() => {
  vi.clearAllMocks();
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  useWorkbenchStore.getState().resetWorkbench();
  useDraftDirtyStore.getState().resetDraftDirty();
  usePendingInputStore.getState().resetPendingInputs();
  clearWorkbenchTabStates();
  setLoadedEditorProjectState(emptyEditorProjectState());
});

describe('ProjectSettingsEditor', () => {
  it('authors Profile declarations, typed defaults and custom input actions through native history', async () => {
    const source = project();
    source.localization.messages['message-ending'] = {
      kind: 'named',
      key: 'ui.ending',
      source: 'Ending',
    };
    admitNativeRendererCommandFixture(source);
    const current = () => useProjectStore.getState().document as typeof source;
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Profiles');
    fireEvent.click(screen.getByRole('switch', { name: 'Allow multiple Player Profiles' }));
    fireEvent.change(screen.getByLabelText('Unlock ID'), { target: { value: 'ending-a' } });
    fireEvent.click(screen.getByRole('button', { name: 'Add Unlock' }));
    await waitFor(() => expect(current().unlocks?.['ending-a']).toEqual({ kind: 'custom' }));
    fireEvent.change(screen.getByLabelText('Category'), { target: { value: 'ending' } });
    fireEvent.change(screen.getByLabelText('Title Message'), { target: { value: 'ui.ending' } });
    fireEvent.change(screen.getByLabelText('Asset'), { target: { value: 'logo' } });
    fireEvent.change(screen.getByLabelText('Property ID'), { target: { value: 'visits' } });
    fireEvent.click(screen.getByRole('button', { name: 'Add Property' }));
    await waitFor(() =>
      expect(current().profileProperties?.visits).toMatchObject({
        type: 'boolean',
        defaultValue: false,
      }),
    );
    fireEvent.change(screen.getByLabelText('State Shape type'), { target: { value: 'integer' } });
    await waitFor(() =>
      expect(current().profileProperties?.visits).toMatchObject({
        type: 'integer',
        defaultValue: 0,
      }),
    );
    fireEvent.change(screen.getByLabelText('Default value (JSON)'), { target: { value: '7' } });
    await waitFor(() => {
      expect(current().profiles).toEqual({ allowMultiple: false });
      expect(current().unlocks?.['ending-a']).toEqual({
        kind: 'ending',
        title: { $message: 'ui.ending' },
        asset: { $ref: { collection: 'assets', id: 'logo' } },
      });
      expect(current().profileProperties?.visits).toMatchObject({
        type: 'integer',
        defaultValue: 7,
      });
    });
    selectProjectSettingsCategory('Input Actions');
    fireEvent.change(screen.getByLabelText('Action ID'), { target: { value: 'inspect' } });
    fireEvent.click(screen.getByRole('button', { name: 'Add Action' }));
    await waitFor(() => expect(current().inputActions?.inspect).toEqual({}));
    fireEvent.change(screen.getByLabelText('Keyboard binding 1'), { target: { value: 'i' } });
    await waitFor(() => expect(current().inputActions?.inspect).toEqual({ keyboard: ['i'] }));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    await waitFor(() => expect(current().inputActions?.inspect).toEqual({}));
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    await waitFor(() => expect(current().inputActions?.inspect).toEqual({ keyboard: ['i'] }));
  });

  it('authors and clears an optional Dialogue metadata State Shape', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Runtime');
    const current = () =>
      (useProjectStore.getState().document as ReturnType<typeof project>).settings
        .dialogueLineMetaShape;
    const toggle = screen.getByRole('switch', {
      name: 'Declare Dialogue line metadata State Shape',
    });
    fireEvent.click(toggle);
    await waitFor(() => expect(current()).toEqual({ type: 'object', nullable: false, fields: {} }));
    fireEvent.change(screen.getByLabelText('Field ID'), { target: { value: 'speaker' } });
    fireEvent.click(screen.getByRole('button', { name: 'Add field' }));
    await waitFor(() =>
      expect(current()).toMatchObject({
        fields: { speaker: { required: true, shape: { type: 'string' } } },
      }),
    );
    fireEvent.click(toggle);
    await waitFor(() => expect(current()).toBeUndefined());
  });

  it('authors Rollback policy from sparse settings through native history', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Rollback');
    const current = () =>
      (useProjectStore.getState().document as ReturnType<typeof project>).settings.rollback;
    fireEvent.click(screen.getByRole('switch', { name: 'Enable Rollback' }));
    await waitFor(() => expect(current()).toEqual({ enabled: false }));
    fireEvent.change(screen.getByLabelText(/Maximum history steps/), { target: { value: '42' } });
    await waitFor(() => expect(current()).toMatchObject({ enabled: false, maxSteps: 42 }));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    await waitFor(() => expect(current()).toEqual({ enabled: false }));
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    await waitFor(() => expect(current()).toMatchObject({ maxSteps: 42 }));
  });

  it('never flashes the dirty tab marker through typing, native acknowledgment and scoped Save', async () => {
    const native = admitNativeRendererCommandFixture(project());
    const stop = startProjectConfigurationAutosave();
    function dirtyPresentation() {
      const current = useProjectStore.getState();
      const dirtyState = getTabDirtyState(
        tab,
        current.document,
        current.savedDocument,
        {},
        selectPendingSaveUnitIds({
          entriesBySaveUnitId: usePendingInputStore.getState().entriesBySaveUnitId,
        }),
        currentRecoveryDirtySaveUnitIds(),
      );
      return {
        underlyingDirty: dirtyState.dirty,
        displayedDirty: configurationTabShowsDirty(
          dirtyState,
          useConfigurationAutosaveStatus.getState(),
          current.projectInstanceId,
        ),
      };
    }
    try {
      render(<ProjectSettingsEditor tab={tab} />);
      const title = screen.getByLabelText('Project title');
      expect(dirtyPresentation()).toEqual({ underlyingDirty: false, displayedDirty: false });

      fireEvent.change(title, { target: { value: 'Old Title A' } });
      expect(title).toHaveValue('Old Title A');
      expect(useConfigurationAutosaveStatus.getState().pendingOwners).toContain('project:settings');
      expect(dirtyPresentation().displayedDirty).toBe(false);
      fireEvent.change(title, { target: { value: 'Old Title Again' } });
      expect(dirtyPresentation().displayedDirty).toBe(false);

      await waitFor(
        () =>
          expect(
            (useProjectStore.getState().document as ReturnType<typeof project>).project.name,
          ).toBe('Old Title Again'),
        { timeout: 5000 },
      );
      expect(dirtyPresentation()).toEqual({ underlyingDirty: true, displayedDirty: false });
      expect(native.save).not.toHaveBeenCalled();

      await waitFor(() => expect(native.save).toHaveBeenCalledTimes(1), { timeout: 5000 });
      await waitFor(
        () =>
          expect(dirtyPresentation()).toEqual({
            underlyingDirty: false,
            displayedDirty: false,
          }),
        { timeout: 5000 },
      );
      expect(
        (useProjectStore.getState().savedDocument as ReturnType<typeof project>).project.name,
      ).toBe('Old Title Again');
    } finally {
      stop();
    }
  });

  it('explains a native autosave failure in the editor until a subsequent Save succeeds', async () => {
    const native = admitNativeRendererCommandFixture(project());
    native.save.mockResolvedValueOnce({
      accepted: false,
      error: 'Project settings disk permission denied',
      diagnosticsAdded: [],
      commentImpacts: [],
    } as never);
    const stop = startProjectConfigurationAutosave();
    try {
      render(<ProjectSettingsEditor tab={tab} />);
      fireEvent.change(screen.getByLabelText('Project title'), {
        target: { value: 'Unsaved Title' },
      });
      await waitFor(() => expect(native.save).toHaveBeenCalledTimes(1), { timeout: 5000 });
      await waitFor(
        () =>
          expect(
            useConfigurationAutosaveStatus.getState().errorsByOwner['project:settings'],
          ).toContain('Project settings disk permission denied'),
        { timeout: 5000 },
      );
      await waitFor(
        () =>
          expect(screen.getByRole('alert')).toHaveTextContent(
            'Project settings disk permission denied',
          ),
        { timeout: 5000 },
      );
      fireEvent.change(screen.getByLabelText('Project title'), {
        target: { value: 'Saved Title' },
      });
      expect(screen.getByRole('alert')).toHaveTextContent(
        'Project settings disk permission denied',
      );
      await waitFor(() => expect(native.save).toHaveBeenCalledTimes(2), { timeout: 5000 });
      await waitFor(() => expect(screen.queryByRole('alert')).not.toBeInTheDocument(), {
        timeout: 5000,
      });
      expect(
        (useProjectStore.getState().savedDocument as ReturnType<typeof project>).project.name,
      ).toBe('Saved Title');
    } finally {
      stop();
    }
  });

  it('autosaves an actual Project Settings field after native acknowledgment', async () => {
    const native = admitNativeRendererCommandFixture(project());
    const stop = startProjectConfigurationAutosave();
    try {
      render(<ProjectSettingsEditor tab={tab} />);
      selectProjectSettingsCategory('Display');
      fireEvent.change(screen.getByLabelText('Presentation bar color'), {
        target: { value: '#aabbcc' },
      });
      await waitFor(() => {
        expect(
          (useProjectStore.getState().document as ReturnType<typeof project>).settings.display
            .barColor,
        ).toBe('#aabbcc');
      });
      await waitFor(() => expect(native.save).toHaveBeenCalledTimes(1), { timeout: 5000 });
      expect(native.save.mock.calls[0]?.[2]).toBe('project:settings');
      expect(
        (useProjectStore.getState().savedDocument as ReturnType<typeof project>).settings.display
          .barColor,
      ).toBe('#aabbcc');
      expect(
        buildEditorProjectStateSnapshot().recovery.saveUnitsById['project:settings'],
      ).toBeUndefined();
    } finally {
      stop();
    }
  });

  it('paints Display and Accessibility edits while native is blocked and persists both without stale overwrite', async () => {
    const native = admitNativeRendererCommandFixture(project());
    const held = holdFirstNativeProjectPatch();
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Display');

    const barColor = screen.getByLabelText('Presentation bar color');
    fireEvent.change(barColor, { target: { value: '#123abc' } });
    expect(barColor).toHaveValue('#123abc');
    await waitFor(() => expect(held.isHeld()).toBe(true));
    const minimum = screen.getByLabelText('UI scale minimum');
    fireEvent.change(minimum, { target: { value: '0.75' } });
    expect(minimum).toHaveValue('0.75');
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<typeof project>;
      expect(current.settings.display.barColor).toBe('#123abc');
      expect(current.settings.accessibility.uiScale.minimum).toBe(0.75);
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(2);
  });
  it('keeps Asset Memory policy creation and duplicate IDs immediate while native acknowledgment is held', async () => {
    const native = admitNativeRendererCommandFixture(project());
    const held = holdFirstNativeProjectPatch();
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Asset Memory');

    fireEvent.click(screen.getByRole('button', { name: 'Add Policy' }));
    expect(screen.getByRole('button', { name: 'New Policy memory-policy' })).toBeInTheDocument();
    await waitFor(() => expect(held.isHeld()).toBe(true));
    fireEvent.click(screen.getByRole('button', { name: 'Duplicate' }));
    expect(
      screen.getByRole('button', { name: 'New Policy (2) memory-policy-2' }),
    ).toBeInTheDocument();
    expect(native.patch).not.toHaveBeenCalled();
    await act(async () => held.release());
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<typeof project>;
      expect(current.export.assetMemoryPolicies.map((item) => item.id)).toEqual([
        'memory-policy',
        'memory-policy-2',
      ]);
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(2);
  });
  it('displays native settings diagnostics while preserving pending numeric input without legacy validation', async () => {
    admitNativeRendererCommandFixture(project(), 'native-settings');
    useCommandStore.getState().enableNativeCommandMode(2);
    const settings = await import('../../shared/project-schema/authoring-project-settings');
    const poison = () => {
      throw new Error('Legacy Settings authority invoked');
    };
    const validate = vi
      .spyOn(settings, 'validateProjectSettingsAuthoringState')
      .mockImplementation(poison);
    installNativeValidationFixture(
      vi.fn().mockResolvedValue({
        ok: true,
        success: false,
        diagnostics: [
          {
            code: 'native.settings.version',
            severity: 'error',
            path: '/project/version',
            message: 'Native version diagnostic',
          },
        ],
      }),
    );
    const view = render(<ProjectSettingsEditor tab={tab} />);
    await waitFor(() =>
      expect(screen.getByLabelText('Version')).toHaveAttribute('aria-invalid', 'true'),
    );
    selectProjectSettingsCategory('Display');
    fireEvent.change(screen.getByLabelText('UI scale minimum'), { target: { value: '1.' } });
    expect(screen.getByLabelText('UI scale minimum')).toHaveValue('1.');
    expect(
      buildEditorProjectStateSnapshot().recovery.saveUnitsById['project:settings']
        ?.pendingRawInputByPath,
    ).toMatchObject({ '/settings/accessibility/uiScale/minimum': { value: '1.' } });
    expect(useProjectStore.getState().document).toMatchObject({
      settings: { accessibility: { uiScale: { minimum: 1 } } },
    });
    expect(validate).not.toHaveBeenCalled();
    view.unmount();
    validate.mockRestore();
    Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
  });
  it('merges asynchronously verified notices into current Project settings without restoring removed entries', async () => {
    const source = project();
    source.settings.distributionNotices = [{ path: 'support/licenses/old.txt' }];
    admitNativeRendererCommandFixture(source, 'project-a');
    let finishInspection!: (value: { path: string; exists: boolean }) => void;
    vi.mocked(window.noveltea.inspectProjectAttachmentFile).mockImplementation(
      () =>
        new Promise((resolve) => {
          finishInspection = resolve;
        }),
    );
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Distribution Notices');
    fireEvent.change(screen.getByLabelText('Project-relative notice path'), {
      target: { value: 'support/licenses/new.txt' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add notice' }));
    expect(screen.getByRole('button', { name: 'Add notice' })).toBeDisabled();
    fireEvent.click(screen.getByRole('button', { name: 'Remove' }));
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<typeof project>;
      expect(current.settings.distributionNotices).toEqual([]);
    });
    await act(async () => {
      finishInspection({ path: 'support/licenses/new.txt', exists: true });
    });
    expect(
      (useProjectStore.getState().document as ReturnType<typeof project>).settings
        .distributionNotices,
    ).toEqual([{ path: 'support/licenses/new.txt' }]);
  });

  it('discards an inspected notice when the Project instance changes before completion', async () => {
    admitNativeRendererCommandFixture(project(), 'project-a');
    let finishInspection!: (value: { path: string; exists: boolean }) => void;
    vi.mocked(window.noveltea.inspectProjectAttachmentFile).mockImplementation(
      () =>
        new Promise((resolve) => {
          finishInspection = resolve;
        }),
    );
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Distribution Notices');
    fireEvent.change(screen.getByLabelText('Project-relative notice path'), {
      target: { value: 'support/licenses/stale.txt' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add notice' }));
    await act(() => admitNativeRendererCommandFixture(project(), 'project-b'));
    await act(async () => {
      finishInspection({ path: 'support/licenses/stale.txt', exists: true });
    });
    expect(
      (useProjectStore.getState().document as ReturnType<typeof project>).settings
        .distributionNotices,
    ).toEqual([]);
  });

  it('authors reusable asset-memory policies and blocks deleting referenced policies', async () => {
    const source = project();
    source.export.assetMemoryPolicies = [
      { id: 'mobile', label: 'Mobile', basePreset: 'low', overrides: {} },
    ];
    const profile = defaultPlatformExportProfile('android');
    profile.label = 'Android Release';
    profile.assetMemory = { kind: 'policy', policyId: 'mobile' };
    source.export.profiles = [profile];
    admitNativeRendererCommandFixture(source);
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Asset Memory');

    expect(screen.getByRole('button', { name: 'Delete' })).toBeDisabled();
    expect(screen.getByRole('cell', { name: 'Desktop' })).toBeInTheDocument();
    expect(screen.getByRole('cell', { name: 'Android' })).toBeInTheDocument();
    expect(screen.getByRole('cell', { name: 'Web' })).toBeInTheDocument();

    const overrideSwitches = screen.getAllByRole('switch');
    fireEvent.click(overrideSwitches[1]!);
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<typeof project>;
      expect(current.export.assetMemoryPolicies[0]?.overrides.gpuBytes).toBe(640 * 1024 * 1024);
    });
    expect(screen.getByLabelText('GPU MiB')).toHaveValue(640);

    fireEvent.click(screen.getAllByRole('switch')[4]!);
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<typeof project>;
      expect(current.export.assetMemoryPolicies[0]?.overrides.warmPreparedCpuBytes).toBe(
        13_421_772,
      );
    });
    expect(screen.getByLabelText('Warm prepared CPU MiB')).toBeEnabled();
  });

  it('restores the selected category on the first remount render', () => {
    admitNativeRendererCommandFixture(project());
    const firstRender = render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Display');

    act(() => {
      captureWorkbenchTabState(tab.id);
    });
    firstRender.unmount();

    render(<ProjectSettingsEditor tab={tab} />);
    expect(screen.getByRole('button', { name: 'Display' })).toHaveAttribute('aria-current', 'page');
    expect(screen.getByRole('button', { name: 'General' })).not.toHaveAttribute(
      'aria-current',
      'page',
    );
  });

  it('selects the owning category for a project settings target', () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);

    act(() => {
      invokeWorkbenchTargetHandler(tab.id, {
        id: 'projectSettings.field.appDisplayName',
        requestId: 1,
      });
    });

    expect(screen.getByRole('button', { name: 'App Identity' })).toHaveAttribute(
      'aria-current',
      'page',
    );
    expect(screen.getByLabelText('Display name')).toBeInTheDocument();
  });

  it('authors Project cursor defaults and named cursor definitions', async () => {
    admitNativeRendererCommandFixture(project());

    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Cursors');

    expect(screen.getByText('Named Cursors')).toBeInTheDocument();
    expect(screen.getByLabelText('Default')).toHaveValue('system:default');
    expect(screen.getByLabelText('Pointer')).toHaveValue('system:pointer');
    expect(screen.getByLabelText('Hotspot')).toHaveValue('inherit:pointer');

    fireEvent.click(screen.getByRole('button', { name: 'Add Cursor' }));
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<typeof project>;
      expect(current.settings.cursors.named).toEqual([
        {
          id: 'cursor',
          image: { $ref: { collection: 'assets', id: 'pointer' } },
          hotspotX: 0,
          hotspotY: 0,
        },
      ]);
    });

    expect(screen.getByText('32×24 source pixels')).toBeInTheDocument();
    expect(screen.getByLabelText('Hotspot 0, 0')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Test Cursor' })).toBeInTheDocument();

    fireEvent.change(screen.getByLabelText('Pointer'), { target: { value: 'named:cursor' } });
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<typeof project>;
      expect(current.settings.cursors.defaults.pointer).toEqual({ kind: 'named', id: 'cursor' });
    });
  });

  it('authors semantic Purpose mixing and Voice ducking from the Audio category', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Audio');

    const musicVolume = screen.getByLabelText('Music volume');
    expect(musicVolume).toHaveValue('1');
    fireEvent.change(musicVolume, { target: { value: '0.65' } });
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as ReturnType<typeof project>).settings.audio.purposes
          .music.volume,
      ).toBe(0.65),
    );

    fireEvent.click(screen.getByRole('switch', { name: 'Ambience muted' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as ReturnType<typeof project>).settings.audio.purposes
          .ambience.muted,
      ).toBe(true),
    );

    fireEvent.click(screen.getByRole('switch', { name: 'Enabled' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as ReturnType<typeof project>).settings.audio
          .voiceDucking.enabled,
      ).toBe(true),
    );
    fireEvent.change(screen.getByLabelText('Music gain while Voice is active'), {
      target: { value: '0.3' },
    });
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as ReturnType<typeof project>).settings.audio
          .voiceDucking,
      ).toMatchObject({ enabled: true, musicGain: 0.3 }),
    );
    for (const [label, field, initial, value] of [
      ['Attack (ms)', 'attackMs', '80', '125'],
      ['Hold (ms)', 'holdMs', '100', '0'],
      ['Release (ms)', 'releaseMs', '350', '750'],
    ] as const) {
      const input = screen.getByLabelText(label);
      expect(input).toHaveValue(initial);
      fireEvent.change(input, { target: { value } });
      await waitFor(() =>
        expect(
          (useProjectStore.getState().document as ReturnType<typeof project>).settings.audio
            .voiceDucking[field],
        ).toBe(Number(value)),
      );
    }
    const attack = screen.getByLabelText('Attack (ms)');
    fireEvent.change(attack, { target: { value: '5001' } });
    expect(attack).toHaveAttribute('aria-invalid', 'true');
    expect(
      (useProjectStore.getState().document as ReturnType<typeof project>).settings.audio
        .voiceDucking.attackMs,
    ).toBe(125);
  });

  it('preserves inactive room transition fields while showing only active controls', async () => {
    const nextProject = project();
    nextProject.settings.presentation.roomNavigationTransition = {
      kind: 'cut',
      durationMs: 750,
      color: '#112233',
      skippable: true,
    };
    admitNativeRendererCommandFixture(nextProject);
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Transitions');

    const kind = screen.getByLabelText('Kind');
    expect(screen.queryByLabelText('Duration (ms)')).not.toBeInTheDocument();
    expect(screen.queryByText('Fade color')).not.toBeInTheDocument();

    fireEvent.change(kind, { target: { value: 'fade' } });
    await waitFor(() =>
      expect(currentRoomNavigationTransition()).toMatchObject({
        kind: 'fade',
        durationMs: 750,
        color: '#112233',
      }),
    );
    expect(screen.getByLabelText('Duration (ms)')).toBeInTheDocument();
    expect(screen.getByText('Fade color')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Choose fade color' })).toBeInTheDocument();

    fireEvent.change(kind, { target: { value: 'dissolve' } });
    await waitFor(() =>
      expect(currentRoomNavigationTransition()).toMatchObject({
        kind: 'dissolve',
        durationMs: 750,
        color: '#112233',
      }),
    );
    expect(screen.getByLabelText('Duration (ms)')).toBeInTheDocument();
    expect(screen.queryByText('Fade color')).not.toBeInTheDocument();

    fireEvent.change(kind, { target: { value: 'cut' } });
    await waitFor(() =>
      expect(currentRoomNavigationTransition()).toMatchObject({
        kind: 'cut',
        durationMs: 750,
        color: '#112233',
      }),
    );
    expect(screen.queryByLabelText('Duration (ms)')).not.toBeInTheDocument();

    fireEvent.change(kind, { target: { value: 'fade' } });
    await waitFor(() =>
      expect(currentRoomNavigationTransition()).toMatchObject({
        kind: 'fade',
        durationMs: 750,
        color: '#112233',
      }),
    );
    expect(screen.getByRole('button', { name: 'Choose fade color' })).toHaveTextContent('#112233');
  });
  it('keeps duration, skip and fade color responsive during a delayed native acknowledgment', async () => {
    const source = project();
    source.settings.presentation.roomNavigationTransition = {
      kind: 'fade',
      durationMs: 500,
      color: '#112233',
      skippable: true,
    };
    const native = admitNativeRendererCommandFixture(source);
    const realPatch = window.noveltea.nativeProjectPatch;
    let release: (() => void) | undefined;
    let first = true;
    Object.defineProperty(window.noveltea, 'nativeProjectPatch', {
      configurable: true,
      value: vi.fn((...args: Parameters<typeof realPatch>) => {
        if (!first) return realPatch(...args);
        first = false;
        return new Promise<Awaited<ReturnType<typeof realPatch>>>((resolve, reject) => {
          release = () => void Promise.resolve(realPatch(...args)).then(resolve, reject);
        });
      }),
    });
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Transitions');
    const duration = screen.getByLabelText('Duration (ms)');
    const skippable = screen.getByRole('switch', { name: 'Skippable' });
    fireEvent.change(duration, { target: { value: '750' } });
    await waitFor(() => expect(release).toBeTypeOf('function'));
    fireEvent.click(skippable);
    fireEvent.click(screen.getByRole('button', { name: 'Clear fade color' }));
    expect(duration).toHaveValue('750');
    expect(skippable).toHaveAttribute('aria-checked', 'false');
    expect(screen.getByRole('button', { name: 'Choose fade color' })).toHaveTextContent(
      'Project default',
    );
    expect(currentRoomNavigationTransition()).toMatchObject({
      durationMs: 500,
      skippable: true,
      color: '#112233',
    });
    expect(native.patch).not.toHaveBeenCalled();
    await act(async () => release!());
    await waitFor(() =>
      expect(currentRoomNavigationTransition()).toMatchObject({
        durationMs: 750,
        skippable: false,
        color: null,
      }),
    );
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(3);
  });

  it('writes metadata, entrypoint, and startup script directly through focused commands', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);

    expect(screen.getByRole('heading', { name: 'General' })).toBeInTheDocument();
    fireEvent.change(screen.getByLabelText('Project title'), { target: { value: 'New Title' } });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({ project: { name: 'New Title' } }),
    );

    fireEvent.click(screen.getByText('No entrypoint'));
    expect(await screen.findByText('Choose a project entrypoint')).toBeInTheDocument();
    fireEvent.click(screen.getByText('Foyer'));
    fireEvent.click(screen.getByText('Bootstrap'));
    expect(await screen.findByText('Choose Bootstrap Module')).toBeInTheDocument();
    fireEvent.click(screen.getByText('Boot Script'));
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        project: { name: 'New Title' },
        entrypoint: { kind: 'room', id: 'foyer' },
        bootstrapModule: { $ref: { collection: 'scripts', id: 'boot' } },
      }),
    );
    expect(useDraftDirtyStore.getState().entriesByKey).toEqual({});
    expect(useCommandStore.getState().history.entries.map((entry) => entry.type)).toEqual([
      'project.replaceAtPath',
      'project.setEntrypoint',
      'project.setBootstrapModule',
    ]);
    expect(useCommandStore.getState().history.entries).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          originSaveUnitId: 'project:settings',
          persistencePolicy: 'manual-save',
        }),
      ]),
    );
  });

  it('keeps representable semantic errors authoritative and visible through field diagnostics', async () => {
    admitNativeRendererCommandFixture(project());
    installNativeValidationFixture(
      vi.fn(async (_session: string, revision: number) => ({
        ok: true,
        success: true,
        diagnostics:
          revision === 0
            ? []
            : [
                '/project/version',
                '/settings/app/versionName',
                '/settings/app/shortName',
                '/settings/app/themeColor',
              ].map((path) => ({
                code: 'native.settings.invalid',
                severity: 'error' as const,
                path,
                message: 'Native settings validation failed.',
              })),
      })),
    );
    render(<ProjectSettingsEditor tab={tab} />);

    fireEvent.change(screen.getByLabelText('Version'), { target: { value: '' } });
    await waitFor(() => expect(screen.getByLabelText('Version')).toHaveValue(''));
    await waitFor(() =>
      expect(screen.getByLabelText('Version')).toHaveAttribute('aria-invalid', 'true'),
    );
    selectProjectSettingsCategory('App Identity');
    fireEvent.change(screen.getByLabelText('Version name'), { target: { value: '' } });
    await waitFor(() => expect(screen.getByLabelText('Version name')).toHaveValue(''));
    fireEvent.change(screen.getByLabelText('Short name'), { target: { value: 'Temporary' } });
    await waitFor(() => expect(screen.getByLabelText('Short name')).toHaveValue('Temporary'));
    fireEvent.change(screen.getByLabelText('Short name'), { target: { value: '' } });
    await waitFor(() => expect(screen.getByLabelText('Short name')).toHaveValue(''));
    fireEvent.change(screen.getByLabelText('Theme color'), { target: { value: 'not-a-color' } });

    expect(screen.getByLabelText('Version name')).toHaveValue('');
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        project: { version: '' },
        settings: { app: { versionName: '', shortName: '', themeColor: 'not-a-color' } },
      }),
    );
    expect(screen.getByLabelText('Version name')).toHaveAttribute('aria-invalid', 'true');
    expect(screen.getByLabelText('Short name')).toHaveAttribute('aria-invalid', 'true');
    expect(screen.getByLabelText('Theme color')).toHaveAttribute('aria-invalid', 'true');
    expect(screen.queryByText('Project settings could not be saved')).not.toBeInTheDocument();
    expect(useDraftDirtyStore.getState().entriesByKey).toEqual({});
  });

  it('preserves exact pending numeric text through recovery and clears it on a valid commit', async () => {
    admitNativeRendererCommandFixture(project());
    installNativeValidationFixture(
      vi.fn(async (_session: string, revision: number) => ({
        ok: true,
        success: true,
        diagnostics:
          revision >= 2
            ? [
                {
                  code: 'native.settings.range',
                  severity: 'error' as const,
                  path: '/settings/accessibility/uiScale/minimum',
                  message: 'Minimum UI scale exceeds maximum.',
                },
              ]
            : [],
      })),
    );
    const firstRender = render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Display');

    fireEvent.change(screen.getByLabelText('UI scale minimum'), { target: { value: '1.' } });
    await waitFor(() =>
      expect(
        usePendingInputStore.getState().entriesBySaveUnitId['project:settings']?.[
          '/settings/accessibility/uiScale/minimum'
        ],
      ).toEqual({ value: '1.', diagnosticCode: 'editor.pending-input.number.invalid' }),
    );
    expect(useProjectStore.getState().document).toMatchObject({
      settings: { accessibility: { uiScale: { minimum: 1 } } },
    });
    expect(
      getTabDirtyState(
        tab,
        useProjectStore.getState().document,
        useProjectStore.getState().savedDocument,
        {},
        selectPendingSaveUnitIds(usePendingInputStore.getState()),
      ),
    ).toMatchObject({ dirty: true, pendingInputDirty: true, saveUnitId: 'project:settings' });
    expect(
      buildEditorProjectStateSnapshot().recovery.saveUnitsById['project:settings']
        ?.pendingRawInputByPath,
    ).toEqual({
      '/settings/accessibility/uiScale/minimum': {
        value: '1.',
        diagnosticCode: 'editor.pending-input.number.invalid',
      },
    });

    firstRender.unmount();
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Display');
    expect(screen.getByLabelText('UI scale minimum')).toHaveValue('1.');
    expect(screen.getByLabelText('UI scale minimum')).toHaveAttribute('aria-invalid', 'true');

    fireEvent.change(screen.getByLabelText('UI scale minimum'), { target: { value: '0.5' } });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        settings: { accessibility: { uiScale: { minimum: 0.5 } } },
      }),
    );
    expect(usePendingInputStore.getState().entriesBySaveUnitId['project:settings']).toBeUndefined();
    expect(screen.getByLabelText('UI scale minimum')).toHaveValue('0.5');

    fireEvent.change(screen.getByLabelText('UI scale minimum'), { target: { value: '1.5' } });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        settings: { accessibility: { uiScale: { minimum: 1.5 } } },
      }),
    );
    expect(usePendingInputStore.getState().entriesBySaveUnitId['project:settings']).toBeUndefined();
    expect(screen.getByLabelText('UI scale minimum')).toHaveAttribute('aria-invalid', 'true');
  });
  it('commits valid and cleared integer settings without rejecting their own pending input', async () => {
    const native = admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('App Identity');
    const build = screen.getByLabelText('Build number');
    fireEvent.change(build, { target: { value: '-' } });
    expect(build).toHaveValue('-');
    expect(usePendingInputStore.getState().entriesBySaveUnitId['project:settings']).toHaveProperty(
      '/settings/app/buildNumber',
    );
    fireEvent.change(build, { target: { value: '23' } });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        settings: { app: { buildNumber: 23 } },
      }),
    );
    expect(native.patch).toHaveBeenCalled();
    expect(usePendingInputStore.getState().entriesBySaveUnitId['project:settings']).toBeUndefined();
    fireEvent.change(build, { target: { value: '' } });
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<typeof project>;
      expect(current.settings.app?.buildNumber).toBeUndefined();
    });
    expect(usePendingInputStore.getState().entriesBySaveUnitId['project:settings']).toBeUndefined();
  });

  it('changes reference resolution only after explicit valid confirmation', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Display');

    fireEvent.click(screen.getByRole('button', { name: 'Change Reference Resolution...' }));
    expect(screen.getByLabelText('Width')).toHaveValue('1920');
    expect(screen.getByLabelText('Height')).toHaveValue('1080');

    fireEvent.change(screen.getByLabelText('Width'), { target: { value: '0' } });
    expect(screen.getByRole('button', { name: 'Confirm Resolution Change' })).toBeDisabled();
    expect(useProjectStore.getState().document).toMatchObject({
      settings: {
        display: {
          referenceResolution: { width: 1920, height: 1080 },
          worldRasterPolicy: 'capped',
          barColor: '#000000',
        },
      },
    });

    fireEvent.change(screen.getByLabelText('Width'), { target: { value: '1280' } });
    fireEvent.change(screen.getByLabelText('Height'), { target: { value: '720' } });
    expect(useProjectStore.getState().document).toMatchObject({
      settings: { display: { referenceResolution: { width: 1920, height: 1080 } } },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Confirm Resolution Change' }));

    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        settings: {
          display: {
            referenceResolution: { width: 1280, height: 720 },
            worldRasterPolicy: 'capped',
            barColor: '#000000',
          },
        },
      }),
    );
    expect(useCommandStore.getState().history.entries.at(-1)).toMatchObject({
      type: 'project.setReferenceResolution',
      originSaveUnitId: 'project:settings',
      persistencePolicy: 'manual-save',
    });
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        settings: { display: { referenceResolution: { width: 1920, height: 1080 } } },
      }),
    );
  });

  it('uses standard Undo and Redo and survives editor remounts without a whole-form draft', async () => {
    admitNativeRendererCommandFixture(project());
    const firstRender = render(<ProjectSettingsEditor tab={tab} />);

    fireEvent.change(screen.getByLabelText('Project title'), {
      target: { value: 'Authoritative Title' },
    });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        project: { name: 'Authoritative Title' },
      }),
    );
    firstRender.unmount();
    render(<ProjectSettingsEditor tab={tab} />);
    expect(screen.getByLabelText('Project title')).toHaveValue('Authoritative Title');

    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    await waitFor(() => expect(screen.getByLabelText('Project title')).toHaveValue('Old Title'));
    await act(async () => {
      await useCommandStore.getState().redoAsync();
    });
    await waitFor(() =>
      expect(screen.getByLabelText('Project title')).toHaveValue('Authoritative Title'),
    );
  });

  it('chooses non-room project entrypoints and clears them through the selector immediately', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);

    fireEvent.click(screen.getByText('No entrypoint'));
    expect(await screen.findByText('Choose a project entrypoint')).toBeInTheDocument();
    expect(screen.getByText('Opening Scene')).toBeInTheDocument();
    expect(screen.getByText('Intro Dialogue')).toBeInTheDocument();
    expect(screen.queryByText('Boot Script')).not.toBeInTheDocument();
    expect(screen.queryByText('Logo')).not.toBeInTheDocument();

    fireEvent.click(screen.getByText('Opening Scene'));
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        entrypoint: { kind: 'scene', id: 'opening' },
      }),
    );

    fireEvent.click(screen.getByText('Clear'));
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({ entrypoint: null }),
    );
  });

  it('offers only empty-contract layouts for system roles', async () => {
    const document = project();
    document.layouts.stateful = {
      id: 'stateful',
      label: 'Stateful UI',
      data: defaultLayoutData('Stateful UI', 'document'),
    };
    admitNativeRendererCommandFixture(document);
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Runtime');
    fireEvent.click(screen.getByText('Built-in title screen'));
    expect(await screen.findByText('Choose Title screen')).toBeInTheDocument();
    expect(screen.getByText('Main Layout')).toBeInTheDocument();
    expect(screen.queryByText('Stateful UI')).not.toBeInTheDocument();
  });

  it('authors ordered Session Stages through the Project Settings Save owner', async () => {
    const next = project();
    next.stages.overlay = {
      id: 'overlay',
      label: 'Overlay',
      data: { kind: 'stage', space: 'canvas-2d', nodes: [] },
    };
    admitNativeRendererCommandFixture(next);
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Runtime');
    const add = screen.getByRole('button', { name: 'Add Session Stage' });
    fireEvent.click(add);
    const mounts = () => (useProjectStore.getState().document as typeof next).sessionStages;
    await waitFor(() => expect(mounts()?.[0]?.stage.$ref.id).toBe('overlay'));
    fireEvent.click(add);
    await waitFor(() =>
      expect(mounts()?.map((mount) => mount.slotId)).toEqual(['overlay', 'overlay-2']),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Move overlay-2 up' }));
    await waitFor(() =>
      expect(mounts()?.map((mount) => mount.slotId)).toEqual(['overlay-2', 'overlay']),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(mounts()?.map((mount) => mount.slotId)).toEqual(['overlay', 'overlay-2']);
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(mounts()?.map((mount) => mount.slotId)).toEqual(['overlay-2', 'overlay']);
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'project:settings',
    );
  });

  it('updates runtime defaults, title screen, and icon settings', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Runtime');

    fireEvent.click(screen.getByText('Built-in title screen'));
    expect(await screen.findByText('Choose Title screen')).toBeInTheDocument();
    fireEvent.click(screen.getByText('Main Layout'));
    expect(screen.getByRole('button', { name: 'Open Typography' })).toBeInTheDocument();
    fireEvent.change(screen.getByLabelText('Default Inventory Layout'), {
      target: { value: 'main' },
    });
    fireEvent.change(screen.getByLabelText('Default Verb Menu Layout'), {
      target: { value: 'main' },
    });
    selectProjectSettingsCategory('Title Screen');
    fireEvent.change(screen.getByLabelText('Title image'), { target: { value: 'logo' } });
    fireEvent.change(screen.getByLabelText('Start label'), { target: { value: 'Begin' } });
    selectProjectSettingsCategory('App Identity');
    fireEvent.change(screen.getByLabelText('Project icon'), { target: { value: 'logo' } });

    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        settings: {
          ui: { systemLayouts: { title: { $ref: { collection: 'layouts', id: 'main' } } } },
          inventory: {
            defaultLayout: { $ref: { collection: 'layouts', id: 'main' } },
          },
          interaction: {
            defaultVerbMenuLayout: { $ref: { collection: 'layouts', id: 'main' } },
          },
          titleScreen: {
            titleImage: { $ref: { collection: 'assets', id: 'logo' } },
            startLabel: 'Begin',
          },
          app: { icon: { $ref: { collection: 'assets', id: 'logo' } } },
        },
      }),
    );
  });

  it('authors starting contents for the single default Inventory', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Runtime');

    expect(screen.queryByLabelText('Player Inventory')).toBeNull();
    fireEvent.change(screen.getByLabelText('Inventory Interactable'), {
      target: { value: 'credits' },
    });
    fireEvent.change(screen.getByLabelText('New inventory quantity'), {
      target: { value: '4' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add' }));

    await waitFor(() => {
      const document = useProjectStore.getState().document;
      expect(document).toMatchObject({
        inventories: [{ id: 'inventory', label: 'Inventory' }],
        interactableInstances: {
          credits: {
            id: 'credits',
            definition: { $ref: { collection: 'interactables', id: 'credits' } },
            quantity: 4,
            location: {
              kind: 'inventory',
              inventory: { owner: { kind: 'project' }, inventoryId: 'inventory' },
            },
          },
        },
      });
    });

    // The shared numeric draft retains exact editing text, unlike a native
    // number input which normalizes intermediate representations.
    expect(screen.getByLabelText('Quantity for credits')).toHaveValue('4');
    fireEvent.click(screen.getByRole('button', { name: 'Remove' }));
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        interactableInstances: { credits: { location: { kind: 'unplaced' } } },
      }),
    );
  });

  it('keeps ComfyUI connection settings out of project settings', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Integrations');

    expect(screen.getByText('ComfyUI Workflows')).toBeInTheDocument();
    expect(screen.queryByLabelText('Enable ComfyUI integration')).not.toBeInTheDocument();
    expect(screen.queryByLabelText('Server URL')).not.toBeInTheDocument();
    expect(useProjectStore.getState().document).not.toMatchObject({
      settings: { comfyui: expect.anything() },
    });
  });

  it('shows a compact ComfyUI workflow summary and opens the manager', async () => {
    vi.mocked(window.noveltea.listComfyUiWorkflowLibrary).mockResolvedValue({
      ok: true,
      success: true,
      diagnostics: [],
      entries: [
        {
          source: 'project',
          workflowKey: 'project:broken.manifest.json',
          id: 'broken',
          label: 'Broken',
          classification: 'image.generate',
          manifestFile: 'broken.manifest.json',
          workflowFile: 'broken.workflow.json',
          manifestPath: '/mock/workflows/broken.manifest.json',
          workflowPath: '/mock/workflows/broken.workflow.json',
          active: false,
          overridden: false,
          offlineStatus: 'invalid',
          onlineStatus: 'unverified',
          runnable: true,
          repairable: true,
          diagnostics: [],
          verificationDiagnostics: [],
          capabilities: {
            canCopyToUser: true,
            canCopyToProject: false,
            canDelete: true,
            canRepair: true,
            canReveal: true,
          },
        },
      ],
      activeWorkflows: [],
      overriddenEntries: [],
      summary: {
        sources: [
          {
            source: 'project',
            root: '/mock/workflows',
            writable: true,
            available: true,
            workflowCount: 1,
            activeCount: 0,
            overriddenCount: 0,
            diagnostics: [],
          },
        ],
        totalCount: 3,
        activeCount: 2,
        overriddenCount: 0,
        invalidCount: 1,
        verifiedCount: 0,
        failedVerificationCount: 0,
      },
    });
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Integrations');

    expect(await screen.findByText('Total active workflows')).toBeInTheDocument();
    expect(screen.getByText('Project workflows')).toBeInTheDocument();
    expect(screen.getByText('Invalid project workflows')).toBeInTheDocument();
    expect(screen.queryByText('Import Workflow')).not.toBeInTheDocument();
    expect(screen.queryByText('Save Built-in Workflows to Project')).not.toBeInTheDocument();

    fireEvent.click(screen.getByText('Manage'));

    expect(useWorkbenchStore.getState().tabsById['tab:comfyui-workflows']).toMatchObject({
      title: 'ComfyUI Workflows',
      editorType: 'comfyui-workflows',
    });
  });

  it('configures Project-level video quality and maximum resolution defaults', async () => {
    admitNativeRendererCommandFixture(project());
    render(<ProjectSettingsEditor tab={tab} />);
    selectProjectSettingsCategory('Display');

    const qualitySelect = screen.getByLabelText('Quality');
    const maxResSelect = screen.getByLabelText('Maximum resolution');
    expect(qualitySelect).toHaveValue('high');
    expect(maxResSelect).toHaveValue('project');

    fireEvent.change(qualitySelect, { target: { value: 'lossless' } });
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as ReturnType<typeof project>).settings.video?.quality,
      ).toBe('lossless'),
    );
    expect(screen.getByText(/8-bit YUV 4:2:0/)).toBeVisible();

    fireEvent.change(maxResSelect, { target: { value: 'preset:1080p' } });
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as ReturnType<typeof project>).settings.video
          ?.maxResolution,
      ).toEqual({ kind: 'preset', preset: '1080p' }),
    );
  });
});
