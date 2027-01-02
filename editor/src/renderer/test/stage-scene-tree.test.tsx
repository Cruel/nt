import { useState } from 'react';
import { act, cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { StageSceneTree, STAGE_TREE_NODE_MIME } from '@/editors/stages/StageSceneTree';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { assetDataFromImportMetadata } from '../../shared/project-schema/authoring-assets';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { CANVAS_DROP_MIME } from '../../shared/preview-protocol';
import type { StageData } from '../../shared/project-schema/authoring-spatial';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';

function makeProject(stage: StageData) {
  const project = createAuthoringProject();
  project.stages.hall = { id: 'hall', label: 'Hall', data: stage };
  project.assets.poster = {
    id: 'poster',
    label: 'Poster',
    data: assetDataFromImportMetadata({
      kind: 'image',
      projectRelativePath: 'assets/images/poster.png',
      extension: '.png',
      mimeType: 'image/png',
      contentHash: 'sha256:' + 'a'.repeat(64),
      imageMetadata: { width: 400, height: 200, hasAlpha: false, orientation: 1 },
    }),
  };
  project.assets['hero-model'] = {
    id: 'hero-model',
    label: 'Hero Model',
    data: assetDataFromImportMetadata({
      kind: 'model',
      projectRelativePath: 'assets/models/hero.glb',
      extension: '.glb',
      mimeType: 'model/gltf-binary',
      contentHash: 'sha256:' + 'b'.repeat(64),
      imageMetadata: null,
    }),
  };
  project.layouts.hud = {
    id: 'hud',
    label: 'HUD Layout',
    data: defaultLayoutData('hud'),
  };
  project.compositions.card = {
    id: 'card',
    label: 'Card',
    data: { kind: 'composition', nodes: [{ id: 'inner' }] },
  };
  return project;
}

function Harness({
  onFrameNode = vi.fn(),
  onError = vi.fn(),
}: {
  onFrameNode?: () => void;
  onError?: (message: string | null) => void;
}) {
  const project = useProjectStore((state) => state.admittedProject);
  const stage = project?.stages.hall;
  const [selectedKeys, setSelectedKeys] = useState<string[]>([]);
  if (!stage) return null;
  return (
    <StageSceneTree
      collection="stages"
      recordId="hall"
      recordLabel={stage.label}
      space={stage.data.space}
      nodes={stage.data.nodes}
      stage={stage.data}
      edit
      selectedKeys={selectedKeys}
      onSelectNode={(key) => setSelectedKeys(key ? [key] : [])}
      onSelectNodes={setSelectedKeys}
      onFrameNode={onFrameNode}
      onError={onError}
    />
  );
}

function createMockDataTransfer(entries: Record<string, string>) {
  return {
    types: Object.keys(entries),
    dropEffect: 'none',
    effectAllowed: 'all',
    getData: (mime: string) => entries[mime] ?? '',
    setData: (mime: string, value: string) => {
      entries[mime] = value;
    },
  };
}

describe('StageSceneTree', () => {
  afterEach(() => {
    cleanup();
    vi.restoreAllMocks();
  });

  it('creates Stage presets at the selected parent and restores their subtree on Undo', async () => {
    const project = makeProject({
      kind: 'stage',
      space: 'world-3d',
      nodes: [
        { id: 'camera', camera: { projection: 'perspective-3d' } },
        { id: 'mounted', composition: { $ref: { collection: 'compositions', id: 'card' } } },
      ],
      outputs: [
        {
          camera: { compositionInstances: [], terminal: ['camera'] },
          target: { kind: 'viewport' },
        },
      ],
    });
    admitNativeRendererCommandFixture(project);
    render(<Harness />);

    // Mounted composition subtree starts collapsed by default.
    expect(screen.queryByRole('button', { name: 'inner (read-only)' })).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Expand mounted' }));
    const innerBtn = screen.getByRole('button', { name: 'inner (read-only)' });
    expect(innerBtn).toBeInTheDocument();

    // Selecting a read-only Composition child and clicking + Add inserts at Stage Root.
    fireEvent.click(innerBtn);
    fireEvent.click(screen.getByRole('button', { name: 'Add Stage node' }));
    fireEvent.click(await screen.findByRole('menuitem', { name: 'Box Mesh' }));
    const nodes = () => useProjectStore.getState().admittedProject!.stages.hall!.data.nodes;
    await waitFor(() => expect(nodes().map((n) => n.id)).toEqual(['camera', 'mounted', 'box']));
    expect(nodes()[2]?.mesh).toEqual({ primitive: 'box', size: [1, 1, 1] });

    // With writable `box` selected, + Add inserts a ref-backed 3D Layout Panel as child of `box`.
    fireEvent.click(screen.getByRole('button', { name: 'Add Stage node' }));
    fireEvent.click(await screen.findByRole('menuitem', { name: '3D Layout Panel' }));
    fireEvent.click(await screen.findByRole('button', { name: /HUD Layout/ }));
    await waitFor(() => expect(nodes()[2]?.children?.map((n) => n.id)).toEqual(['hud']));
    expect(nodes()[2]?.children?.[0]).toMatchObject({
      mesh: { primitive: 'plane', size: [1, 1, 1] },
      layoutSurface: {
        layout: { $ref: { collection: 'layouts', id: 'hud' } },
        surface: 'hud',
        width: 512,
        height: 512,
      },
      inputRegion: { shape: 'rect', rect: { x: -0.5, y: -0.5, width: 1, height: 1 } },
    });

    const subtree = structuredClone(nodes()[2]);
    fireEvent.click(screen.getByRole('button', { name: 'box' }));
    fireEvent.keyDown(screen.getByRole('complementary', { name: 'Scene Tree' }), {
      key: 'Delete',
    });
    await waitFor(() => expect(nodes().map((node) => node.id)).toEqual(['camera', 'mounted']));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(nodes()[2]).toEqual(subtree);

    // Empty state when no Video Assets exist.
    fireEvent.click(screen.getByRole('button', { name: 'Add Stage node' }));
    fireEvent.click(await screen.findByRole('menuitem', { name: 'Video' }));
    expect(await screen.findByText('Import a Video Asset to place it here.')).toBeInTheDocument();
  });

  it('supports filtering, inline visibility toggle, F2 rename, Ctrl+D duplicate, Del delete, and protected camera guard', async () => {
    const onError = vi.fn();
    const project = makeProject({
      kind: 'stage',
      space: 'canvas-2d',
      nodes: [
        { id: 'camera', camera: { projection: 'canvas-2d' } },
        { id: 'group', children: [{ id: 'hero' }] },
      ],
      outputs: [
        {
          camera: { compositionInstances: [], terminal: ['camera'] },
          target: { kind: 'viewport' },
        },
      ],
    });
    admitNativeRendererCommandFixture(project);
    render(<Harness onError={onError} />);

    // Filter preserves ancestor `group` when matching descendant `hero`.
    const filter = screen.getByRole('textbox', { name: 'Filter nodes…' });
    fireEvent.change(filter, { target: { value: 'hero' } });
    expect(screen.getByRole('button', { name: 'group' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'hero' })).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'camera' })).not.toBeInTheDocument();
    fireEvent.change(filter, { target: { value: '' } });

    // Inline visibility toggle commits node.visible = false and undoes cleanly.
    const nodes = () => useProjectStore.getState().admittedProject!.stages.hall!.data.nodes;
    fireEvent.click(screen.getByRole('button', { name: 'Hide group' }));
    await waitFor(() => expect(nodes()[1]?.visible).toBe(false));
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(nodes()[1]?.visible).toBeUndefined();

    // Ctrl+D duplicates selected node recursively with unique IDs.
    fireEvent.click(screen.getByRole('button', { name: 'group' }));
    fireEvent.keyDown(screen.getByRole('complementary', { name: 'Scene Tree' }), {
      key: 'd',
      ctrlKey: true,
    });
    await waitFor(() => expect(nodes().map((n) => n.id)).toEqual(['camera', 'group', 'group-2']));
    expect(nodes()[2]?.children?.[0]?.id).toBe('hero-2');

    // Del protects output camera.
    fireEvent.click(screen.getByRole('button', { name: 'camera' }));
    fireEvent.keyDown(screen.getByRole('complementary', { name: 'Scene Tree' }), {
      key: 'Delete',
    });
    expect(onError).toHaveBeenCalledWith('Camera used by an output cannot be removed.');
    expect(nodes().map((n) => n.id)).toEqual(['camera', 'group', 'group-2']);
  });

  it('atomically rewrites same-record references on rename and restores both hierarchy and refs in one Undo', async () => {
    const project = makeProject({
      kind: 'stage',
      space: 'world-3d',
      nodes: [{ id: 'cam', camera: { projection: 'perspective-3d' } }, { id: 'target' }],
      outputs: [
        { camera: { compositionInstances: [], terminal: ['cam'] }, target: { kind: 'viewport' } },
      ],
      motionTracks: [
        {
          id: 'intro',
          durationMs: 500,
          root: {
            type: 'keyframes',
            durationMs: 500,
            target: ['cam'],
            property: 'position',
            frames: [{ timeMs: 0, value: [0, 0, 4] }],
          },
        },
      ],
    });
    admitNativeRendererCommandFixture(project);
    render(<Harness />);

    fireEvent.doubleClick(screen.getByRole('button', { name: 'cam' }));
    const input = screen.getByRole('textbox', { name: 'Rename cam' });
    fireEvent.change(input, { target: { value: 'main-cam' } });
    fireEvent.keyDown(input, { key: 'Enter' });

    const stageData = () => useProjectStore.getState().admittedProject!.stages.hall!.data;
    await waitFor(() => expect(stageData().nodes[0]?.id).toBe('main-cam'));
    expect(stageData().outputs?.[0]?.camera.terminal).toEqual(['main-cam']);
    expect(stageData().motionTracks?.[0]?.root).toMatchObject({ target: ['main-cam'] });

    // Single Undo restores both the node ID and all same-record references.
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(stageData().nodes[0]?.id).toBe('cam');
    expect(stageData().outputs?.[0]?.camera.terminal).toEqual(['cam']);
    expect(stageData().motionTracks?.[0]?.root).toMatchObject({ target: ['cam'] });
  });

  it('warns before renaming a standalone Stage node referenced by external Rooms without mutating those Rooms', async () => {
    const project = makeProject({
      kind: 'stage',
      space: 'world-3d',
      nodes: [{ id: 'cam', camera: { projection: 'perspective-3d' } }],
      outputs: [
        { camera: { compositionInstances: [], terminal: ['cam'] }, target: { kind: 'viewport' } },
      ],
    });
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: {
        ...defaultRoomData(),
        stages: [
          {
            slotId: 'main',
            stage: { $ref: { collection: 'stages', id: 'hall' } },
            camera: 'cam',
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<Harness />);

    fireEvent.doubleClick(screen.getByRole('button', { name: 'cam' }));
    const input = screen.getByRole('textbox', { name: 'Rename cam' });
    fireEvent.change(input, { target: { value: 'hero-cam' } });
    fireEvent.keyDown(input, { key: 'Enter' });

    expect(await screen.findByText('External Rooms reference this node')).toBeInTheDocument();
    expect(screen.getByText('Foyer')).toBeInTheDocument();

    // Cancel aborts without mutating Stage.
    fireEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]?.id).toBe('cam');

    // Retry and proceed: Stage updates, external Room Save Unit stays untouched.
    fireEvent.doubleClick(screen.getByRole('button', { name: 'cam' }));
    const retryInput = screen.getByRole('textbox', { name: 'Rename cam' });
    fireEvent.change(retryInput, { target: { value: 'hero-cam' } });
    fireEvent.keyDown(retryInput, { key: 'Enter' });
    fireEvent.click(await screen.findByRole('button', { name: 'Proceed anyway' }));

    await waitFor(() =>
      expect(useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]?.id).toBe(
        'hero-cam',
      ),
    );
    const roomMount = useProjectStore.getState().admittedProject!.rooms.foyer!.data.stages?.[0];
    expect(roomMount && 'camera' in roomMount ? roomMount.camera : undefined).toBe('cam');
  });

  it('supports internal drag-and-drop reparenting (blocking cycles) and Project Explorer drops onto Scene Tree', async () => {
    const project = makeProject({
      kind: 'stage',
      space: 'world-3d',
      nodes: [{ id: 'parent', children: [{ id: 'child' }] }, { id: 'sibling' }],
    });
    admitNativeRendererCommandFixture(project);
    render(<Harness />);

    const parentRow = document.querySelector('[data-scene-tree-key=\'["parent"]\']') as HTMLElement;
    const childRow = document.querySelector(
      '[data-scene-tree-key=\'["parent","child"]\']',
    ) as HTMLElement;
    const siblingRow = document.querySelector(
      '[data-scene-tree-key=\'["sibling"]\']',
    ) as HTMLElement;

    // Cycle drop: dropping `parent` onto `child` is blocked.
    const cycleTransfer = createMockDataTransfer({
      [STAGE_TREE_NODE_MIME]: JSON.stringify({
        collection: 'stages',
        recordId: 'hall',
        path: ['parent'],
      }),
    });
    fireEvent.dragStart(parentRow, { dataTransfer: cycleTransfer });
    fireEvent.dragOver(childRow, { dataTransfer: cycleTransfer });
    fireEvent.drop(childRow, { dataTransfer: cycleTransfer });
    expect(
      useProjectStore.getState().admittedProject!.stages.hall!.data.nodes.map((n) => n.id),
    ).toEqual(['parent', 'sibling']);

    // Valid reparent: drop `sibling` onto `parent`.
    const reparentTransfer = createMockDataTransfer({
      [STAGE_TREE_NODE_MIME]: JSON.stringify({
        collection: 'stages',
        recordId: 'hall',
        path: ['sibling'],
      }),
    });
    fireEvent.dragStart(siblingRow, { dataTransfer: reparentTransfer });
    fireEvent.dragOver(parentRow, { dataTransfer: reparentTransfer });
    fireEvent.drop(parentRow, { dataTransfer: reparentTransfer });
    await waitFor(() =>
      expect(
        useProjectStore
          .getState()
          .admittedProject!.stages.hall!.data.nodes[0]?.children?.map((n) => n.id),
      ).toEqual(['child', 'sibling']),
    );

    // Project Explorer drop: drop 3D Model onto `parent` row.
    const explorerTransfer = createMockDataTransfer({
      [CANVAS_DROP_MIME]: JSON.stringify({
        projectInstanceId: useProjectStore.getState().projectInstanceId,
        collection: 'assets',
        id: 'hero-model',
      }),
    });
    fireEvent.dragOver(parentRow, { dataTransfer: explorerTransfer });
    fireEvent.drop(parentRow, { dataTransfer: explorerTransfer });
    await waitFor(() =>
      expect(
        useProjectStore
          .getState()
          .admittedProject!.stages.hall!.data.nodes[0]?.children?.map((n) => n.id),
      ).toEqual(['child', 'sibling', 'hero-model']),
    );
  });
});
