import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';
import { describe, expect, it, beforeEach, vi } from 'vite-plus/test';
import { StrictMode } from 'react';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { RoomEditor } from '@/editors/rooms/RoomEditor';
import {
  createAuthoringProject,
  isAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
} from '../../shared/project-schema/authoring-interactables';
import { defaultRoomData, parseRoomData } from '../../shared/project-schema/authoring-rooms';
import { roomStageSlotId } from '../../shared/project-schema/authoring-spatial';
import { useProjectStore } from '@/project/project-store';
import { getJsonAtPointer } from '@/project/json-pointer';
import { useCommandStore } from '@/commands/command-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { AuthoringWebGlGroupProvider } from '@/authoring-renderer/authoring-webgl-provider';
import { MaterialPreviewProjectProvider } from '@/material-preview/material-preview-provider';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import { invokeWorkbenchTargetHandler } from '@/workbench/workbench-navigation';
import { setTabPreviewVisible } from '@/workbench/preview-visibility-command';
import {
  captureWorkbenchTabState,
  clearWorkbenchTabStates,
  useWorkbenchTabStateStore,
} from '@/workbench/workbench-tab-state';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import { usePendingInputStore, selectPendingSaveUnitIds } from '@/workbench/pending-input-store';

const tab: WorkbenchTab = {
  id: 'tab:room-detail:rooms:foyer',
  title: 'Foyer',
  editorType: 'room-detail',
  resource: {
    kind: 'record',
    stableId: 'record:rooms:foyer',
    collection: 'rooms',
    entityId: 'foyer',
  },
};
function renderEditor(
  strict = false,
  editorTab: WorkbenchTab = tab,
  initialCategory: 'general' | null = null,
) {
  if (initialCategory && !useWorkbenchTabStateStore.getState().tabStatesById[editorTab.id])
    setRoomTabPresentationMode('edit', initialCategory, editorTab.id);
  const content = (
    <MaterialPreviewProjectProvider>
      <AuthoringWebGlGroupProvider>
        <div style={{ width: 800, height: 600 }}>
          <RoomEditor tab={editorTab} />
        </div>
      </AuthoringWebGlGroupProvider>
    </MaterialPreviewProjectProvider>
  );
  return render(strict ? <StrictMode>{content}</StrictMode> : content);
}
function selectRoomCategory(name: 'General' | 'Features' | 'Navigation' | 'Behavior') {
  const navigation = screen.getByRole('navigation', { name: 'Room editor categories' });
  fireEvent.click(within(navigation).getByRole('button', { name }));
}
function setRoomTabPresentationMode(
  presentationMode: 'edit' | 'preview',
  activeCategory?: 'general',
  tabId = tab.id,
) {
  const resolvedActiveCategory = activeCategory ?? 'general';
  useWorkbenchTabStateStore.getState().setTabState(tabId, {
    schema: 'noveltea.editor.tab-state.room',
    payload: {
      activeCategory: resolvedActiveCategory,
      presentationMode,
      previewCollapsed: false,
    },
  });
}
beforeEach(() => {
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  useWorkbenchStore.getState().resetWorkbench();
  useHotspotFocusStore.setState({ sessionsByTabId: {}, rememberedViewsByTarget: {} });
  useDraftDirtyStore.getState().resetDraftDirty();
  usePendingInputStore.getState().resetPendingInputs();
  clearWorkbenchTabStates();
  vi.mocked(window.noveltea.requestImageThumbnail).mockClear();
  vi.mocked(window.noveltea.resolveProjectOriginalAssetUrl).mockReset();
  vi.mocked(window.noveltea.resolveProjectOriginalAssetUrl).mockResolvedValue({
    ok: true,
    url: 'noveltea-asset://source/session/logo',
    contentHash: `sha256:${'0'.repeat(64)}`,
    byteSize: 1,
  });
});
describe('RoomEditor', () => {
  it('authors mount camera, slot claims and exact occupants without modifying a shared Stage', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.stages.shared = {
      id: 'shared',
      label: 'Shared',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          { id: 'camera', camera: { projection: 'canvas-2d' } },
          { id: 'desk', bounds: { x: 0, y: 0, width: 20, height: 20 } },
        ],
      },
    };
    const room = defaultRoomData('Foyer');
    room.stages = [{ slotId: 'front', stage: { $ref: { collection: 'stages', id: 'shared' } } }];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: room };
    project.interactables.key = { id: 'key', label: 'Key', data: defaultInteractableData('Key') };
    project.interactableInstances.key = defaultInteractableInstanceData('key', 'key', {
      kind: 'room',
      room: { $ref: { collection: 'rooms', id: 'foyer' } },
    });
    admitNativeRendererCommandFixture(project);
    renderEditor();
    await user.click(screen.getByRole('button', { name: 'Select front mount' }));
    const mount = () => useProjectStore.getState().admittedProject!.rooms.foyer!.data.stages![0]!;
    await user.selectOptions(screen.getByRole('combobox', { name: 'Mount camera' }), 'camera');
    await waitFor(() => expect(mount().camera).toBe('camera'));
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Node to claim as slot' }),
      screen.getByRole('option', { name: 'desk' }),
    );
    await user.click(screen.getByRole('button', { name: 'Claim slot' }));
    await waitFor(() =>
      expect(mount().slotClaims).toEqual([{ node: ['desk'], placementId: 'desk' }]),
    );
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Instance for slot desk' }),
      'key',
    );
    await user.click(screen.getByRole('button', { name: 'Add occupant to desk' }));
    await waitFor(() =>
      expect(mount().slotClaims![0]!.occupants).toMatchObject([
        { id: 'key', interactable: { $ref: { id: 'key' } }, visible: true },
      ]),
    );
    expect(screen.getByRole('button', { name: 'Remove slot claim desk' })).toBeDisabled();
    expect(useProjectStore.getState().admittedProject!.stages.shared).toEqual(
      project.stages.shared,
    );
    expect(useProjectStore.getState().admittedProject!.interactableInstances).toEqual(
      project.interactableInstances,
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(mount().slotClaims![0]!.occupants).toBeUndefined();
  });

  it('opens on General without a previously saved Room section', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    renderEditor(false, tab, null);

    const navigation = screen.getByRole('navigation', { name: 'Room editor categories' });
    expect(within(navigation).getByRole('button', { name: 'General' })).toHaveAttribute(
      'aria-current',
      'page',
    );
    expect(screen.getByRole('heading', { name: 'General' })).toBeInTheDocument();
  });

  it('opens a Room-owned Stage without creating a standalone tab and expands shorthand undoably', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: {
        ...defaultRoomData('Foyer'),
        stages: [{ inline: { id: 'default', space: 'canvas-2d', nodes: [] } }],
      },
    };
    admitNativeRendererCommandFixture(project);
    renderEditor(false, tab, null);
    const tabs = useWorkbenchStore.getState().tabsById;
    await user.click(screen.getByRole('button', { name: 'Open Stage for default mount' }));
    expect(screen.getByRole('button', { name: 'Back to Room' })).toBeInTheDocument();
    expect(useWorkbenchStore.getState().tabsById).toEqual(tabs);
    await user.click(screen.getByRole('button', { name: 'Expand shorthand' }));
    await waitFor(() => {
      const mount = useProjectStore.getState().admittedProject!.rooms.foyer!.data.stages![0]!;
      expect('inline' in mount && mount.inline.nodes[0]?.id).toBe('camera');
    });
    expect(useProjectStore.getState().admittedProject!.stages).toEqual({});
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().admittedProject!.rooms.foyer!.data.stages).toEqual(
      project.rooms.foyer!.data.stages,
    );
    await user.click(screen.getByRole('button', { name: 'Back to Room' }));
    expect(screen.getByTestId('room-native-viewport')).toBeInTheDocument();
  });

  it('authors ordered Drop Surface claims and Reachability rules through the Room save unit', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    const surface = {
      kind: 'canvas-region' as const,
      bounds: { x: 0, y: 0, width: 10, height: 10 },
    };
    project.compositions.furniture = {
      id: 'furniture',
      label: 'Furniture',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'table',
            dropSurface: surface,
            bounds: surface.bounds,
            inputRegions: [{ id: 'touch', shape: 'bounds' }],
          },
        ],
      },
    };
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: {
        ...defaultRoomData('Foyer'),
        stages: [
          {
            inline: {
              id: 'default',
              space: 'canvas-2d',
              nodes: [
                { id: 'floor', dropSurface: surface },
                {
                  id: 'furniture',
                  composition: { $ref: { collection: 'compositions', id: 'furniture' } },
                },
              ],
            },
          },
        ],
      },
    };
    project.characters.visitor = {
      id: 'visitor',
      label: 'Visitor',
      data: defaultCharacterData('Visitor'),
    };
    admitNativeRendererCommandFixture(project);
    renderEditor(false, tab, null);
    const claim = screen.getByRole('combobox', { name: 'Drop Surface to claim' });
    const room = () => useProjectStore.getState().admittedProject!.rooms.foyer!.data;
    await user.selectOptions(claim, screen.getByRole('option', { name: 'default / floor' }));
    await user.click(screen.getByRole('button', { name: 'Claim' }));
    await waitFor(() => expect(room().dropSurfaces).toHaveLength(1));
    await user.selectOptions(
      claim,
      screen.getByRole('option', { name: 'default / furniture / table' }),
    );
    await user.click(screen.getByRole('button', { name: 'Claim' }));
    await waitFor(() => expect(room().dropSurfaces).toHaveLength(2));
    await user.click(screen.getByRole('button', { name: 'Move Drop Surface 2 earlier' }));
    await waitFor(() =>
      expect(room().dropSurfaces?.[0]).toEqual({
        slotId: 'default',
        node: { compositionInstances: [['furniture']], terminal: ['table'] },
      }),
    );
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Reachability match' }),
      within(screen.getByRole('combobox', { name: 'Reachability match' })).getByRole('option', {
        name: 'Character: Visitor (visitor)',
      }),
    );
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Reachability mode' }),
      'visual-only',
    );
    await user.click(screen.getByRole('button', { name: 'Add Reachability rule' }));
    await waitFor(() =>
      expect(room().reachability).toEqual([
        {
          match: {
            subject: {
              kind: 'character',
              character: { $ref: { collection: 'characters', id: 'visitor' } },
            },
          },
          mode: 'visual-only',
        },
      ]),
    );
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'record:rooms:foyer',
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(room().reachability).toBeUndefined();
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Input Region to bind' }),
      screen.getByRole('option', { name: 'default / furniture / table / touch' }),
    );
    await user.selectOptions(
      screen.getByRole('combobox', { name: 'Input Region target' }),
      within(screen.getByRole('combobox', { name: 'Input Region target' })).getByRole('option', {
        name: 'Character: Visitor (visitor)',
      }),
    );
    await user.click(screen.getByRole('button', { name: 'Bind' }));
    await waitFor(() =>
      expect(room().regionBindings).toEqual([
        {
          slotId: 'default',
          node: { compositionInstances: [['furniture']], terminal: ['table'] },
          regionId: 'touch',
          target: {
            kind: 'subject',
            subject: {
              kind: 'character',
              character: { $ref: { collection: 'characters', id: 'visitor' } },
            },
          },
        },
      ]),
    );
    expect(useProjectStore.getState().admittedProject!.compositions.furniture).toEqual(
      project.compositions.furniture,
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(room().regionBindings).toBeUndefined();
  });

  it('mounts, reorders and removes Stages without restoring retired Room presentation', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: { ...defaultRoomData('Foyer'), stages: [] },
    };
    project.stages.world = {
      id: 'world',
      label: 'World',
      data: { kind: 'stage', space: 'world-3d', nodes: [] },
    };
    project.stages.foreground = {
      id: 'foreground',
      label: 'Foreground',
      data: { kind: 'stage', space: 'canvas-2d', nodes: [] },
    };
    admitNativeRendererCommandFixture(project);
    renderEditor(false, tab, null);
    const section = within(
      document.querySelector('[data-workbench-anchor="room.stages"]') as HTMLElement,
    );
    const mounts = () => useProjectStore.getState().admittedProject?.rooms.foyer?.data.stages;
    expect(mounts()).toEqual([]);
    async function mount(name: string, expected: string[]) {
      fireEvent.click(section.getByRole('combobox', { name: 'Stage to mount' }));
      await user.click(await screen.findByRole('option', { name }));
      await user.click(section.getByRole('button', { name: 'Add Stage' }));
      await waitFor(() => expect(mounts()?.map(roomStageSlotId)).toEqual(expected));
    }
    await mount('World (world)', ['world']);
    expect(screen.getByTestId('room-native-viewport')).toBeInTheDocument();
    expect(screen.getByText('Open a mounted Stage to edit its nodes.')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Fit' })).not.toBeInTheDocument();
    await mount('Foreground (foreground)', ['world', 'foreground']);
    await mount('World (world)', ['world', 'foreground', 'world-2']);
    const beforeSelection = useWorkbenchStore.getState().tabsById;
    await user.click(section.getByRole('button', { name: 'Select world-2 mount' }));
    expect(section.getByRole('button', { name: 'Select world-2 mount' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    expect(section.getByRole('button', { name: 'Select world mount' })).toHaveAttribute(
      'aria-pressed',
      'false',
    );
    expect(useWorkbenchStore.getState().tabsById).toEqual(beforeSelection);
    await user.click(section.getByRole('button', { name: 'Move foreground earlier' }));
    await waitFor(() =>
      expect(mounts()?.map(roomStageSlotId)).toEqual(['foreground', 'world', 'world-2']),
    );
    expect(section.getByRole('button', { name: 'Select world-2 mount' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    await user.click(section.getByRole('button', { name: 'Remove world-2 mount' }));
    await waitFor(() => expect(mounts()?.map(roomStageSlotId)).toEqual(['foreground', 'world']));
    expect(section.queryByRole('button', { name: 'Use traditional Room' })).not.toBeInTheDocument();
    await user.click(section.getByRole('button', { name: 'Remove world mount' }));
    await waitFor(() => expect(mounts()?.map(roomStageSlotId)).toEqual(['foreground']));
    await user.click(section.getByRole('button', { name: 'Remove foreground mount' }));
    await waitFor(() => expect(mounts()).toEqual([]));
    expect(screen.getByTestId('room-native-viewport')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Fit' })).not.toBeInTheDocument();
    expect(useProjectStore.getState().admittedProject?.rooms.foyer?.data).toEqual(
      project.rooms.foyer.data,
    );
    await act(async () => {
      await useCommandStore.getState().undoAsync();
      await useCommandStore.getState().undoAsync();
    });
    expect(mounts()?.map(roomStageSlotId)).toEqual(['foreground', 'world']);
    await user.click(section.getByRole('button', { name: 'Open Stage for world mount' }));
    expect(useWorkbenchStore.getState().tabsById['tab:stage-detail:stages:world']).toMatchObject({
      editorType: 'stage-detail',
    });
    await user.dblClick(section.getByRole('button', { name: 'Select foreground mount' }));
    expect(
      useWorkbenchStore.getState().tabsById['tab:stage-detail:stages:foreground'],
    ).toMatchObject({
      editorType: 'stage-detail',
    });
    expect(mounts()?.map(roomStageSlotId)).toEqual(['foreground', 'world']);
  });
  it('preserves the Room while a localized Description key is temporarily invalid', async () => {
    const project = createAuthoringProject();
    project.assets.image = {
      id: 'image',
      label: 'Reference Bedroom',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/bedroom.png' },
        aliases: [],
        imageMetadata: { width: 800, height: 450, hasAlpha: false, orientation: 1 },
      },
    };
    const room = defaultRoomData('Foyer');
    room.displayName = 'Room Name';
    room.stages = [
      {
        inline: {
          id: 'background-stage',
          space: 'canvas-2d',
          nodes: [],
          background: {
            visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'image' } } },
          },
        },
      },
    ];
    room.description = {
      source: { kind: 'localized', key: 'room.description' },
      markup: 'active-text',
    };
    project.rooms.foyer = { id: 'foyer', label: 'foyer', data: room };
    const native = admitNativeRendererCommandFixture(project);
    const currentRoomData = () => {
      const current = useProjectStore.getState().document;
      return current ? getJsonAtPointer(current, '/rooms/foyer/data') : undefined;
    };
    renderEditor();
    selectRoomCategory('General');
    const keyInput = document.querySelector('[data-workbench-anchor="room.description"] textarea')!;
    expect(screen.getByRole('textbox', { name: 'Room display name' })).toHaveValue('Room Name');
    expect(
      screen.getByRole('button', { name: 'Open Stage for background-stage mount' }),
    ).toBeInTheDocument();
    fireEvent.change(keyInput, { target: { value: '' } });
    await waitFor(() => expect(native.patch).toHaveBeenCalled());
    await waitFor(() =>
      expect(currentRoomData()).toMatchObject({
        description: { source: { kind: 'localized', key: '' } },
      }),
    );
    expect(screen.getByRole('textbox', { name: 'Room display name' })).toHaveValue('Room Name');
    expect(
      screen.getByRole('button', { name: 'Open Stage for background-stage mount' }),
    ).toBeInTheDocument();
    expect(keyInput).toHaveValue('');
    expect(screen.getByText('Localized key')).toBeInTheDocument();
    expect(parseRoomData(currentRoomData())).toBeNull();

    fireEvent.change(keyInput, { target: { value: 'room.repaired' } });
    await waitFor(() => {
      expect(parseRoomData(currentRoomData())?.description).toMatchObject({
        source: { kind: 'localized', key: 'room.repaired' },
      });
    });
    expect(screen.getByRole('textbox', { name: 'Room display name' })).toHaveValue('Room Name');
    expect(
      screen.getByRole('button', { name: 'Open Stage for background-stage mount' }),
    ).toBeInTheDocument();

    await act(async () => {
      const result = await useCommandStore.getState().executeCommandAsync({
        type: 'project.applyPatch',
        label: 'Introduce invalid Room guard',
        payload: [
          {
            op: 'replace',
            path: '/rooms/foyer/data/lifecycle/canEnter',
            value: { kind: 'invalid' },
          },
        ],
        originSaveUnitId: 'record:rooms:foyer',
        persistencePolicy: 'manual-save',
      });
      expect(result.ok).toBe(true);
    });
    expect(parseRoomData(currentRoomData())).toBeNull();
    expect(screen.getByRole('textbox', { name: 'Room display name' })).toHaveValue('Room Name');
    expect(
      screen.getByRole('button', { name: 'Open Stage for background-stage mount' }),
    ).toBeInTheDocument();
  });

  it('keeps Room Exit labels, directions, and insertions visible while native is blocked', async () => {
    const project = createAuthoringProject();
    const foyer = defaultRoomData('Foyer');
    foyer.exits = [
      {
        id: 'hallway-exit',
        label: 'Hallway',
        direction: 'east',
        target: { $ref: { collection: 'rooms', id: 'foyer' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: foyer };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    renderEditor();
    selectRoomCategory('Navigation');

    const first = document.querySelector('[data-workbench-anchor="room.exit.hallway-exit"]')!;
    const label = within(first as HTMLElement).getByDisplayValue('Hallway');
    fireEvent.change(label, { target: { value: 'Long corridor' } });
    await waitFor(() => expect(held.isHeld()).toBe(true));
    fireEvent.click(within(first as HTMLElement).getByRole('button', { name: 'Northwest' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add exit' }));
    expect(label).toHaveValue('Long corridor');
    expect(within(first as HTMLElement).getByRole('button', { name: 'Northwest' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    expect(screen.getByDisplayValue('Exit')).toBeInTheDocument();
    expect(native.patch).not.toHaveBeenCalled();
    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      expect(parseRoomData(doc.rooms.foyer?.data)?.exits).toEqual([
        expect.objectContaining({
          id: 'hallway-exit',
          label: 'Long corridor',
          direction: 'northwest',
        }),
        expect.objectContaining({ id: 'exit', label: 'Exit' }),
      ]);
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(2);
  });
  it('keeps invalid Room exit IDs recoverable and commits valid semantic renames only on blur', async () => {
    const project = createAuthoringProject();
    const room = defaultRoomData('Foyer');
    room.exits = [
      {
        id: 'door',
        label: 'Door',
        direction: 'east',
        target: { $ref: { collection: 'rooms', id: 'foyer' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
      {
        id: 'other',
        label: 'Other',
        direction: 'west',
        target: { $ref: { collection: 'rooms', id: 'foyer' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: room };
    const native = admitNativeRendererCommandFixture(project);
    renderEditor();
    selectRoomCategory('Navigation');
    const exit = document.querySelector('[data-workbench-anchor="room.exit.door"]')!;
    const input = within(exit as HTMLElement).getByRole('textbox', { name: 'Room Exit ID' });
    fireEvent.change(input, { target: { value: 'other' } });
    fireEvent.blur(input);
    expect(input).toHaveValue('other');
    expect(input).toHaveAttribute('aria-invalid', 'true');
    expect(native.patch).not.toHaveBeenCalled();
    expect(selectPendingSaveUnitIds(usePendingInputStore.getState())).toContain(
      'record:rooms:foyer',
    );
    fireEvent.change(input, { target: { value: 'new-door' } });
    fireEvent.blur(input);
    expect(selectPendingSaveUnitIds(usePendingInputStore.getState())).not.toContain(
      'record:rooms:foyer',
    );
    expect(document.querySelector('[data-workbench-anchor="room.exit.new-door"]')).not.toBeNull();
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      expect(parseRoomData(doc.rooms.foyer?.data)?.exits.map((entry) => entry.id)).toEqual([
        'new-door',
        'other',
      ]);
    });
  });
  it('splits Room editing into the shared categorical layout', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    renderEditor();

    expect(screen.getByRole('navigation', { name: 'Room editor categories' })).toBeInTheDocument();
    selectRoomCategory('General');
    expect(screen.getByText('Display name')).toBeInTheDocument();
    expect(screen.queryByText('Lifecycle')).toBeNull();

    selectRoomCategory('Behavior');
    expect(screen.getByText('Lifecycle')).toBeInTheDocument();

    selectRoomCategory('Navigation');
    expect(screen.getByText('Exits')).toBeInTheDocument();

    selectRoomCategory('Features');
    expect(screen.getByRole('heading', { name: 'Features', level: 2 })).toBeInTheDocument();
    const navigation = screen.getByRole('navigation', { name: 'Room editor categories' });
    for (const label of ['Camera', 'Composition', 'Contents', 'Hotspots'])
      expect(within(navigation).queryByRole('button', { name: label })).not.toBeInTheDocument();
  });

  it('counts effective Room Properties from Traits in the category sidebar', () => {
    const project = createAuthoringProject();
    project.traits.inspectable = {
      id: 'inspectable',
      label: 'Inspectable',
      ownerKinds: ['room'],
      properties: [
        { id: 'clue', type: 'string', nullable: false },
        { id: 'examined', type: 'boolean', nullable: false, defaultValue: false },
      ],
    };
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      traits: ['inspectable'],
      localProperties: [{ id: 'clue', type: 'string', nullable: false, value: 'portrait' }],
      data: defaultRoomData('Foyer'),
    };
    admitNativeRendererCommandFixture(project);
    renderEditor();

    const navigation = screen.getByRole('navigation', { name: 'Room editor categories' });
    expect(within(navigation).getByRole('button', { name: 'Properties' })).toHaveTextContent('2');
  });

  it('edits shared Gameplay Commands for every Room lifecycle command hook', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    renderEditor();

    selectRoomCategory('Behavior');

    for (const label of [
      'Before enter',
      'After enter',
      'Before leave',
      'After leave',
      'On enter rejected',
      'On leave rejected',
    ]) {
      expect(screen.getByText(label)).toBeInTheDocument();
    }

    const afterEnter = screen.getByText('After enter').parentElement;
    expect(afterEnter).not.toBeNull();
    const beforeEnter = screen.getByText('Before enter').parentElement;
    expect(beforeEnter).not.toBeNull();
    expect(within(beforeEnter!).queryByRole('button', { name: '+ Run Lua' })).toBeNull();
    fireEvent.click(within(afterEnter!).getByRole('button', { name: '+ Run Lua' }));
    await waitFor(() => {
      const updated = useProjectStore.getState().document;
      expect(isAuthoringProject(updated)).toBe(true);
      if (!isAuthoringProject(updated)) return;
      expect(parseRoomData(updated.rooms.foyer?.data)?.lifecycle.afterEnter).toHaveLength(1);
    });

    const updated = useProjectStore.getState().document;
    expect(isAuthoringProject(updated)).toBe(true);
    if (!isAuthoringProject(updated)) return;
    const room = parseRoomData(updated.rooms.foyer?.data);
    expect(room?.lifecycle.afterEnter).toEqual([
      {
        id: 'run-lua',
        kind: 'run-lua',
        source: 'return true',
      },
    ]);
  });
  it('renders independent lifecycle edits immediately while native acknowledgment is blocked', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    renderEditor();
    selectRoomCategory('Behavior');
    const afterEnter = screen.getByText('After enter').parentElement!;
    const afterLeave = screen.getByText('After leave').parentElement!;
    fireEvent.click(within(afterEnter).getByRole('button', { name: '+ Run Lua' }));
    await waitFor(() => expect(held.isHeld()).toBe(true));
    fireEvent.click(within(afterLeave).getByRole('button', { name: '+ Run Lua' }));
    expect(within(afterEnter).getByDisplayValue('return true')).toBeInTheDocument();
    expect(within(afterLeave).getByDisplayValue('return true')).toBeInTheDocument();
    expect(native.patch).not.toHaveBeenCalled();
    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      const lifecycle = parseRoomData(doc.rooms.foyer?.data)?.lifecycle;
      expect(lifecycle?.afterEnter).toHaveLength(1);
      expect(lifecycle?.afterLeave).toHaveLength(1);
    });
    expect(native.patch).toHaveBeenCalledTimes(2);
  });
  it('exposes canonical Hook Registry resolution from the Behavior surface', () => {
    const project = createAuthoringProject();
    project.scripts['room-hooks'] = {
      id: 'room-hooks',
      label: 'Room Hooks',
      data: {
        kind: 'script-module',
        source: { kind: 'inline-lua', source: 'return { before_enter = function() end }' },
      },
    };
    const room = defaultRoomData('Foyer');
    room.scriptHooks.push({
      hook: 'before-enter',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'room-hooks' } },
        export: 'before_enter',
      },
    });
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: room };
    admitNativeRendererCommandFixture(project);
    renderEditor();

    selectRoomCategory('Behavior');

    expect(screen.getByText('Resolved statically: room-hooks.before_enter')).toBeInTheDocument();
    expect(screen.getByText('Room definition')).toBeInTheDocument();
    expect(screen.getAllByText('gameplay-effect').length).toBeGreaterThanOrEqual(1);
  });
  it('selects the owning Room category for workbench targets', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    renderEditor();

    act(() => {
      invokeWorkbenchTargetHandler(tab.id, {
        id: 'room.features',
        requestId: 1,
      });
    });

    const navigation = screen.getByRole('navigation', { name: 'Room editor categories' });
    expect(within(navigation).getByRole('button', { name: 'Features' })).toHaveAttribute(
      'aria-current',
      'page',
    );
    expect(screen.getByRole('heading', { name: 'Features', level: 2 })).toBeInTheDocument();
  });

  it('selects the Properties category for Room Property targets', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    renderEditor();

    act(() => {
      invokeWorkbenchTargetHandler(tab.id, {
        id: 'room.properties',
        requestId: 2,
      });
    });

    const navigation = screen.getByRole('navigation', { name: 'Room editor categories' });
    expect(within(navigation).getByRole('button', { name: 'Properties' })).toHaveAttribute(
      'aria-current',
      'page',
    );
  });

  it('updates the display name through the command bus', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    renderEditor();
    selectRoomCategory('General');
    fireEvent.change(screen.getByDisplayValue('Foyer'), { target: { value: 'Foyer East' } });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        rooms: { foyer: { data: { displayName: 'Foyer East' } } },
      }),
    );
  });
  it('selects an exit destination from the searchable room selector', async () => {
    const project = createAuthoringProject();
    const foyer = defaultRoomData('Foyer');
    foyer.exits = [
      {
        id: 'hallway-exit',
        label: 'Hallway',
        direction: 'east',
        target: { $ref: { collection: 'rooms', id: 'foyer' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: foyer };
    project.rooms.hallway = {
      id: 'hallway',
      label: 'Long Hallway',
      data: defaultRoomData('Long Hallway'),
    };
    admitNativeRendererCommandFixture(project);
    renderEditor();
    selectRoomCategory('Navigation');

    fireEvent.click(screen.getByRole('button', { name: /choose destination/i }));
    expect(screen.getByText('Choose an exit destination')).toBeInTheDocument();
    fireEvent.change(screen.getByPlaceholderText('Type a room name, ID, or tag'), {
      target: { value: 'long hall' },
    });
    fireEvent.click(screen.getByRole('button', { name: /long hallway/i }));

    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        rooms: {
          foyer: {
            data: {
              exits: [
                expect.objectContaining({
                  target: { $ref: { collection: 'rooms', id: 'hallway' } },
                }),
              ],
            },
          },
        },
      }),
    );
  });
  it('selects exit directions with the visual compass control', async () => {
    const project = createAuthoringProject();
    const foyer = defaultRoomData('Foyer');
    foyer.exits = [
      {
        id: 'hallway-exit',
        label: 'Hallway',
        direction: 'custom',
        target: { $ref: { collection: 'rooms', id: 'foyer' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: foyer };
    admitNativeRendererCommandFixture(project);
    renderEditor();
    selectRoomCategory('Navigation');

    expect(screen.getByRole('button', { name: 'Custom direction' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    fireEvent.click(screen.getByRole('button', { name: 'Northwest' }));

    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        rooms: {
          foyer: {
            data: {
              exits: [expect.objectContaining({ direction: 'northwest' })],
            },
          },
        },
      }),
    );
  });
  it('uses the shared recursive Condition editor for exit availability', () => {
    const project = createAuthoringProject();
    const foyer = defaultRoomData('Foyer');
    foyer.exits = [
      {
        id: 'hallway-exit',
        label: 'Hallway',
        direction: 'east',
        target: { $ref: { collection: 'rooms', id: 'foyer' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: foyer };
    admitNativeRendererCommandFixture(project);
    renderEditor();
    selectRoomCategory('Navigation');

    expect(screen.queryByText('Define where the player can travel from this room.')).toBeNull();
    const exitCard = document.querySelector('[data-workbench-anchor="room.exit.hallway-exit"]');
    expect(exitCard).not.toBeNull();
    expect(within(exitCard as HTMLElement).queryByText('Direction')).toBeNull();
    const deleteButton = within(exitCard as HTMLElement).getByRole('button', {
      name: 'Delete Hallway',
    });
    const directionSelector = within(exitCard as HTMLElement).getByRole('group', {
      name: 'Exit direction',
    });
    expect(
      directionSelector.compareDocumentPosition(deleteButton) & Node.DOCUMENT_POSITION_FOLLOWING,
    ).not.toBe(0);
    fireEvent.click(within(exitCard as HTMLElement).getByRole('combobox'));
    expect(screen.getByRole('option', { name: 'Always' })).toBeTruthy();
    expect(screen.getByRole('option', { name: 'All' })).toBeTruthy();
    expect(screen.getByRole('option', { name: 'Any' })).toBeTruthy();
    expect(screen.getByRole('option', { name: 'Not' })).toBeTruthy();
    expect(screen.getByRole('option', { name: 'Lua predicate' })).toBeTruthy();
  });
  it('opens destination Rooms from the Exits heading', () => {
    const project = createAuthoringProject();
    const foyer = defaultRoomData('Foyer');
    foyer.exits = [
      {
        id: 'hallway-exit',
        label: 'Hallway',
        direction: 'east',
        target: { $ref: { collection: 'rooms', id: 'hallway' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: foyer };
    project.rooms.hallway = {
      id: 'hallway',
      label: 'Long Hallway',
      data: defaultRoomData('Long Hallway'),
    };
    admitNativeRendererCommandFixture(project);
    renderEditor();
    selectRoomCategory('Navigation');

    fireEvent.click(screen.getByRole('button', { name: 'Long Hallway' }));

    expect(useWorkbenchStore.getState().tabsById['tab:room-detail:rooms:hallway']).toMatchObject({
      editorType: 'room-detail',
      resource: { entityId: 'hallway' },
    });
  });
  it('warns about and creates a missing reciprocal exit', async () => {
    const project = createAuthoringProject();
    const foyer = defaultRoomData('Foyer');
    foyer.exits = [
      {
        id: 'hallway-exit',
        label: 'Hallway',
        direction: 'north',
        target: { $ref: { collection: 'rooms', id: 'hallway' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: foyer };
    project.rooms.hallway = {
      id: 'hallway',
      label: 'Long Hallway',
      data: defaultRoomData('Long Hallway'),
    };
    admitNativeRendererCommandFixture(project);
    renderEditor();
    selectRoomCategory('Navigation');

    expect(screen.getByText('Long Hallway has no south exit back to Foyer.')).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Add return exit' }));

    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        rooms: {
          hallway: {
            data: {
              exits: [
                expect.objectContaining({
                  id: 'return-exit',
                  label: 'To Foyer',
                  direction: 'south',
                  target: { $ref: { collection: 'rooms', id: 'foyer' } },
                  condition: { kind: 'always' },
                  onRejected: [],
                  transition: null,
                }),
              ],
            },
          },
        },
      }),
    );
    expect(
      screen.queryByText('Long Hallway has no south exit back to Foyer.'),
    ).not.toBeInTheDocument();
    expect(useCommandStore.getState().history.entries.at(-1)).toMatchObject({
      originSaveUnitId: 'record:rooms:hallway',
      persistencePolicy: 'manual-save',
    });

    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        rooms: { hallway: { data: { exits: [] } } },
      }),
    );
    expect(screen.getByText('Long Hallway has no south exit back to Foyer.')).toBeInTheDocument();
  });
  it('warns about and corrects a reciprocal exit in the wrong direction', async () => {
    const project = createAuthoringProject();
    const foyer = defaultRoomData('Foyer');
    foyer.exits = [
      {
        id: 'hallway-exit',
        label: 'Hallway',
        direction: 'north',
        target: { $ref: { collection: 'rooms', id: 'hallway' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
    ];
    const hallway = defaultRoomData('Long Hallway');
    hallway.exits = [
      {
        id: 'foyer-exit',
        label: 'Foyer',
        direction: 'west',
        target: { $ref: { collection: 'rooms', id: 'foyer' } },
        condition: { kind: 'always' },
        onRejected: [],
        transition: null,
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: foyer };
    project.rooms.hallway = { id: 'hallway', label: 'Long Hallway', data: hallway };
    admitNativeRendererCommandFixture(project);
    renderEditor();
    selectRoomCategory('Navigation');

    expect(
      screen.getByText('Long Hallway returns to Foyer via west, but south is expected.'),
    ).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Add return exit' })).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Change to south' }));

    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        rooms: {
          hallway: {
            data: {
              exits: [
                expect.objectContaining({
                  id: 'foyer-exit',
                  direction: 'south',
                  target: { $ref: { collection: 'rooms', id: 'foyer' } },
                }),
              ],
            },
          },
        },
      }),
    );
    expect(
      screen.queryByText('Long Hallway returns to Foyer via west, but south is expected.'),
    ).not.toBeInTheDocument();
  });
  it('uses the shared resizable preview split', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    renderEditor();

    expect(screen.getByRole('separator', { name: 'Resize room preview' })).toBeInTheDocument();
    expect(screen.getByRole('main')).toHaveClass('overflow-y-auto');
  });
  it('restores the selected sidebar category independently for each Room after navigating away', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    admitNativeRendererCommandFixture(project);
    const hallTab: WorkbenchTab = {
      ...tab,
      id: 'tab:room-detail:rooms:hall',
      title: 'Hall',
      resource: {
        kind: 'record',
        stableId: 'record:rooms:hall',
        collection: 'rooms',
        entityId: 'hall',
      },
    };

    const foyerView = renderEditor();
    selectRoomCategory('General');
    expect(screen.getByRole('heading', { name: 'General' })).toBeInTheDocument();
    captureWorkbenchTabState(tab.id);
    expect(useWorkbenchTabStateStore.getState().tabStatesById[tab.id]).toMatchObject({
      payload: { activeCategory: 'general', presentationMode: 'edit' },
    });
    foyerView.unmount();

    const hallView = renderEditor(false, hallTab);
    selectRoomCategory('Navigation');
    expect(screen.getByRole('heading', { name: 'Navigation' })).toBeInTheDocument();
    captureWorkbenchTabState(hallTab.id);
    hallView.unmount();

    const returnedFoyer = renderEditor();
    expect(screen.getByRole('heading', { name: 'General' })).toBeInTheDocument();
    returnedFoyer.unmount();

    renderEditor(false, hallTab);
    expect(screen.getByRole('heading', { name: 'Navigation' })).toBeInTheDocument();
  });
  it('persists the Room Edit and Preview mode independently from preview collapse', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    const view = renderEditor();

    const modes = screen.getByRole('group', { name: 'Room presentation mode' });
    expect(within(modes).getByRole('button', { name: 'Edit' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    expect(document.querySelector('[data-preview-pane-mode="room"]')).toHaveAttribute(
      'data-preview-pane-enabled',
      'true',
    );

    captureWorkbenchTabState(tab.id);
    expect(useWorkbenchTabStateStore.getState().tabStatesById[tab.id]).toMatchObject({
      schema: 'noveltea.editor.tab-state.room',
      payload: { presentationMode: 'edit', previewCollapsed: false },
    });

    view.unmount();
    renderEditor();
    const restoredModes = screen.getByRole('group', { name: 'Room presentation mode' });
    expect(within(restoredModes).getByRole('button', { name: 'Edit' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
  });
  it('discards replaced Room tab-state shapes instead of migrating missing fields', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    useWorkbenchTabStateStore.getState().setTabState(tab.id, {
      schema: 'noveltea.editor.tab-state.room',
      payload: {
        activeCategory: 'camera',
        presentationMode: 'edit',
        previewCollapsed: false,
        hotspotView: {
          schema: 'noveltea.editor.hotspot-view',
          tool: 'select',
          selectedHotspotId: null,
          zoom: 1,
          panX: 0,
          panY: 0,
        },
      },
    });

    renderEditor();

    expect(screen.getByRole('heading', { name: 'General' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Edit' })).toHaveAttribute('aria-pressed', 'true');
  });
  it('captures and restores its tab-scoped preview collapse state', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);
    const view = renderEditor();

    act(() => {
      setTabPreviewVisible(tab, false);
    });
    await waitFor(() =>
      expect(screen.queryByRole('separator', { name: 'Resize room preview' })).toBeNull(),
    );
    captureWorkbenchTabState(tab.id);

    expect(useWorkbenchTabStateStore.getState().tabStatesById[tab.id]).toMatchObject({
      schema: 'noveltea.editor.tab-state.room',
      payload: {
        activeCategory: 'general',
        previewCollapsed: true,
      },
    });

    view.unmount();
    renderEditor();

    expect(screen.queryByRole('separator', { name: 'Resize room preview' })).toBeNull();
  });
});
