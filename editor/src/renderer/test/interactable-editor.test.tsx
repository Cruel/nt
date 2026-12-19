import { dispatchEditorHotkey } from '@/hotkeys/editor-hotkey-dispatcher';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { InteractableEditor } from '@/editors/interactables/InteractableEditor';
import {
  MaterialPreviewGroupProvider,
  MaterialPreviewProjectProvider,
} from '@/material-preview/material-preview-provider';
import {
  createAuthoringProject,
  isAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
  parseInteractableData,
} from '../../shared/project-schema/authoring-interactables';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { defaultHotspotBehavior } from '../../shared/project-schema/authoring-hotspots';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import {
  captureWorkbenchTabState,
  clearWorkbenchTabStates,
  restoreWorkbenchTabState,
  useWorkbenchTabStateStore,
} from '@/workbench/workbench-tab-state';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import { invokeWorkbenchTargetHandler } from '@/workbench/workbench-navigation';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import {
  captureInteractableVisualFocus,
  interactableRegionGeometry,
  interactableFocusItem,
  updateInteractableFocusGeometry,
  projectInteractableVisualFocus,
} from '@/components/hotspots/interactable-visual-focus';

const noWebGlBackend = () => null;

const tab: WorkbenchTab = {
  id: 'tab:interactable-detail:interactables:door',
  title: 'Door',
  editorType: 'interactable-detail',
  resource: {
    kind: 'record',
    stableId: 'record:interactables:door',
    collection: 'interactables',
    entityId: 'door',
  },
};

function renderEditor() {
  return render(
    <MaterialPreviewProjectProvider>
      <MaterialPreviewGroupProvider backendFactory={noWebGlBackend}>
        <InteractableEditor tab={tab} />
      </MaterialPreviewGroupProvider>
    </MaterialPreviewProjectProvider>,
  );
}

beforeEach(() => {
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  clearWorkbenchTabStates();
  useHotspotFocusStore.setState({ sessionsByTabId: {}, rememberedViewsByTarget: {} });
  useDraftDirtyStore.getState().resetDraftDirty();
  vi.mocked(window.noveltea.resolveProjectOriginalAssetUrl).mockReset();
  vi.mocked(window.noveltea.resolveProjectOriginalAssetUrl).mockResolvedValue({
    ok: false,
    code: 'stale-or-unknown',
    boundaryCode: 'stale-project-session',
  });
});

