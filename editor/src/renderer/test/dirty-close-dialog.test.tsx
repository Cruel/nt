import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { DirtyCloseDialog } from '@/workbench/DirtyCloseDialog';
import { useCloseGuardStore } from '@/workbench/close-guard-store';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import { usePendingInputStore } from '@/workbench/pending-input-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { ROOT_GROUP_ID } from '@/workbench/workbench-model';
import { useProjectStore } from '@/project/project-store';
import { useConfigurationAutosaveStatus } from '@/project/project-configuration-autosave';
import { buildProjectSettingsTab } from '@/workbench/editor-registry';
import { useProjectSourceStore } from '@/project/project-source-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { useCommandStore } from '@/commands/command-store';
import { projectEdits } from '@/commands/project-editing';
import { ProjectFieldInput } from '@/commands/use-project-field';
import { nativeFieldDraftKey } from '@/commands/native-field-drafts';
import {
  clearWorkbenchTabStates,
  setWorkbenchTabState,
  useWorkbenchTabStateStore,
} from '@/workbench/workbench-tab-state';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { toJsonValue } from '@/project/json-value';
import {
  buildEditorProjectStateSnapshot,
  setLoadedEditorProjectState,
} from '@/workbench/project-editor-state';
import { emptyEditorProjectState } from '../../shared/project-schema/editor-project-state';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { registerSpeculativeQueue } from '@/commands/speculative-gesture';

const tab: WorkbenchTab = {
  id: 'tab:rooms:foyer',
  title: 'foyer',
  editorType: 'room-detail',
  resource: {
    kind: 'record',
    stableId: 'record:rooms:foyer',
    collection: 'rooms',
    entityId: 'foyer',
  },
};

const kitchenTab: WorkbenchTab = {
  id: 'tab:rooms:kitchen',
  title: 'kitchen',
  editorType: 'room-detail',
  resource: {
    kind: 'record',
    stableId: 'record:rooms:kitchen',
    collection: 'rooms',
    entityId: 'kitchen',
  },
};

function openTestTab() {
  useWorkbenchStore.getState().openTab(tab);
}

function openTestTabs() {
  useWorkbenchStore.getState().openTab(tab);
  useWorkbenchStore.getState().openTab(kitchenTab);
}

function authoringProjectWithRooms(foyerLabel = 'Foyer', kitchenLabel = 'Kitchen') {
  const project = createAuthoringProject();
  project.rooms.foyer = {
    id: 'foyer',
    label: foyerLabel,
    data: defaultRoomData(foyerLabel),
  };
  project.rooms.kitchen = {
    id: 'kitchen',
    label: kitchenLabel,
    data: defaultRoomData(kitchenLabel),
  };
  return project;
}

async function nativeDirtyRooms(foyerLabel?: string, kitchenLabel?: string) {
  const native = admitNativeRendererCommandFixture(
    authoringProjectWithRooms(),
    'test-project-session',
  );
  for (const [roomId, label] of [
    ['foyer', foyerLabel],
    ['kitchen', kitchenLabel],
  ] as const) {
    if (label === undefined) continue;
    const result = await useCommandStore.getState().executeCommandAsync({
      type: 'project.replaceAtPath',
      label: `Rename ${roomId}`,
      payload: { path: `/rooms/${roomId}/label`, value: label },
      originSaveUnitId: `record:rooms:${roomId}`,
      persistencePolicy: 'manual-save',
    });
    if (!result.ok)
      throw new Error(
        `Native test fixture rejected ${roomId}: ${JSON.stringify(result.diagnostics)}`,
      );
  }
  return native;
}

beforeEach(() => {
  useWorkbenchStore.getState().resetWorkbench();
  useCloseGuardStore.getState().clearPendingClose();
  useDraftDirtyStore.getState().resetDraftDirty();
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  useProjectSourceStore.getState().clear();
  clearWorkbenchTabStates();
  setLoadedEditorProjectState(emptyEditorProjectState());
  useConfigurationAutosaveStatus.setState({
    projectInstanceId: null,
    pendingOwners: [],
    failedOwners: [],
    blockedOwners: [],
    recoveredOwners: [],
    errorsByOwner: {},
  });
  vi.clearAllMocks();
});