describe('InteractableEditor', () => {
  it('keeps authored polygon vertices relative to the runtime envelope when editing the full image', () => {
    const region = {
      ...defaultHotspotBehavior('Handle'),
      shape: {
        kind: 'rect' as const,
        bounds: { x: 0.25, y: 0.25, width: 0.5, height: 0.5 },
        motionTracks: [
          {
            motionId: 'move',
            keyframes: [
              {
                timeMs: 0,
                active: true,
                interpolation: 'hold' as const,
                bounds: { x: 0, y: 0, width: 0.5, height: 0.5 },
              },
            ],
          },
        ],
      },
      polygon: [
        { x: 0, y: 0 },
        { x: 1, y: 0 },
        { x: 0, y: 1 },
      ],
    };
    const geometry = interactableRegionGeometry(region);
    expect(geometry.polygon).toEqual([
      [0.25, 0.25],
      [0.75, 0.25],
      [0.25, 0.75],
    ]);
    const item = interactableFocusItem(region);
    const maskEdit = updateInteractableFocusGeometry(item, { ...geometry, hitTolerance: 4 });
    expect(maskEdit.interactableRegion).toEqual({ ...region, hitTolerance: 4 });
    const polygonEdit = updateInteractableFocusGeometry(item, {
      ...geometry,
      polygon: [
        [0.25, 0.25],
        [0.5, 0.25],
        [0.25, 0.75],
      ],
    });
    expect(polygonEdit.interactableRegion).toEqual({
      ...region,
      polygon: [
        { x: 0, y: 0 },
        { x: 0.5, y: 0 },
        { x: 0, y: 1 },
      ],
    });
    expect(
      interactableRegionGeometry(region, { x: 0, y: 0, width: 0.5, height: 0.5 }).polygon,
    ).toEqual([
      [0, 0],
      [0.5, 0],
      [0, 0.5],
    ]);
  });
  it('persists unified polygon, indexed mask and tolerance geometry in one Interactable undo unit', async () => {
    const project = createAuthoringProject();
    for (const id of ['sprite', 'mask']) {
      project.assets[id] = {
        id,
        label: id,
        data: {
          kind: 'image',
          aliases: [],
          sampling: 'nearest',
          source: { type: 'project-file', path: `assets/${id}.png` },
          imageMetadata: { width: 64, height: 32, orientation: 1, hasAlpha: true },
        },
      };
    }
    const data = defaultInteractableData('Door');
    data.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'sprite' } },
    };
    const region = {
      ...defaultHotspotBehavior('Handle'),
      id: 'handle',
      cursor: { kind: 'none' as const },
      shape: { kind: 'rect' as const, bounds: { x: 0, y: 0, width: 1, height: 1 } },
    };
    data.presentation.inputRegions = [region];
    project.interactables.door = { id: 'door', label: 'Door', traits: [], data };
    vi.mocked(window.noveltea.resolveProjectOriginalAssetUrl).mockResolvedValue({
      ok: true,
      url: 'noveltea-asset://source/test/sprite',
      contentHash: `sha256:${'a'.repeat(64)}`,
      byteSize: 123,
    });
    admitNativeRendererCommandFixture(project, '11111111-1111-4111-8111-111111111111');
    renderEditor();
    await userEvent.setup().click(screen.getByRole('button', { name: 'Edit geometry' }));
    const focus = useHotspotFocusStore.getState();
    expect(focus.sessionsByTabId[tab.id]?.mode).toBe('regions');
    expect(screen.getByRole('button', { name: 'Polygon' })).toBeVisible();
    act(() => {
      focus.setSelection(tab.id, 'handle');
      focus.setStageRegion(tab.id, {
        ...interactableRegionGeometry(region),
        shape: 'polygon',
        polygon: [
          [0, 0],
          [1, 0],
          [0, 1],
        ],
        alphaMask: { $ref: { collection: 'assets', id: 'mask' } },
        maskMode: 'indexed',
        maskIndex: 3,
      });
    });
    fireEvent.change(screen.getByLabelText('Hit tolerance (logical px)'), {
      target: { value: '8' },
    });
    const current = () =>
      captureInteractableVisualFocus(useProjectStore.getState().admittedProject!, 'door')?.regions;
    expect(current()).toEqual([region]);
    const session = useHotspotFocusStore.getState().sessionsByTabId[tab.id]!;
    const changed = structuredClone(project);
    changed.assets.sprite!.data.contentHash = `sha256:${'b'.repeat(64)}`;
    expect(
      projectInteractableVisualFocus(
        changed,
        session.interactableVisual!.baseline,
        session.history.present.map((item) => item.interactableRegion!),
        session.interactableVisual!.maskSources,
      ),
    ).toBeNull();
    const previousWorkbench = useWorkbenchStore.getState();
    const groupId = previousWorkbench.activeGroupId;
    useWorkbenchStore.setState({
      groupsById: {
        ...previousWorkbench.groupsById,
        [groupId]: { ...previousWorkbench.groupsById[groupId]!, activeTabId: tab.id },
      },
    });
    act(() => {
      expect(dispatchEditorHotkey('edit.undo')).toBe(true);
    });
    expect(
      useHotspotFocusStore.getState().sessionsByTabId[tab.id]?.history.present[0]
        ?.interactableRegion?.hitTolerance,
    ).toBeUndefined();
    act(() => {
      expect(dispatchEditorHotkey('edit.redo')).toBe(true);
    });
    useWorkbenchStore.setState({ groupsById: previousWorkbench.groupsById });
    await userEvent.setup().click(screen.getByRole('button', { name: 'Done' }));
    await waitFor(() =>
      expect(useHotspotFocusStore.getState().sessionsByTabId[tab.id]).toBeUndefined(),
    );
    expect(current()).toEqual([
      {
        ...region,
        polygon: [
          { x: 0, y: 0 },
          { x: 1, y: 0 },
          { x: 0, y: 1 },
        ],
        alphaMask: { $ref: { collection: 'assets', id: 'mask' } },
        maskMode: 'indexed',
        maskIndex: 3,
        hitTolerance: 8,
      },
    ]);
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'record:interactables:door',
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(current()).toEqual([region]);
  });
  it('keeps exact Instance label and quantity edits immediate under a delayed native patch', async () => {
    const project = createAuthoringProject();
    const data = defaultInteractableData('Door');
    data.stackable = true;
    data.stackLimit = 99;
    project.interactables.door = { id: 'door', label: 'Door', traits: [], data };
    project.interactableInstances['door-instance'] = defaultInteractableInstanceData(
      'door-instance',
      'door',
    );
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    renderEditor();

    const label = screen.getByRole('textbox', { name: 'Editor label' });
    fireEvent.change(label, { target: { value: 'First' } });
    expect(label).toHaveValue('First');
    await waitFor(() => expect(held.isHeld()).toBe(true));
    fireEvent.change(label, { target: { value: 'Final label' } });
    const quantity = screen.getByRole('textbox', { name: 'Quantity' });
    fireEvent.change(quantity, { target: { value: '12' } });
    expect(label).toHaveValue('Final label');
    expect(quantity).toHaveValue('12');
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<
        typeof createAuthoringProject
      >;
      expect(current.interactableInstances['door-instance']).toMatchObject({
        editorLabel: 'Final label',
        quantity: 12,
      });
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(3);

    fireEvent.change(label, { target: { value: '' } });
    expect(label).toHaveValue('');
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<
        typeof createAuthoringProject
      >;
      expect(current.interactableInstances['door-instance']?.editorLabel).toBeUndefined();
    });
    expect(useProjectStore.getState().document).toMatchObject({
      interactableInstances: { 'door-instance': { quantity: 12 } },
    });
  });
  it('keeps Interactable inventories and Feature declarations immediate while native is blocked', async () => {
    const project = createAuthoringProject();
    project.interactables.door = {
      id: 'door',
      label: 'Door',
      traits: [],
      data: defaultInteractableData('Door'),
    };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    renderEditor();

    const inventorySection = screen.getByText('Interactable Inventories').closest('section')!;
    fireEvent.click(within(inventorySection).getByRole('button', { name: 'Add' }));
    await waitFor(() => expect(held.isHeld()).toBe(true));
    const inventoryLabel = within(inventorySection).getByRole('textbox', {
      name: 'Inventory label',
    });
    fireEvent.change(inventoryLabel, { target: { value: 'Pouch' } });
    fireEvent.click(screen.getByRole('button', { name: 'Add Feature' }));
    expect(inventoryLabel).toHaveValue('Pouch');
    expect(screen.getByDisplayValue('feature')).toBeInTheDocument();
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      const definition = parseInteractableData(doc.interactables.door?.data);
      expect(definition?.inventories).toEqual([{ id: 'inventory', label: 'Pouch' }]);
      expect(definition?.features).toEqual(
        expect.arrayContaining([expect.objectContaining({ id: 'feature' })]),
      );
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(3);
  });
  it('updates Animation motion and playback immediately across delayed native acknowledgments', async () => {
    const project = createAuthoringProject();
    project.assets.frame = {
      id: 'frame',
      label: 'Frame',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/frame.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 10,
        contentHash: `sha256:${'a'.repeat(64)}`,
        imageMetadata: { width: 32, height: 32, hasAlpha: true, orientation: 1 },
      },
    };
    project.animations.loop = {
      id: 'loop',
      label: 'Loop',
      data: {
        kind: 'animation',
        canvas: { width: 32, height: 32 },
        defaultMotionId: 'idle',
        motions: ['idle', 'rest'].map((id) => ({
          id,
          kind: 'sprite-sequence' as const,
          markers: [],
          frames: [
            { image: { $ref: { collection: 'assets' as const, id: 'frame' } }, durationMs: 100 },
          ],
        })),
      },
    };
    const data = defaultInteractableData('Door');
    data.presentation.visual = {
      kind: 'animation',
      animation: { $ref: { collection: 'animations', id: 'loop' } },
      motionId: null,
      playback: null,
    };
    project.interactables.door = { id: 'door', label: 'Door', traits: [], data };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    renderEditor();
    const user = userEvent.setup();
    const selector = screen.getByRole('combobox', { name: 'Animation motion' });
    await user.click(selector);
    await user.click(await screen.findByRole('option', { name: 'rest' }));
    await waitFor(() => expect(held.isHeld()).toBe(true));
    const rate = screen.getByRole('spinbutton', { name: /rate/iu });
    fireEvent.change(rate, { target: { value: '1.5' } });
    const cursor = within(screen.getByText('Cursor').parentElement!).getByRole('combobox');
    await user.click(cursor);
    await user.click(await screen.findByRole('option', { name: 'pointer' }));
    expect(selector).toHaveTextContent('rest');
    expect(rate).toHaveValue(1.5);
    expect(cursor).toHaveTextContent('pointer');
    expect(native.patch).not.toHaveBeenCalled();
    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      expect(
        parseInteractableData(doc.interactables.door?.data)?.presentation.visual,
      ).toMatchObject({
        kind: 'animation',
        motionId: 'rest',
        playback: { rate: 1.5 },
      });
      expect(parseInteractableData(doc.interactables.door?.data)?.presentation.cursor).toEqual({
        kind: 'system',
        cursor: 'pointer',
      });
    });
    expect(native.patch).toHaveBeenCalledTimes(3);
  });
  it('authors custom Hotspot motion keys against the shared Animation timeline', async () => {
    const project = createAuthoringProject();
    for (const id of ['frame-a', 'frame-b'] as const) {
      project.assets[id] = {
        id,
        label: id,
        data: {
          kind: 'image',
          source: { type: 'project-file', path: `assets/images/${id}.png` },
          aliases: [],
          sampling: 'linear',
          byteSize: 64,
          contentHash: `sha256:${id === 'frame-a' ? 'a'.repeat(64) : 'b'.repeat(64)}`,
          imageMetadata: { width: 64, height: 32, hasAlpha: true, orientation: 1 },
        },
      };
    }
    project.animations.loop = {
      id: 'loop',
      label: 'Loop',
      data: {
        kind: 'animation',
        canvas: { width: 64, height: 32 },
        defaultMotionId: 'sweep',
        motions: [
          {
            id: 'sweep',
            kind: 'sprite-sequence',
            markers: [{ id: 'middle', timeMs: 100 }],
            frames: [
              { image: { $ref: { collection: 'assets', id: 'frame-a' } }, durationMs: 100 },
              { image: { $ref: { collection: 'assets', id: 'frame-b' } }, durationMs: 100 },
            ],
          },
          {
            id: 'rest',
            kind: 'sprite-sequence',
            markers: [],
            frames: [{ image: { $ref: { collection: 'assets', id: 'frame-a' } }, durationMs: 200 }],
          },
        ],
      },
    };
    const data = defaultInteractableData('Door');
    data.presentation.visual = {
      kind: 'animation',
      animation: { $ref: { collection: 'animations', id: 'loop' } },
      motionId: null,
      playback: null,
    };
    data.presentation.inputRegions = [
      {
        ...defaultHotspotBehavior('Moving'),
        id: 'moving',
        shape: {
          kind: 'rect',
          bounds: { x: 0.1, y: 0.2, width: 0.3, height: 0.4 },
        },
      },
    ];
    project.interactables.door = { id: 'door', label: 'Door', traits: [], data };
    admitNativeRendererCommandFixture(project, '11111111-1111-4111-8111-111111111111');
    expect(useHotspotFocusStore.getState().startInteractableVisual(tab.id, 'door', 'moving')).toBe(
      true,
    );

    renderEditor();

    expect(screen.getByRole('combobox', { name: 'Motion' })).toHaveTextContent('sweep');
    expect(screen.getByRole('slider', { name: 'Animation timeline' })).toHaveValue('0');
    expect(screen.getByRole('button', { name: 'start' })).toBeVisible();
    expect(screen.getByRole('button', { name: 'middle' })).toBeVisible();
    expect(screen.getByRole('button', { name: 'end' })).toBeVisible();
    await userEvent.setup().click(screen.getByRole('button', { name: 'Key geometry' }));

    expect(
      useHotspotFocusStore.getState().sessionsByTabId[tab.id]?.history.present[0]?.shape
        ?.motionTracks,
    ).toEqual([
      {
        motionId: 'sweep',
        keyframes: [
          {
            timeMs: 0,
            interpolation: 'hold',
            active: true,
            bounds: { x: 0.1, y: 0.2, width: 0.3, height: 0.4 },
          },
        ],
      },
    ]);
  });

  it('loads hotspot geometry from the full-resolution bounded Asset source', async () => {
    const originalImage = window.Image;
    class LoadedImage {
      onload: (() => void) | null = null;
      onerror: (() => void) | null = null;
      set src(_value: string) {
        queueMicrotask(() => this.onload?.());
      }
    }
    Object.defineProperty(window, 'Image', { configurable: true, value: LoadedImage });
    const putImageData = vi.fn();
    const sourcePixels = {
      width: 2,
      height: 1,
      data: new Uint8ClampedArray([20, 30, 40, 255, 50, 60, 70, 0]),
    } as ImageData;
    const coveragePixels = {
      width: 2,
      height: 1,
      data: new Uint8ClampedArray(8),
    } as ImageData;
    const getContext = vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(
      () =>
        ({
          drawImage: vi.fn(),
          getImageData: vi.fn(() => sourcePixels),
          createImageData: vi.fn(() => coveragePixels),
          putImageData,
        }) as unknown as CanvasRenderingContext2D,
    );
    const project = createAuthoringProject();
    project.assets.sprite = {
      id: 'sprite',
      label: 'Door Sprite',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/door.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 1234,
        contentHash: `sha256:${'a'.repeat(64)}`,
        imageMetadata: { width: 2048, height: 1024, hasAlpha: true, orientation: 1 },
      },
    };
    const data = defaultInteractableData('Door');
    data.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'sprite' } },
    };
    data.presentation.inputRegions = [
      {
        ...defaultHotspotBehavior('Door'),
        shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
        sampleVisualAlpha: true,
      },
    ];
    project.interactables.door = {
      id: 'door',
      label: 'Door',
      traits: [],
      data,
    };
    vi.mocked(window.noveltea.resolveProjectOriginalAssetUrl).mockResolvedValue({
      ok: true,
      url: 'noveltea-asset://source/11111111-1111-4111-8111-111111111111/sprite',
      contentHash: `sha256:${'a'.repeat(64)}`,
      byteSize: 1234,
    });
    admitNativeRendererCommandFixture(project, '11111111-1111-4111-8111-111111111111');

    try {
      const view = renderEditor();
      await userEvent.setup().click(screen.getByRole('button', { name: 'Edit geometry' }));

      await waitFor(() =>
        expect(window.noveltea.resolveProjectOriginalAssetUrl).toHaveBeenCalledWith(
          '11111111-1111-4111-8111-111111111111',
          'sprite',
        ),
      );
      // Focus pins the physical source identity independently of loading it.
      expect(window.noveltea.resolveProjectOriginalAssetUrl).toHaveBeenCalledTimes(2);
      expect(view.container.querySelector('[data-image-layer] img')).toHaveAttribute(
        'src',
        'noveltea-asset://source/11111111-1111-4111-8111-111111111111/sprite',
      );
      await userEvent.setup().click(screen.getByRole('button', { name: 'primary' }));
      expect(useHotspotFocusStore.getState().sessionsByTabId[tab.id]?.selectedHotspotId).toBe(
        'primary',
      );
      await waitFor(() =>
        expect(window.noveltea.readProjectMaskRaster).toHaveBeenCalledWith(
          '11111111-1111-4111-8111-111111111111',
          'sprite',
        ),
      );
    } finally {
      getContext.mockRestore();
      Object.defineProperty(window, 'Image', { configurable: true, value: originalImage });
    }
  });

  it('fails closed for unavailable or non-image hotspot sources without thumbnail fallback', async () => {
    const project = createAuthoringProject();
    project.assets.sound = {
      id: 'sound',
      label: 'Door Sound',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/door.ogg' },
        aliases: [],
        byteSize: 12,
        contentHash: `sha256:${'b'.repeat(64)}`,
        imageMetadata: null,
      },
    };
    const data = defaultInteractableData('Door');
    data.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'sound' } },
    };
    project.interactables.door = {
      id: 'door',
      label: 'Door',
      traits: [],
      data,
    };
    admitNativeRendererCommandFixture(project, '11111111-1111-4111-8111-111111111111');

    const view = renderEditor();
    await Promise.resolve();

    expect(window.noveltea.resolveProjectOriginalAssetUrl).not.toHaveBeenCalled();
    expect(window.noveltea.requestImageThumbnail).not.toHaveBeenCalled();
    expect(view.container.querySelector('[data-image-layer] img')).toBeNull();
  });
  it('captures the shared version-1 hotspot view state in its owner tab state', () => {
    const project = createAuthoringProject();
    project.interactables.door = {
      id: 'door',
      label: 'Door',
      traits: [],
      data: defaultInteractableData('Door'),
    };
    useProjectStore.getState().loadUnsavedProjectDocument(project);
    renderEditor();
    captureWorkbenchTabState(tab.id);
    expect(useWorkbenchTabStateStore.getState().tabStatesById[tab.id]).toMatchObject({
      schema: 'noveltea.editor.tab-state.interactable',
      payload: {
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
  });

  it('captures and restores Interactable editor scroll position', async () => {
    const project = createAuthoringProject();
    project.interactables.door = {
      id: 'door',
      label: 'Door',
      traits: [],
      data: defaultInteractableData('Door'),
    };
    useProjectStore.getState().loadUnsavedProjectDocument(project);
    const view = renderEditor();
    const scrollContainer = view.container.querySelector<HTMLElement>(
      '[data-interactable-editor-scroll]',
    )!;
    scrollContainer.scrollTop = 96;
    scrollContainer.scrollLeft = 7;

    captureWorkbenchTabState(tab.id);

    expect(useWorkbenchTabStateStore.getState().tabStatesById[tab.id]).toMatchObject({
      schema: 'noveltea.editor.tab-state.interactable',
      payload: { scroll: { scrollTop: 96, scrollLeft: 7 } },
    });

    scrollContainer.scrollTop = 0;
    scrollContainer.scrollLeft = 0;
    act(() => restoreWorkbenchTabState(tab.id));
    await waitFor(() => expect(scrollContainer.scrollTop).toBe(96));
    expect(scrollContainer.scrollLeft).toBe(7);
  });

  it('uses searchable record selectors and filters the sprite selector to image Assets', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.assets.sprite = {
      id: 'sprite',
      label: 'Door Sprite',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/door.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 1234,
        contentHash: `sha256:${'a'.repeat(64)}`,
        imageMetadata: { width: 32, height: 32, hasAlpha: true, orientation: 1 },
      },
    };
    project.assets.sound = {
      id: 'sound',
      label: 'Door Sound',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/door.ogg' },
        aliases: [],
        byteSize: 12,
        contentHash: `sha256:${'b'.repeat(64)}`,
        imageMetadata: null,
      },
    };
    project.interactables.door = {
      id: 'door',
      label: 'Door',
      traits: [],
      data: defaultInteractableData('Door'),
    };
    project.animations.loop = {
      id: 'loop',
      label: 'Door Loop',
      data: {
        kind: 'animation',
        canvas: { width: 32, height: 32 },
        defaultMotionId: 'idle',
        motions: [
          {
            id: 'idle',
            kind: 'sprite-sequence',
            markers: [],
            frames: [{ image: { $ref: { collection: 'assets', id: 'sprite' } }, durationMs: 100 }],
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    renderEditor();

    await user.click(screen.getByRole('button', { name: /choose Interactable Visual/i }));
    expect(
      await screen.findByRole('dialog', { name: 'Choose Interactable Visual' }),
    ).toBeInTheDocument();
    expect(screen.getByText('Door Sprite')).toBeInTheDocument();
    expect(screen.queryByText('Door Sound')).not.toBeInTheDocument();
    await user.click(screen.getByText('Door Loop'));
    await waitFor(() => {
      const changed = useProjectStore.getState().document;
      expect(
        isAuthoringProject(changed) &&
          parseInteractableData(changed.interactables.door?.data)?.presentation.visual,
      ).toEqual({
        kind: 'animation',
        animation: { $ref: { collection: 'animations', id: 'loop' } },
        motionId: null,
        playback: null,
      });
    });
    expect(screen.getByRole('combobox', { name: 'Animation motion' })).toBeInTheDocument();
  });

  it('uses the shared visual Material selector and commits one undoable compatible assignment', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.materials.panel = {
      id: 'panel',
      label: 'Panel',
      data: defaultMaterialData('Panel', 'engine-2d'),
    };
    project.materials.alternate = {
      id: 'alternate',
      label: 'Alternate',
      data: defaultMaterialData('Alternate', 'engine-2d'),
    };
    project.materials.post = {
      id: 'post',
      label: 'Post FX',
      data: defaultMaterialData('Post FX', 'postprocess-tint'),
    };
    const data = defaultInteractableData('Door');
    data.presentation.materialApplication = {
      material: { $ref: { collection: 'materials', id: 'panel' } },
      parameters: {},
      textures: {},
    };
    project.interactables.door = {
      id: 'door',
      label: 'Door',
      traits: [],
      data,
    };
    admitNativeRendererCommandFixture(project);

    const view = renderEditor();
    expect(
      view.container.querySelector(
        '[data-workbench-anchor="interactable.material"] [data-material-preview="panel"]',
      ),
    ).not.toBeNull();

    await user.click(screen.getByRole('button', { name: 'Choose Interactable material' }));
    expect(screen.getByRole('button', { name: /Select Alternate/ })).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: /Select Post FX/ })).not.toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: /Select Alternate/ }));
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<
        typeof createAuthoringProject
      >;
      expect(
        parseInteractableData(current.interactables.door?.data)?.presentation.materialApplication
          ?.material.$ref.id,
      ).toBe('alternate');
    });

    expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    const restored = useProjectStore.getState().document as ReturnType<
      typeof createAuthoringProject
    >;
    expect(
      parseInteractableData(restored.interactables.door?.data)?.presentation.materialApplication
        ?.material.$ref.id,
    ).toBe('panel');
  });

  it('shows Instance Material provenance and resets a Material override to the Definition', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.materials.panel = {
      id: 'panel',
      label: 'Panel',
      data: defaultMaterialData('Panel', 'engine-2d'),
    };
    project.materials.alternate = {
      id: 'alternate',
      label: 'Alternate',
      data: defaultMaterialData('Alternate', 'engine-2d'),
    };
    const data = defaultInteractableData('Door');
    data.presentation.materialApplication = {
      material: { $ref: { collection: 'materials', id: 'panel' } },
      parameters: {},
      textures: {},
    };
    project.interactables.door = { id: 'door', label: 'Door', traits: [], data };
    project.interactableInstances['door-instance'] = defaultInteractableInstanceData(
      'door-instance',
      'door',
    );
    admitNativeRendererCommandFixture(project);

    renderEditor();
    expect(screen.getByText('Inherited from Definition')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Choose door-instance material' }));
    await user.click(screen.getByRole('button', { name: /Select Alternate/ }));

    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<
        typeof createAuthoringProject
      >;
      expect(
        current.interactableInstances['door-instance']?.materialApplication.material?.$ref.id,
      ).toBe('alternate');
    });
    expect(screen.getByText('Instance material override')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Reset to inherited' }));
    await waitFor(() => {
      const current = useProjectStore.getState().document as ReturnType<
        typeof createAuthoringProject
      >;
      expect(
        current.interactableInstances['door-instance']?.materialApplication.material,
      ).toBeNull();
    });
  });

  it('selects an exact hotspot when workbench diagnostic navigation targets it', () => {
    const project = createAuthoringProject();
    const data = defaultInteractableData('Door');
    data.presentation.inputRegions = [
      {
        id: 'handle',
        label: 'Handle',
        condition: { kind: 'always' },
        inputOrder: 0,
        highlight: { kind: 'none' },
        target: { kind: 'owner' },
        shape: { kind: 'rect', bounds: { x: 0.1, y: 0.1, width: 0.2, height: 0.2 } },
      },
    ];
    project.interactables.door = {
      id: 'door',
      label: 'Door',
      traits: [],
      data,
    };
    useProjectStore.getState().loadUnsavedProjectDocument(project);
    renderEditor();

    act(() => {
      invokeWorkbenchTargetHandler(tab.id, {
        id: 'interactable.hotspot.handle',
        requestId: 1,
        block: 'center',
        flash: true,
      });
    });
    captureWorkbenchTabState(tab.id);

    expect(useWorkbenchTabStateStore.getState().tabStatesById[tab.id]?.payload).toMatchObject({
      hotspotView: { selectedHotspotId: 'handle' },
    });
  });
});