describe('dirty tab close guard', () => {
  it('deduplicates close requests while the same released gesture is flushing', async () => {
    admitNativeRendererCommandFixture(authoringProjectWithRooms());
    openTestTab();
    let pending = true;
    let finish!: () => void;
    const gate = new Promise<void>((resolve) => {
      finish = resolve;
    });
    const flush = vi.fn(async () => {
      await gate;
      pending = false;
    });
    const unregister = registerSpeculativeQueue({
      saveUnitId: 'record:rooms:foyer',
      pending: () => pending,
      flush,
      clear: () => undefined,
    });
    try {
      const close = () => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id);
      close();
      close();
      expect(flush).toHaveBeenCalledTimes(1);
      expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeDefined();
      finish();
      await waitFor(() => expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined());
    } finally {
      finish();
      unregister();
    }
  });

  it('does not close a reused tab ID in a different Project after a deferred close flush', async () => {
    admitNativeRendererCommandFixture(authoringProjectWithRooms());
    openTestTab();
    const oldInstance = useProjectStore.getState().projectInstanceId;
    let pending = true;
    let finish!: () => void;
    const gate = new Promise<void>((resolve) => {
      finish = resolve;
    });
    const flush = vi.fn(async () => {
      await gate;
      pending = false;
    });
    const unregister = registerSpeculativeQueue({
      saveUnitId: 'record:rooms:foyer',
      pending: () => pending,
      flush,
      clear: () => undefined,
    });
    try {
      useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id);
      expect(flush).toHaveBeenCalledTimes(1);
      useWorkbenchStore.getState().resetWorkbench();
      admitNativeRendererCommandFixture(authoringProjectWithRooms('New Project Foyer'));
      openTestTab();
      expect(useProjectStore.getState().projectInstanceId).not.toBe(oldInstance);
      await act(async () => {
        finish();
        await gate;
      });
      expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeDefined();
      expect(useCloseGuardStore.getState().pendingClose).toBeNull();
    } finally {
      finish();
      unregister();
    }
  });
  it("Don't Save waits for an already dispatched field before restoring the owner", async () => {
    const native = admitNativeRendererCommandFixture(authoringProjectWithRooms());
    openTestTab();
    const realPatch = window.noveltea.nativeProjectPatch;
    let release!: () => void;
    let started!: () => void;
    const ready = new Promise<void>((resolve) => {
      started = resolve;
    });
    let first = true;
    Object.defineProperty(window.noveltea, 'nativeProjectPatch', {
      configurable: true,
      value: vi.fn((...args: Parameters<typeof realPatch>) => {
        if (!first) return realPatch(...args);
        first = false;
        started();
        return new Promise<Awaited<ReturnType<typeof realPatch>>>((resolve, reject) => {
          release = () => void Promise.resolve(realPatch(...args)).then(resolve, reject);
        });
      }),
    });
    render(
      <>
        <ProjectFieldInput
          aria-label="Room name"
          tabId={tab.id}
          saveUnitId="record:rooms:foyer"
          path="/rooms/foyer/data/displayName"
          value="Foyer"
          label="Room name"
        />
        <DirtyCloseDialog />
      </>,
    );
    fireEvent.change(screen.getByRole('textbox', { name: 'Room name' }), {
      target: { value: 'Should be discarded' },
    });
    const flush = projectEdits.flush();
    await ready;
    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    fireEvent.click(screen.getByRole('button', { name: /don't save/i }));
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeDefined();
    await act(async () => {
      release();
      await flush;
    });
    await waitFor(() => expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined());
    expect(native.patch).toHaveBeenCalled();
    expect(useProjectStore.getState().document).toMatchObject({
      rooms: { foyer: { data: { displayName: 'Foyer' } } },
    });
  });
  it('closes one duplicate without prompt or shared draft loss, but prompts for the final view', async () => {
    admitNativeRendererCommandFixture(authoringProjectWithRooms());
    openTestTab();
    const duplicate: WorkbenchTab = { ...tab, id: 'duplicate-room' };
    useWorkbenchStore.getState().openTab(duplicate, { duplicate: true });
    const field = (tabId: string, name: string) => (
      <ProjectFieldInput
        aria-label={name}
        tabId={tabId}
        saveUnitId="record:rooms:foyer"
        path="/rooms/foyer/data/displayName"
        value="Foyer"
        label="Room name"
      />
    );
    const view = render(
      <>
        {field(tab.id, 'First room')}
        {field(duplicate.id, 'Second room')}
        <DirtyCloseDialog />
      </>,
    );
    fireEvent.change(screen.getByRole('textbox', { name: 'First room' }), {
      target: { value: 'Shared unsaved name' },
    });
    expect(screen.getByRole('textbox', { name: 'Second room' })).toHaveValue('Shared unsaved name');

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    expect(useCloseGuardStore.getState().pendingClose).toBeNull();
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
    expect(
      useDraftDirtyStore.getState().entriesByKey[
        nativeFieldDraftKey('record:rooms:foyer', '/rooms/foyer/data/displayName')
      ]?.tabId,
    ).toBe(duplicate.id);
    view.rerender(
      <>
        {field(duplicate.id, 'Second room')}
        <DirtyCloseDialog />
      </>,
    );
    expect(screen.getByRole('textbox', { name: 'Second room' })).toHaveValue('Shared unsaved name');

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, duplicate.id));
    expect(useCloseGuardStore.getState().pendingClose).not.toBeNull();
    await act(async () => {
      fireEvent.click(screen.getByRole('button', { name: /don't save/i }));
    });
    expect(useWorkbenchStore.getState().tabsById[duplicate.id]).toBeUndefined();
    expect(useProjectStore.getState().document).toMatchObject({
      rooms: { foyer: { data: { displayName: 'Foyer' } } },
    });
  });
  it('closes clean tabs immediately', () => {
    useProjectStore.getState().loadProjectDocument({
      document: { rooms: { foyer: { id: 'foyer', label: 'Foyer' } } },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    openTestTab();

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));

    expect(useCloseGuardStore.getState().pendingClose).toBeNull();
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
  });

  it('closes a clean batch immediately', () => {
    useProjectStore.getState().loadProjectDocument({
      document: {
        rooms: {
          foyer: { id: 'foyer', label: 'Foyer' },
          kitchen: { id: 'kitchen', label: 'Kitchen' },
        },
      },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    openTestTabs();

    act(() =>
      useCloseGuardStore
        .getState()
        .requestCloseTabs(ROOT_GROUP_ID, [tab.id, kitchenTab.id], 'close-all'),
    );

    expect(useCloseGuardStore.getState().pendingClose).toBeNull();
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
    expect(useWorkbenchStore.getState().tabsById[kitchenTab.id]).toBeUndefined();
  });

  it('prompts before closing dirty record tabs and can cancel', async () => {
    const user = userEvent.setup();
    useProjectStore.getState().loadProjectDocument({
      document: { rooms: { foyer: { id: 'foyer', label: 'Foyer' } } },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    useProjectStore
      .getState()
      .replaceDocumentFromCommand({ rooms: { foyer: { id: 'foyer', label: 'New Foyer' } } }, 0);
    openTestTab();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    expect(await screen.findByText('Close foyer?')).toBeInTheDocument();

    await user.click(screen.getByText('Cancel'));
    expect(useCloseGuardStore.getState().pendingClose).toBeNull();
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeTruthy();
  });

  it('keeps tab state when a dirty close is cancelled', async () => {
    const user = userEvent.setup();
    useProjectStore.getState().loadProjectDocument({
      document: { rooms: { foyer: { id: 'foyer', label: 'Foyer' } } },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    useProjectStore
      .getState()
      .replaceDocumentFromCommand({ rooms: { foyer: { id: 'foyer', label: 'New Foyer' } } }, 0);
    openTestTab();
    setWorkbenchTabState(tab.id, {
      schema: 'noveltea.editor.tab-state.test',
      payload: { scroll: { scrollTop: 33, scrollLeft: 4 } },
    });
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    expect(await screen.findByText('Close foyer?')).toBeInTheDocument();

    await user.click(screen.getByText('Cancel'));

    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeTruthy();
    expect(useWorkbenchTabStateStore.getState().tabStatesById[tab.id]).toMatchObject({
      schema: 'noveltea.editor.tab-state.test',
      payload: { scroll: { scrollTop: 33, scrollLeft: 4 } },
    });
  });

  it('prompts once for a dirty batch and cancels atomically', async () => {
    const user = userEvent.setup();
    useProjectStore.getState().loadProjectDocument({
      document: {
        rooms: {
          foyer: { id: 'foyer', label: 'Foyer' },
          kitchen: { id: 'kitchen', label: 'Kitchen' },
        },
      },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    useProjectStore.getState().replaceDocumentFromCommand(
      {
        rooms: {
          foyer: { id: 'foyer', label: 'New Foyer' },
          kitchen: { id: 'kitchen', label: 'Kitchen' },
        },
      },
      0,
    );
    openTestTabs();
    render(<DirtyCloseDialog />);

    act(() =>
      useCloseGuardStore
        .getState()
        .requestCloseTabs(ROOT_GROUP_ID, [tab.id, kitchenTab.id], 'close-all'),
    );
    expect(await screen.findByText('Close 2 tabs?')).toBeInTheDocument();

    await user.click(screen.getByText('Cancel'));
    expect(useCloseGuardStore.getState().pendingClose).toBeNull();
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeTruthy();
    expect(useWorkbenchStore.getState().tabsById[kitchenTab.id]).toBeTruthy();
  });

  it('prompts once for close others when one of the other tabs is dirty', async () => {
    const user = userEvent.setup();
    useProjectStore.getState().loadProjectDocument({
      document: {
        rooms: {
          foyer: { id: 'foyer', label: 'Foyer' },
          kitchen: { id: 'kitchen', label: 'Kitchen' },
        },
      },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    useProjectStore.getState().replaceDocumentFromCommand(
      {
        rooms: {
          foyer: { id: 'foyer', label: 'Foyer' },
          kitchen: { id: 'kitchen', label: 'New Kitchen' },
        },
      },
      0,
    );
    openTestTabs();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseOtherTabs(ROOT_GROUP_ID, tab.id));
    expect(await screen.findByText('Close kitchen?')).toBeInTheDocument();

    await user.click(screen.getByText('Cancel'));
    expect(useWorkbenchStore.getState().groupsById[ROOT_GROUP_ID]?.tabIds).toEqual([
      tab.id,
      kitchenTab.id,
    ]);
  });

  it('prompts once for close to the right and confirms the whole requested range', async () => {
    const user = userEvent.setup();
    await nativeDirtyRooms(undefined, 'New Kitchen');
    openTestTabs();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTabsToRight(ROOT_GROUP_ID, tab.id));
    await user.click(await screen.findByText("Don't Save"));

    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeTruthy();
    expect(useWorkbenchStore.getState().tabsById[kitchenTab.id]).toBeUndefined();
  });

  it('discards a dirty batch and closes every requested tab', async () => {
    const user = userEvent.setup();
    await nativeDirtyRooms('New Foyer', 'New Kitchen');
    openTestTabs();
    render(<DirtyCloseDialog />);

    act(() =>
      useCloseGuardStore
        .getState()
        .requestCloseTabs(ROOT_GROUP_ID, [tab.id, kitchenTab.id], 'close-all'),
    );
    await user.click(await screen.findByText("Don't Save"));

    expect(useProjectStore.getState().document).toMatchObject({
      rooms: {
        foyer: { id: 'foyer', label: 'Foyer' },
        kitchen: { id: 'kitchen', label: 'Kitchen' },
      },
    });
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
    expect(useWorkbenchStore.getState().tabsById[kitchenTab.id]).toBeUndefined();
  });

  it('saves dirty batch changes before closing every requested tab', async () => {
    const user = userEvent.setup();
    const native = await nativeDirtyRooms('New Foyer', 'New Kitchen');
    openTestTabs();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseAllTabsInGroup(ROOT_GROUP_ID));
    await user.click(await screen.findByText('Save'));

    expect(native.save).toHaveBeenCalledTimes(2);
    expect(native.save.mock.calls.map((call) => call[2])).toEqual(
      expect.arrayContaining(['record:rooms:foyer', 'record:rooms:kitchen']),
    );
    expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
    expect(useWorkbenchStore.getState().tabsById[kitchenTab.id]).toBeUndefined();
  });

  it('discards dirty record changes through the command bus before closing', async () => {
    const user = userEvent.setup();
    await nativeDirtyRooms('New Foyer');
    openTestTab();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    await user.click(await screen.findByText("Don't Save"));

    expect(useProjectStore.getState().document).toMatchObject({
      rooms: { foyer: { id: 'foyer', label: 'Foyer' } },
    });
    expect(useCommandStore.getState().history.entries.at(-1)?.label).toBe(
      'Discard changes to foyer',
    );
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
  });

  it.each([
    'Accepted native mutation did not advance its working revision.',
    'Native Project Save failed after a lost acknowledgment.',
  ])('can discard and close after a native command failure: %s', async (failure) => {
    const user = userEvent.setup();
    const native = await nativeDirtyRooms('New Foyer');
    useCommandStore.setState({
      nativeMutationFailure: failure,
    });
    openTestTab();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    await user.click(await screen.findByText("Don't Save"));
    await waitFor(() => expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined());
    expect(native.useDisk).toHaveBeenCalledWith(
      'test-project-session',
      1,
      'record:rooms:foyer',
      'discard',
    );
    expect(useCommandStore.getState().nativeMutationFailure).toBeNull();
    expect(useProjectStore.getState().document).toMatchObject({
      rooms: { foyer: { label: 'Foyer' } },
    });
  });

  it('prompts for and discards a cross-path Instance change attributed to the Room save unit', async () => {
    const user = userEvent.setup();
    const project = authoringProjectWithRooms();
    (
      project as unknown as { interactableInstances: Record<string, unknown> }
    ).interactableInstances = {
      key: { id: 'key', localProperties: [] },
    };
    admitNativeRendererCommandFixture(project, 'test-project-session');
    openTestTab();
    expect(
      (
        await useCommandStore.getState().executeCommandAsync({
          type: 'project.replaceAtPath',
          label: 'Set Instance Property',
          payload: {
            path: '/interactableInstances/key/localProperties',
            value: [{ id: 'locked', type: 'boolean', nullable: false, value: true }],
          },
          originSaveUnitId: 'record:rooms:foyer',
          persistencePolicy: 'manual-save',
        })
      ).ok,
    ).toBe(true);
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    expect(useCloseGuardStore.getState().pendingClose).not.toBeNull();
    await user.click(await screen.findByText("Don't Save"));

    expect(useProjectStore.getState().document).toMatchObject({
      interactableInstances: { key: { localProperties: [] } },
    });
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
  });

  it('shows the Save failure in the close dialog without closing or losing the dirty Room', async () => {
    const user = userEvent.setup();
    const native = await nativeDirtyRooms('Unsaved Foyer');
    native.save.mockRejectedValueOnce(
      new Error('Room description key is invalid; correct the field before saving.'),
    );
    openTestTab();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    await user.click(screen.getByRole('button', { name: 'Save' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('Room description key is invalid');
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeDefined();
    expect(useProjectStore.getState().document).toMatchObject({
      rooms: { foyer: { label: 'Unsaved Foyer' } },
    });

    await user.click(screen.getByRole('button', { name: "Don't Save" }));
    await waitFor(() => expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined());
    expect(useProjectStore.getState().document).toMatchObject({
      rooms: { foyer: { label: 'Foyer' } },
    });
  });

  it('uses native logical discard when the invalid Room cannot accept a restore patch', async () => {
    const user = userEvent.setup();
    const native = await nativeDirtyRooms('Unsaved Foyer', 'Unrelated Kitchen');
    native.patch.mockRejectedValueOnce(
      new Error('Native structured Room patch cannot be applied to invalid working source.'),
    );
    openTestTab();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    await user.click(screen.getByRole('button', { name: "Don't Save" }));
    await waitFor(() => expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined());
    expect(native.useDisk).toHaveBeenCalledWith(
      'test-project-session',
      2,
      'record:rooms:foyer',
      'discard',
    );
    expect(useProjectStore.getState().document).toMatchObject({
      rooms: {
        foyer: { label: 'Foyer' },
        kitchen: { label: 'Unrelated Kitchen' },
      },
    });
  });

  it('keeps the dialog open and reports an unsuccessful native discard', async () => {
    const user = userEvent.setup();
    const native = await nativeDirtyRooms('Unsaved Foyer');
    useCommandStore.setState({ nativeMutationFailure: 'Recovery latch requires native discard.' });
    native.useDisk.mockRejectedValueOnce(new Error('The native Room revision changed.'));
    openTestTab();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    await user.click(screen.getByRole('button', { name: "Don't Save" }));
    expect(await screen.findByRole('alert')).toHaveTextContent('The native Room revision changed.');
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeDefined();
  });

  it('saves dirty record changes before closing', async () => {
    const user = userEvent.setup();
    const native = await nativeDirtyRooms('New Foyer');
    openTestTab();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    await user.click(await screen.findByText('Save'));

    expect(native.save).toHaveBeenCalledWith('test-project-session', 1, 'record:rooms:foyer', {
      comments: 'keep',
      saveMode: 'explicit-single-file',
    });
    expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
    expect(useProjectStore.getState().savedDocument).toMatchObject({
      rooms: { foyer: { label: 'New Foyer' } },
    });
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
  });

  it('applies draft changes before saving and closing', async () => {
    const user = userEvent.setup();
    const native = admitNativeRendererCommandFixture(
      authoringProjectWithRooms(),
      'test-project-session',
    );
    openTestTab();
    useDraftDirtyStore.getState().setDraftDirty(tab.id, {
      tabId: tab.id,
      dirty: true,
      label: 'Draft',
      apply: async () => {
        const response = await useCommandStore.getState().executeCommandAsync({
          type: 'project.replaceAtPath',
          label: 'Apply draft',
          payload: { path: '/rooms/foyer/label', value: 'Draft Foyer' },
          originSaveUnitId: 'record:rooms:foyer',
          persistencePolicy: 'manual-save',
        });
        return response.ok;
      },
      discard: () => true,
    });
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    await user.click(await screen.findByText('Save'));

    expect(native.save).toHaveBeenCalledWith('test-project-session', 1, 'record:rooms:foyer', {
      comments: 'keep',
      saveMode: 'explicit-single-file',
    });
    expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
  });

  it('explains an unapplied draft without dismissing the close dialog or losing the draft', async () => {
    const user = userEvent.setup();
    useProjectStore.getState().loadProjectDocument({
      document: { rooms: { foyer: { id: 'foyer', label: 'Foyer' } } },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    openTestTab();
    useDraftDirtyStore.getState().setDraftDirty(tab.id, {
      tabId: tab.id,
      dirty: true,
      label: 'Invalid draft',
      apply: () => false,
      discard: () => true,
    });
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    await user.click(await screen.findByText('Save'));

    expect(await screen.findByRole('alert')).toHaveTextContent(
      'Apply the local draft before saving',
    );
    expect(useCloseGuardStore.getState().pendingClose).not.toBeNull();
    expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeDefined();
  });

  it('closes a duplicate dirty view without prompting until the final logical view closes', async () => {
    const user = userEvent.setup();
    const project = authoringProjectWithRooms();
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    const working = authoringProjectWithRooms('New Foyer');
    useProjectStore.getState().replaceDocumentFromCommand(toJsonValue(working), 0);
    const duplicateTab: WorkbenchTab = {
      ...tab,
      id: 'tab:rooms:foyer:duplicate',
      title: 'foyer duplicate',
    };
    useWorkbenchStore.getState().openTab(tab);
    useWorkbenchStore.getState().openTab(duplicateTab, { duplicate: true });
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));

    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeUndefined();
    expect(useWorkbenchStore.getState().tabsById[duplicateTab.id]).toBeDefined();
    expect(screen.queryByText('Close foyer?')).not.toBeInTheDocument();

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, duplicateTab.id));
    expect(await screen.findByText('Close foyer duplicate?')).toBeInTheDocument();
    await user.click(screen.getByText('Cancel'));
    expect(useWorkbenchStore.getState().tabsById[duplicateTab.id]).toBeDefined();
  });

  it("discards only a duplicate view's local draft without reverting shared record edits", async () => {
    const user = userEvent.setup();
    const project = authoringProjectWithRooms();
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    useProjectStore
      .getState()
      .replaceDocumentFromCommand(toJsonValue(authoringProjectWithRooms('New Foyer')), 0);
    const duplicateTab: WorkbenchTab = {
      ...tab,
      id: 'tab:rooms:foyer:focus',
      title: 'foyer focus',
    };
    useWorkbenchStore.getState().openTab(tab);
    useWorkbenchStore.getState().openTab(duplicateTab, { duplicate: true });
    useDraftDirtyStore.getState().setDraftDirty('focus-draft', {
      tabId: duplicateTab.id,
      dirty: true,
      label: 'Hotspot geometry',
      apply: () => true,
      discard: () => true,
    });
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, duplicateTab.id));
    expect(await screen.findByText('Close foyer focus?')).toBeInTheDocument();
    await user.click(screen.getByText("Don't Save"));

    expect(useWorkbenchStore.getState().tabsById[duplicateTab.id]).toBeUndefined();
    expect(useWorkbenchStore.getState().tabsById[tab.id]).toBeDefined();
    const current = useProjectStore.getState().document as ReturnType<
      typeof authoringProjectWithRooms
    >;
    expect(current.rooms.foyer?.label).toBe('New Foyer');
  });

  it('closes a normally autosaving Project Settings tab without asking for manual Save', async () => {
    admitNativeRendererCommandFixture(createAuthoringProject(), 'test-project-session');
    const settingsTab = buildProjectSettingsTab();
    useWorkbenchStore.getState().openTab(settingsTab);
    const result = await projectEdits.execute({
      type: 'project.replaceAtPath',
      label: 'Rename project',
      payload: { path: '/project/name', value: 'Typing new title' },
      originSaveUnitId: 'project:settings',
      persistencePolicy: 'manual-save',
    });
    expect(result.ok).toBe(true);
    useConfigurationAutosaveStatus.setState({
      projectInstanceId: useProjectStore.getState().projectInstanceId,
      pendingOwners: ['project:settings'],
      failedOwners: [],
      blockedOwners: [],
      recoveredOwners: [],
      errorsByOwner: {},
    });
    expect(
      buildEditorProjectStateSnapshot().recovery.saveUnitsById['project:settings'],
    ).toBeDefined();
    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, settingsTab.id));
    expect(useCloseGuardStore.getState().pendingClose).toBeNull();
    expect(useWorkbenchStore.getState().tabsById[settingsTab.id]).toBeUndefined();
    // Closing the view must not discard owner-scoped recovery or native intent.
    expect(
      buildEditorProjectStateSnapshot().recovery.saveUnitsById['project:settings'],
    ).toBeDefined();
  });

  it('shares pending Project Settings input across duplicate views and blocks Save on final close', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    admitNativeRendererCommandFixture(project, 'test-project-session');
    setLoadedEditorProjectState({
      ...emptyEditorProjectState(),
      recovery: {
        sequence: 1,
        saveUnitsById: {
          'project:settings': {
            sequence: 1,
            patches: [],
            affectedPaths: ['/settings/accessibility/uiScale/minimum'],
            pendingRawInputByPath: {
              '/settings/accessibility/uiScale/minimum': { value: '1.' },
            },
            atomicTransactionGroupIds: [],
          },
        },
      },
    });
    const settingsTab: WorkbenchTab = {
      id: 'tab:project-settings',
      title: 'Project Settings',
      editorType: 'project-settings',
      resource: { kind: 'project', stableId: 'project:settings' },
    };
    const duplicate: WorkbenchTab = {
      ...settingsTab,
      id: 'tab:project-settings:duplicate',
      title: 'Project Settings duplicate',
    };
    useWorkbenchStore.getState().openTab(settingsTab);
    useWorkbenchStore.getState().openTab(duplicate, { duplicate: true });
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, settingsTab.id));
    expect(useWorkbenchStore.getState().tabsById[settingsTab.id]).toBeUndefined();
    expect(screen.queryByText('Close Project Settings?')).not.toBeInTheDocument();

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, duplicate.id));
    expect(await screen.findByText('Close Project Settings duplicate?')).toBeInTheDocument();
    await user.click(screen.getByText('Save'));
    await waitFor(() =>
      expect(useWorkspaceStore.getState().diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({ code: 'editor.save.pending-input', severity: 'error' }),
        ]),
      ),
    );
    expect(useWorkbenchStore.getState().tabsById[duplicate.id]).toBeDefined();

    await user.click(screen.getByText("Don't Save"));
    expect(useWorkbenchStore.getState().tabsById[duplicate.id]).toBeUndefined();
    expect(usePendingInputStore.getState().entriesBySaveUnitId).not.toHaveProperty(
      'project:settings',
    );
  });

  it('keeps a source tab open when newer edits remain after the submitted save completes', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
      projectSessionId: 'test-project-session',
    });
    const sourceId = 'scripts/helpers.lua';
    const sourceTab: WorkbenchTab = {
      id: `tab:source-file:${sourceId}`,
      title: 'helpers.lua',
      editorType: 'source-file',
      resource: {
        kind: 'source',
        stableId: `source:${sourceId}`,
        sourceId,
        projectRelativePath: sourceId,
      },
    };
    useProjectSourceStore.setState({
      projectSessionId: 'test-project-session',
      files: [
        {
          id: sourceId,
          displayPath: sourceId,
          projectRelativePath: sourceId,
          kind: 'lua',
          text: true,
          contentHash: `xxh3-128:${'a'.repeat(32)}`,
        },
      ],
      textById: { [sourceId]: 'return submitted' },
      buffersById: {
        [sourceId]: {
          text: 'return submitted',
          baseText: 'return clean',
          baseContentHash: `xxh3-128:${'a'.repeat(32)}`,
          dirty: true,
          conflict: null,
        },
      },
    });
    useWorkbenchStore.getState().openTab(sourceTab);
    useWorkbenchStore.getState().setTabDirty(sourceTab.id, true);
    let resolveWrite!: (value: {
      ok: boolean;
      success: boolean;
      sourceId: string;
      contentHash: `xxh3-128:${string}`;
    }) => void;
    vi.mocked(window.noveltea.writeProjectSource).mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          resolveWrite = resolve;
        }),
    );
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, sourceTab.id));
    await user.click(await screen.findByText('Save'));
    act(() => useProjectSourceStore.getState().setText(sourceId, 'return newer'));
    resolveWrite({
      ok: true,
      success: true,
      sourceId,
      contentHash: `xxh3-128:${'b'.repeat(32)}`,
    });

    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toContain(
        'changed again while it was being saved',
      ),
    );
    expect(useWorkbenchStore.getState().tabsById[sourceTab.id]).toBeDefined();
    expect(useProjectSourceStore.getState().buffersById[sourceId]).toMatchObject({
      text: 'return newer',
      baseText: 'return submitted',
      dirty: true,
    });
  });

  it("Don't Save removes the logical recovery overlay, including pending raw input", async () => {
    const user = userEvent.setup();
    await nativeDirtyRooms('Dirty Foyer');
    setLoadedEditorProjectState({
      ...emptyEditorProjectState(),
      recovery: {
        sequence: 1,
        saveUnitsById: {
          'record:rooms:foyer': {
            sequence: 1,
            patches: [{ op: 'replace', path: '/rooms/foyer/label', value: 'Dirty Foyer' }],
            affectedPaths: ['/rooms/foyer'],
            pendingRawInputByPath: {
              '/rooms/foyer/data/zoom': { value: 'invalid' },
            },
            atomicTransactionGroupIds: [],
          },
        },
      },
    });
    openTestTab();
    render(<DirtyCloseDialog />);

    act(() => useCloseGuardStore.getState().requestCloseTab(ROOT_GROUP_ID, tab.id));
    await user.click(await screen.findByText("Don't Save"));

    expect(useProjectStore.getState().document).toMatchObject({
      rooms: { foyer: { label: 'Foyer' } },
    });
    expect(buildEditorProjectStateSnapshot().recovery.saveUnitsById).not.toHaveProperty(
      'record:rooms:foyer',
    );
    expect(usePendingInputStore.getState().entriesBySaveUnitId).not.toHaveProperty(
      'record:rooms:foyer',
    );
  });
});
