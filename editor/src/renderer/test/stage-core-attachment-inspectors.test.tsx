// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { useEffect } from 'react';
import { bakeColorAdjustments, neutralColorAdjustments } from '@/editors/stages/color-adjustments';
import { StageEditor } from '@/editors/stages/StageEditor';
import { useCommandStore } from '@/commands/command-store';
import { projectEdits } from '@/commands/project-editing';
import { useProjectStore } from '@/project/project-store';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { identityColorMatrix } from '../../shared/project-schema/stage-node-attachments';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import type {
  AppliedPreviewDocumentResult,
  StageTransientClear,
  StageTransientPatch,
} from '../../shared/focused-preview-contracts';
import type { PreviewHostLease } from '@/preview/preview-host-pool';

const host = vi.hoisted(() => ({
  configure: vi.fn().mockResolvedValue(undefined),
  finish: vi.fn().mockResolvedValue(undefined),
  clear: vi.fn().mockResolvedValue(undefined),
  transientPatch: vi
    .fn<(patch: StageTransientPatch) => Promise<void>>()
    .mockResolvedValue(undefined),
  transientClear: vi
    .fn<(clear: StageTransientClear) => Promise<void>>()
    .mockResolvedValue(undefined),
  transientCommitted: vi
    .fn<(clear: StageTransientClear) => Promise<void>>()
    .mockResolvedValue(undefined),
}));

vi.mock('@/preview/DerivedPreviewPane', () => {
  let committed: AppliedPreviewDocumentResult | null = null;
  const lease = {
    leaseId: 'core-inspector-test-lease',
    committedFocusedResult: () => committed,
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        setStageViewportEdit: host.configure,
        finishStageViewportDrag: host.finish,
        clearStageViewportOverlays: host.clear,
        applyStageTransientPatch: host.transientPatch,
        clearStageTransientPatch: host.transientClear,
        markStageTransientCommitted: host.transientCommitted,
        setFocusedPreviewSampleTime: vi.fn().mockResolvedValue(undefined),
        setFocusedControllerMode: vi.fn().mockResolvedValue(undefined),
        isFocusedControllerActive: () => false,
        subscribeFocusedControllerState: () => () => undefined,
      }),
  } as unknown as PreviewHostLease;
  return {
    DerivedPreviewPane: ({
      root,
      onLease,
      onFocusedDocumentApplied,
    }: {
      root?: { recordId: string };
      onLease?: (lease: PreviewHostLease) => void;
      onFocusedDocumentApplied?: (result: AppliedPreviewDocumentResult) => void;
    }) => {
      const project = useProjectStore((state) => state.projectInstanceId);
      const revision = useProjectStore((state) => state.projectRevision);
      useEffect(() => {
        onLease?.(lease);
      }, [onLease]);
      useEffect(() => {
        committed = {
          disposition: 'applied',
          kind: 'stage-preview',
          recordId: root?.recordId ?? 'hall',
          projectInstanceId: project!,
          revision: `sha256:${revision.toString(16).padStart(64, '0')}`,
          resourceStageGeneration: revision,
          sampleGeneration: revision + 1,
        };
        onFocusedDocumentApplied?.(committed);
      }, [onFocusedDocumentApplied, project, revision, root?.recordId]);
      return <div>Native preview</div>;
    },
  };
});

const tab = {
  id: 'tab:stage-detail:stages:hall',
  title: 'Hall',
  editorType: 'stage-detail',
  resource: {
    kind: 'record' as const,
    stableId: 'record:stages:hall',
    collection: 'stages',
    entityId: 'hall',
  },
};

function stubRaf() {
  const callbacks: FrameRequestCallback[] = [];
  vi.spyOn(window, 'requestAnimationFrame').mockImplementation((cb) => {
    callbacks.push(cb);
    return callbacks.length;
  });
  vi.spyOn(window, 'cancelAnimationFrame').mockImplementation(() => undefined);
  return () => {
    while (callbacks.length) {
      const cb = callbacks.shift()!;
      cb(performance.now());
    }
  };
}

function createBaseProject(space: 'canvas-2d' | 'world-3d') {
  const project = createAuthoringProject({ name: 'Core Inspectors Test' });
  project.assets.poster = {
    id: 'poster',
    label: 'Poster',
    data: {
      kind: 'image',
      aliases: [],
      source: { type: 'project-file', path: 'assets/poster.png' },
      imageMetadata: { width: 512, height: 256, hasAlpha: true, orientation: 1 },
    },
  };
  project.assets.tex = {
    id: 'tex',
    label: 'Brick Texture',
    data: {
      kind: 'image',
      aliases: [],
      source: { type: 'project-file', path: 'assets/tex.png' },
      imageMetadata: { width: 256, height: 256, hasAlpha: false, orientation: 1 },
    },
  };
  project.animations.walk = {
    id: 'walk',
    label: 'Walk Cycle',
    data: {
      kind: 'animation',
      canvas: { width: 200, height: 100 },
      defaultMotionId: 'idle',
      motions: [
        {
          id: 'idle',
          kind: 'sprite-sequence',
          frames: [{ image: { $ref: { collection: 'assets', id: 'poster' } }, durationMs: 100 }],
          markers: [],
        },
      ],
    },
  };
  project.materials.mat2d = {
    id: 'mat2d',
    label: '2D Glow',
    data: defaultMaterialData('2D Glow', 'engine-2d'),
  };
  project.materials.mat3d = {
    id: 'mat3d',
    label: '3D Metal',
    data: defaultMaterialData('3D Metal', 'engine-3d-pbr'),
  };
  project.layouts.hud = {
    id: 'hud',
    label: 'HUD Layout',
    data: defaultLayoutData('HUD Layout'),
  };
  project.layouts.panel = {
    id: 'panel',
    label: 'Panel Layout',
    data: defaultLayoutData('Panel Layout'),
  };
  project.stages.hall = {
    id: 'hall',
    label: 'Hall',
    data: {
      kind: 'stage',
      space,
      nodes:
        space === 'canvas-2d'
          ? [
              { id: 'cam-main', camera: { projection: 'canvas-2d', referenceSize: [1920, 1080] } },
              {
                id: 'cam-close',
                camera: { projection: 'canvas-2d', referenceSize: [1280, 720], zoom: 1.5 },
              },
              {
                id: 'sprite',
                visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'poster' } } },
                bounds: { x: -128, y: -64, width: 256, height: 128 },
                visualOpacity: 0.8,
              },
              {
                id: 'overlay-ui',
                canvasLayout: {
                  layout: { $ref: { collection: 'layouts', id: 'hud' } },
                  mode: 'bounds',
                },
              },
            ]
          : [
              {
                id: 'cam-main',
                transform: { position: [0, 0, 5] },
                camera: { projection: 'perspective-3d', fovDeg: 50, near: 0.1, far: 100 },
              },
              {
                id: 'cam-alt',
                transform: { position: [3, 2, 5] },
                camera: { projection: 'orthographic-3d', verticalSize: 6, near: 0.1, far: 100 },
              },
              {
                id: 'crate',
                mesh: { primitive: 'box', size: [1, 1, 1] },
              },
              {
                id: 'screen',
                mesh: { primitive: 'plane', size: [2, 1, 1] },
                layoutSurface: {
                  layout: { $ref: { collection: 'layouts', id: 'panel' } },
                  surface: 'main-screen',
                  width: 512,
                  height: 256,
                },
              },
              {
                id: 'spot-key',
                light: {
                  kind: 'spot',
                  color: '#ffffff',
                  intensity: 2,
                  range: 12,
                  innerConeAngleDeg: 15,
                  outerConeAngleDeg: 45,
                  castShadows: false,
                },
              },
            ],
      outputs: [
        {
          camera: { compositionInstances: [], terminal: ['cam-main'] },
          target: { kind: 'viewport' },
        },
      ],
    },
  };
  return project;
}

describe('Core Attachment & Stage Outputs Inspectors (#862)', () => {
  beforeEach(() => {
    host.configure.mockClear();
    host.finish.mockClear();
    host.clear.mockClear();
    host.transientPatch.mockClear();
    host.transientClear.mockClear();
    host.transientCommitted.mockClear();
    useHotspotFocusStore.getState().reset();
  });

  afterEach(() => {
    cleanup();
    vi.restoreAllMocks();
  });

  it('attaches a Simulation Surface, edits brush bounds and restores it after removal', async () => {
    const project = createAuthoringProject();
    project.materials.water = {
      id: 'water',
      label: 'Water',
      data: defaultMaterialData('Water', 'simulation-shallow-water'),
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        continuity: 'room-local',
        nodes: [{ id: 'pond' }],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'pond' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Simulation Surface' }));
    const surface = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[0]?.simulationSurface;
    const width = await screen.findByLabelText('Texture width');
    fireEvent.change(width, { target: { value: '128' } });
    fireEvent.blur(width);
    await waitFor(() => expect(surface()?.resolution.width).toBe(128));
    fireEvent.click(screen.getByRole('switch', { name: 'Pointer brush' }));
    const boundsWidth = await screen.findByLabelText('Bounds width');
    fireEvent.change(boundsWidth, { target: { value: '40' } });
    fireEvent.blur(boundsWidth);
    await waitFor(() => expect(surface()?.pointerBrush?.interactionBounds?.width).toBe(40));
    fireEvent.click(screen.getByRole('button', { name: 'Remove Simulation Surface' }));
    await waitFor(() => expect(surface()).toBeUndefined());
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(surface()?.pointerBrush?.interactionBounds?.width).toBe(40);
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(surface()).toBeUndefined();
  });

  it('attaches a Particle Emitter, edits it and restores it after removal', async () => {
    const project = createAuthoringProject();
    const material = (id: string, preset: Parameters<typeof defaultMaterialData>[1]) => {
      project.materials[id] = { id, label: id, data: defaultMaterialData(id, preset) };
    };
    material('move-a', 'particle-process-standard');
    material('move-b', 'particle-process-standard');
    material('draw', 'particle-draw-standard');
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        continuity: 'room-local',
        nodes: [{ id: 'sparks' }],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sparks' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Particle Emitter' }));
    const emitter = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[0]?.particleEmitter;
    const edit = async (label: string, value: string) => {
      const input = await screen.findByLabelText(label);
      fireEvent.change(input, { target: { value } });
      fireEvent.blur(input);
    };
    (await screen.findByRole('combobox', { name: 'Particle Process Material' })).focus();
    await userEvent.keyboard('{ArrowDown}');
    await screen.findByRole('option', { name: 'move-b' });
    expect(screen.queryByRole('option', { name: 'draw' })).toBeNull();
    await userEvent.click(await screen.findByRole('option', { name: 'move-b' }));
    await waitFor(() => expect(emitter()?.processMaterial.material.$ref.id).toBe('move-b'));
    await edit('Particles per burst', '500');
    await waitFor(() => expect(emitter()?.burstCount).toBe(500));
    // A smaller pool takes the burst with it, because the schema rejects a larger burst.
    await edit('Max particles', '200');
    await waitFor(() => expect(emitter()).toMatchObject({ maxParticles: 200, burstCount: 200 }));
    fireEvent.click(screen.getByRole('switch', { name: 'Emitting' }));
    await waitFor(() => expect(emitter()?.emitting).toBe(false));
    fireEvent.click(screen.getByRole('switch', { name: 'Pointer brush' }));
    await waitFor(() => expect(emitter()?.pointerBrush?.interactionBounds).toBeDefined());
    const edited = emitter();
    fireEvent.click(screen.getByRole('button', { name: 'Remove Particle Emitter' }));
    await waitFor(() => expect(emitter()).toBeUndefined());
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(emitter()).toEqual(edited);
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(emitter()).toBeUndefined();
  });

  it('auto-creates a chosen starter Material when attaching Simulation Surface without existing simulation Materials', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        continuity: 'room-local',
        nodes: [{ id: 'pond' }],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'pond' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Simulation Surface' }));
    expect(await screen.findByRole('button', { name: /Shallow Water/ })).toBeEnabled();
    fireEvent.click(screen.getByRole('button', { name: /Trail Fade/ }));
    const current = () => useProjectStore.getState().admittedProject!;
    await waitFor(() =>
      expect(
        current().stages.hall?.data.nodes[0]?.simulationSurface?.material.material.$ref.id,
      ).toBe('simulation-trail-fade'),
    );
    expect(current().materials['simulation-trail-fade']?.data.base).toEqual({
      kind: 'preset',
      preset: 'simulation-trail-fade',
    });
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(current().stages.hall?.data.nodes[0]?.simulationSurface).toBeUndefined();
    expect(current().materials['simulation-trail-fade']).toBeUndefined();
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(current().stages.hall?.data.nodes[0]?.simulationSurface?.material.material.$ref.id).toBe(
      'simulation-trail-fade',
    );
    expect(current().materials['simulation-trail-fade']).toBeDefined();
  });

  it('auto-creates only missing starter Materials when attaching Particle Emitter in one undoable batch', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        continuity: 'room-local',
        nodes: [{ id: 'flame' }, { id: 'sparks' }],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    const current = () => useProjectStore.getState().admittedProject!;

    // 1. Both roles missing: creates both standard particle Materials and attaches atomically.
    fireEvent.click(screen.getByRole('button', { name: 'flame' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Particle Emitter' }));
    await waitFor(() =>
      expect(current().stages.hall?.data.nodes[0]?.particleEmitter).toMatchObject({
        processMaterial: {
          material: { $ref: { collection: 'materials', id: 'particle-process-standard' } },
        },
        drawMaterial: {
          material: { $ref: { collection: 'materials', id: 'particle-draw-standard' } },
        },
      }),
    );
    expect(current().materials['particle-process-standard']?.data.base).toEqual({
      kind: 'preset',
      preset: 'particle-process-standard',
    });
    expect(current().materials['particle-draw-standard']?.data.base).toEqual({
      kind: 'preset',
      preset: 'particle-draw-standard',
    });
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(current().stages.hall?.data.nodes[0]?.particleEmitter).toBeUndefined();
    expect(current().materials['particle-process-standard']).toBeUndefined();
    expect(current().materials['particle-draw-standard']).toBeUndefined();
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(current().stages.hall?.data.nodes[0]?.particleEmitter).toBeDefined();

    // 2. Only one role missing: reuses the existing Material and creates only the missing one.
    cleanup();
    const partial = createAuthoringProject();
    partial.materials['custom-process'] = {
      id: 'custom-process',
      label: 'Custom Process',
      data: defaultMaterialData('Custom Process', 'particle-process-standard'),
    };
    partial.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        continuity: 'room-local',
        nodes: [{ id: 'sparks' }],
      },
    };
    admitNativeRendererCommandFixture(partial);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sparks' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Particle Emitter' }));
    await waitFor(() =>
      expect(current().stages.hall?.data.nodes[0]?.particleEmitter).toMatchObject({
        processMaterial: { material: { $ref: { collection: 'materials', id: 'custom-process' } } },
        drawMaterial: {
          material: { $ref: { collection: 'materials', id: 'particle-draw-standard' } },
        },
      }),
    );
    expect(current().materials['particle-process-standard']).toBeUndefined();
    expect(current().materials['particle-draw-standard']).toBeDefined();
  });

  it('edits Visual properties, launches Edit Regions, and live-scrubs visualOpacity with single Undo commit and Escape cancel', async () => {
    const flushRaf = stubRaf();
    admitNativeRendererCommandFixture(createBaseProject('canvas-2d'));
    render(<StageEditor tab={tab} />);

    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));

    // Edit sourceUv, clock, scrollPerSecond, and Canvas 2D material
    fireEvent.click(screen.getByRole('button', { name: 'Add Source UV' }));
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.sourceUv,
      ).toEqual({ x: 0, y: 0, width: 1, height: 1 }),
    );

    fireEvent.change(screen.getByLabelText('Clock'), {
      target: { value: 'unscaled-presentation' },
    });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.visualClock,
      ).toBe('unscaled-presentation'),
    );

    fireEvent.click(screen.getByRole('button', { name: 'Add Scroll' }));
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.scrollPerSecond,
      ).toEqual([0, 0]),
    );

    fireEvent.change(screen.getByLabelText('Material'), { target: { value: 'mat2d' } });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.materialApplication
          ?.material.$ref.id,
      ).toBe('mat2d'),
    );

    // Edit Input Regions launches Hotspot Focus
    fireEvent.click(screen.getByRole('button', { name: 'Edit Input Regions' }));
    expect(useHotspotFocusStore.getState().sessionsByTabId[tab.id]).toBeTruthy();
    act(() => useHotspotFocusStore.getState().reset());

    // Switch source to Color Rect
    fireEvent.change(screen.getByLabelText('Source'), { target: { value: 'color' } });
    await waitFor(() => {
      const node = useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2];
      expect(node?.visual).toBeUndefined();
      expect(node?.visualColor).toBe('#5b8def');
    });

    // Live-scrub visualOpacity via label drag handle: zero commits during drag, single Undo commit on release
    const opacityInput = screen.getByLabelText('Opacity');
    const opacityHandle = opacityInput.parentElement?.querySelector(
      '[data-scrub-handle="label"]',
    ) as HTMLElement;
    expect(opacityHandle).toBeTruthy();
    const historyBefore = useCommandStore.getState().history.entries.length;
    host.transientPatch.mockClear();
    fireEvent.pointerDown(opacityHandle, { button: 0, pointerId: 10, clientX: 100 });
    fireEvent.pointerMove(opacityHandle, { pointerId: 10, clientX: 60 });
    act(() => flushRaf());
    expect(host.transientPatch).toHaveBeenCalledWith(
      expect.objectContaining({
        nodePath: ['sprite'],
        ops: [{ op: 'replace', path: '/visualOpacity', value: 0.7 }],
      }),
    );
    expect(useCommandStore.getState().history.entries.length).toBe(historyBefore);
    fireEvent.pointerUp(opacityHandle, { pointerId: 10, clientX: 60 });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.visualOpacity,
      ).toBe(0.7),
    );
    expect(useCommandStore.getState().history.entries.length).toBe(historyBefore + 1);

    // Verify transient scrub on Canvas 2D Camera zoom
    fireEvent.click(screen.getByRole('button', { name: 'cam-close' }));
    const zoomInput = screen.getByLabelText('Zoom');
    const historyBeforeZoom = useCommandStore.getState().history.entries.length;
    fireEvent.keyDown(zoomInput, { key: 'ArrowUp' });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[1]?.camera,
      ).toMatchObject({ zoom: 1.55 }),
    );
    expect(useCommandStore.getState().history.entries.length).toBe(historyBeforeZoom + 1);

    // Set cam-close as active viewport camera
    fireEvent.click(screen.getByRole('button', { name: 'Set as Active Viewport Camera' }));
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.outputs?.[0]?.camera.terminal,
      ).toEqual(['cam-close']),
    );
    expect(screen.getByRole('button', { name: 'Active Viewport Camera' })).toBeDisabled();
    flushRaf();
  });

  it('edits Mesh primitive, live-scrubs size with transient ops & Escape revert, enforces material/transparent/shadow rules, and locks plane for Layout Surface', async () => {
    const flushRaf = stubRaf();
    const project = createBaseProject('world-3d');
    project.materials.paint = {
      id: 'paint',
      label: 'Paint',
      data: defaultMaterialData('Paint', 'engine-3d-pbr'),
    };
    const application = {
      material: { $ref: { collection: 'materials' as const, id: 'mat3d' } },
      parameters: {
        u_test: { type: 'float' as const, source: { kind: 'literal' as const, value: 0.5 } },
      },
      textures: {},
    };
    project.stages.hall!.data.nodes.push({
      id: 'painted-crate',
      mesh: { primitive: 'box', materialApplication: application },
    });
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);

    fireEvent.click(screen.getByRole('button', { name: 'crate' }));

    // Live-scrub size X via axis handle: zero commits during drag, one commit on release
    const sizeXInput = screen.getByLabelText('Size X');
    const sizeXHandle = sizeXInput.parentElement?.querySelector(
      '[data-scrub-handle="x"]',
    ) as HTMLElement;
    expect(sizeXHandle).toBeTruthy();

    const historyBefore = useCommandStore.getState().history.entries.length;
    fireEvent.pointerDown(sizeXHandle, { button: 0, pointerId: 1, clientX: 100 });
    fireEvent.pointerMove(sizeXHandle, { pointerId: 1, clientX: 140 });
    act(() => flushRaf());

    expect(host.transientPatch).toHaveBeenCalledWith(
      expect.objectContaining({
        nodePath: ['crate'],
        ops: [{ op: 'replace', path: '/mesh/size', value: [2, 1, 1] }],
      }),
    );
    expect(useCommandStore.getState().history.entries.length).toBe(historyBefore);

    // Cancel with Escape -> reverts without committing
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(host.transientClear).toHaveBeenCalled();
    expect(useCommandStore.getState().history.entries.length).toBe(historyBefore);

    // Drag again and release -> one atomic Undo entry
    host.transientPatch.mockClear();
    fireEvent.pointerDown(sizeXHandle, { button: 0, pointerId: 2, clientX: 100 });
    fireEvent.pointerMove(sizeXHandle, { pointerId: 2, clientX: 140 });
    act(() => flushRaf());
    fireEvent.pointerUp(sizeXHandle, { pointerId: 2, clientX: 140 });

    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.mesh?.size,
      ).toEqual([2, 1, 1]),
    );
    expect(useCommandStore.getState().history.entries.length).toBe(historyBefore + 1);

    // Enable transparent -> disables castShadows
    fireEvent.click(screen.getByRole('switch', { name: 'Transparent (blend-only)' }));
    await waitFor(() => {
      const mesh = useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.mesh;
      expect(mesh?.transparent).toBe(true);
      expect(mesh?.castShadows).toBeUndefined();
    });
    expect(screen.getByRole('switch', { name: 'Cast shadows' })).toHaveAttribute(
      'aria-disabled',
      'true',
    );

    // Selecting a Material clears transparent and hides the transparent toggle
    fireEvent.change(screen.getByLabelText('Material'), { target: { value: 'mat3d' } });
    await waitFor(() => {
      const mesh = useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.mesh;
      expect(mesh?.materialApplication?.material.$ref.id).toBe('mat3d');
      expect(mesh?.transparent).toBeUndefined();
    });
    expect(screen.queryByRole('switch', { name: 'Transparent (blend-only)' })).toBeNull();

    // Selecting texture
    fireEvent.change(screen.getByLabelText('Texture'), { target: { value: 'tex' } });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.mesh?.texture?.$ref
          .id,
      ).toBe('tex'),
    );

    // Node with Layout Surface locks Mesh primitive to plane and lets author edit Layout Surface
    fireEvent.click(screen.getByRole('button', { name: 'screen' }));
    expect(screen.getByLabelText('Primitive')).toBeDisabled();
    const surfaceInput = screen.getByLabelText('Surface ID');
    fireEvent.change(surfaceInput, { target: { value: 'hud-panel' } });
    fireEvent.blur(surfaceInput);
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[3]?.layoutSurface
          ?.surface,
      ).toBe('hud-panel'),
    );
    expect(screen.getByText(/Est\. GPU:/)).toBeInTheDocument();
    const widthInput = screen.getByLabelText('Width (px)');
    fireEvent.change(widthInput, { target: { value: '256' } });
    fireEvent.blur(widthInput);
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[3]?.layoutSurface
          ?.width,
      ).toBe(256),
    );
    expect(screen.getByText(/Panel aspect/)).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'painted-crate' }));
    const readPaintedMesh = () =>
      useProjectStore
        .getState()
        .admittedProject!.stages.hall!.data.nodes.find((node) => node.id === 'painted-crate')?.mesh;
    const material = screen.getByLabelText('Material') as HTMLSelectElement;
    expect(Array.from(material.options, (option) => option.value)).toEqual(['', 'mat3d', 'paint']);
    fireEvent.change(material, { target: { value: 'paint' } });
    await waitFor(() =>
      expect(readPaintedMesh()?.materialApplication?.material.$ref.id).toBe('paint'),
    );
    expect(readPaintedMesh()?.materialApplication?.parameters).toEqual(application.parameters);
    fireEvent.click(screen.getByLabelText('Receive shadows'));
    await waitFor(() => expect(readPaintedMesh()?.receiveShadows).toBe(false));
    expect(readPaintedMesh()?.materialApplication?.parameters).toEqual(application.parameters);
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(readPaintedMesh()?.receiveShadows).toBeUndefined();
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(readPaintedMesh()?.materialApplication).toEqual(application);
  });

  it('edits a sparse Blend Mode, gates it on Mesh transparency, and removes it with its target', async () => {
    const project = createBaseProject('world-3d');
    project.stages.hall!.data.nodes[2]!.compositing = {};
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'crate' }));
    const node = () => useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2];

    expect(screen.getByLabelText('Blend Mode')).toHaveValue('normal');
    expect(screen.getByRole('option', { name: 'Add' })).toBeDisabled();
    fireEvent.click(screen.getByRole('switch', { name: 'Transparent (blend-only)' }));
    await waitFor(() => expect(node()?.mesh?.transparent).toBe(true));
    expect(screen.getByRole('option', { name: 'Add' })).toBeEnabled();

    fireEvent.change(screen.getByLabelText('Blend Mode'), { target: { value: 'multiply' } });
    await waitFor(() => expect(node()?.compositing).toEqual({ blendMode: 'multiply' }));
    fireEvent.change(screen.getByLabelText('Blend Mode'), { target: { value: 'normal' } });
    await waitFor(() => expect(node()?.compositing).toEqual({}));

    fireEvent.click(screen.getByRole('button', { name: 'Remove Mesh' }));
    await waitFor(() => expect(node()?.mesh).toBeUndefined());
    expect(node()).not.toHaveProperty('compositing');
  });

  it('adds, edits and removes an Audio Source beside a drawable', async () => {
    const project = createBaseProject('world-3d');
    project.assets.hum = {
      id: 'hum',
      label: 'Hum',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/hum.ogg' },
        aliases: [],
        extension: '.ogg',
        imageMetadata: null,
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'crate' }));
    const node = () => useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2];
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(await screen.findByRole('button', { name: /Audio Source/ }));
    const asset = { $ref: { collection: 'assets', id: 'hum' } };
    await waitFor(() => expect(node()?.audioSource).toMatchObject({ asset }));
    expect(node()?.mesh).toBeDefined();

    const pitch = screen.getByLabelText('Pitch');
    fireEvent.focus(pitch);
    fireEvent.change(pitch, { target: { value: '2' } });
    fireEvent.blur(pitch);
    await waitFor(() => expect(node()?.audioSource?.pitch).toBe(2));
    fireEvent.change(screen.getByLabelText('Purpose'), { target: { value: 'sound-effect' } });
    await waitFor(() => expect(node()?.audioSource?.purpose).toBe('sound-effect'));
    const chooseLoop = async (name: string) => {
      screen.getByRole('combobox', { name: 'Loop range' }).focus();
      await userEvent.keyboard('{ArrowDown}');
      await userEvent.click(await screen.findByRole('option', { name }));
    };
    await chooseLoop('Custom range');
    await waitFor(() =>
      expect(node()?.audioSource?.loopRange).toEqual({ startMs: 0, endMs: 1000 }),
    );
    await chooseLoop('Inherit asset loop');
    await waitFor(() => expect(node()?.audioSource).not.toHaveProperty('loopRange'));
    await chooseLoop('Full asset');
    const mode = screen.getByLabelText('Playback');
    fireEvent.change(mode, { target: { value: 'interval' } });
    await waitFor(() =>
      expect(node()?.audioSource).toMatchObject({
        playback: 'interval',
        minIntervalMs: 2000,
        maxIntervalMs: 8000,
      }),
    );
    expect(node()?.audioSource).not.toHaveProperty('loopRange');
    const variation = screen.getByLabelText(/^Pitch variation/);
    fireEvent.focus(variation);
    fireEvent.change(variation, { target: { value: '3' } });
    fireEvent.blur(variation);
    await waitFor(() => expect(node()?.audioSource?.pitchJitter).toBe(3));
    fireEvent.change(mode, { target: { value: 'one-shot' } });
    await waitFor(() => expect(node()?.audioSource?.playback).toBe('one-shot'));
    expect(node()?.audioSource).not.toHaveProperty('minIntervalMs');
    expect(node()?.audioSource?.pitchJitter).toBe(3);
    expect(screen.queryByLabelText('Playing')).toBeNull();
    fireEvent.click(screen.getByRole('button', { name: 'Remove Audio Source' }));
    await waitFor(() => expect(node()).not.toHaveProperty('audioSource'));
  });

  it('adds, reshapes and removes Colliders and refuses invalid geometry', async () => {
    admitNativeRendererCommandFixture(createBaseProject('world-3d'));
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'crate' }));
    const colliders = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.colliders;
    const edit = (label: string, value: string) => {
      const input = screen.getByLabelText(label);
      fireEvent.focus(input);
      fireEvent.change(input, { target: { value } });
      fireEvent.blur(input);
    };
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(await screen.findByRole('button', { name: /Colliders/ }));
    await waitFor(() =>
      expect(colliders()).toEqual([{ id: 'collider', shape: { kind: 'box', size: [1, 1, 1] } }]),
    );
    edit('Collider ID', 'panel');
    await waitFor(() => expect(colliders()?.[0]?.id).toBe('panel'));
    edit('Layer mask', '4294967295');
    await waitFor(() => expect(colliders()?.[0]?.layers).toBe(0xffffffff));

    // Only a polygon can contain, so the role brings its shape along.
    fireEvent.change(screen.getByLabelText('Role'), { target: { value: 'containment' } });
    await waitFor(() => expect(colliders()?.[0]?.shape.kind).toBe('polygon'));
    fireEvent.click(screen.getByRole('switch', { name: 'Limit height' }));
    await waitFor(() => expect(colliders()?.[0]?.shape).toMatchObject({ yMin: 0, yMax: 2 }));
    edit('Bottom Y', '5');
    expect(await screen.findByRole('alert')).toHaveTextContent('yMin must be below yMax.');
    edit('Point 1 X', '3');
    expect(await screen.findByRole('alert')).toHaveTextContent('must not intersect itself');
    expect(colliders()?.[0]?.shape).toMatchObject({ yMin: 0, points: { 0: [-0.5, -0.5] } });

    fireEvent.click(screen.getByRole('button', { name: 'Add Collider' }));
    await waitFor(() => expect(colliders()).toHaveLength(2));
    fireEvent.click(screen.getByRole('button', { name: 'Remove Collider panel' }));
    await waitFor(() => expect(colliders()?.map((item) => item.id)).toEqual(['collider']));
    fireEvent.click(screen.getByRole('button', { name: 'Remove Collider collider' }));
    await waitFor(() => expect(colliders()).toBeUndefined());
  });

  it('drops the Sway of a World plane that becomes a box', async () => {
    const project = createBaseProject('world-3d');
    const { id } = project.stages.hall!.data.nodes[2]!;
    project.stages.hall!.data.nodes[2] = {
      id,
      mesh: { primitive: 'plane', size: [1, 1, 1] },
      gridMesh: { columns: 8, rows: 8 },
      deformation: { kind: 'sway', amplitude: 0.1 },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: id }));
    const node = () => useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2];
    expect(screen.getByLabelText('Deformation Clock')).toBeEnabled();

    fireEvent.change(screen.getByLabelText('Primitive'), { target: { value: 'box' } });
    await waitFor(() => expect(node()?.mesh?.primitive).toBe('box'));
    expect(node()).not.toHaveProperty('gridMesh');
    expect(node()).not.toHaveProperty('deformation');
  });

  it('edits Sway inside its contract domain and picks an influence channel', async () => {
    const project = createBaseProject('canvas-2d');
    const { id } = project.stages.hall!.data.nodes[2]!;
    project.stages.hall!.data.nodes[2] = {
      id,
      visualColor: '#ffffff',
      gridMesh: { columns: 8, rows: 8 },
      deformation: { kind: 'sway', amplitude: 10 },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: id }));
    const deformation = () => {
      const value =
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.deformation;
      return value?.kind === 'sway' ? value : undefined;
    };
    const enter = (label: string, value: string) => {
      const input = screen.getByLabelText(label);
      fireEvent.focus(input);
      fireEvent.change(input, { target: { value } });
      fireEvent.blur(input);
    };
    enter('Amplitude', '24');
    await waitFor(() => expect(deformation()?.amplitude).toBe(24));
    enter('Direction Y', '1');
    await waitFor(() => expect(deformation()?.direction).toEqual([1, 1]));
    fireEvent.change(screen.getByLabelText('Deformation Clock'), { target: { value: 'unscaled' } });
    await waitFor(() => expect(deformation()?.clock).toBe('unscaled'));

    expect(screen.queryByLabelText('Influence Channel')).toBeNull();
    const image = { $ref: { collection: 'assets', id: 'tex' } };
    fireEvent.change(screen.getByLabelText('Influence Image'), { target: { value: 'tex' } });
    await waitFor(() => expect(deformation()?.influence).toEqual({ image }));
    fireEvent.change(screen.getByLabelText('Influence Channel'), { target: { value: 'b' } });
    await waitFor(() => expect(deformation()?.influence).toEqual({ image, channel: 'b' }));
    fireEvent.change(screen.getByLabelText('Influence Image'), { target: { value: '' } });
    await waitFor(() => expect(deformation()?.influence).toBeUndefined());
  });

  it('articulates four slots of one weight image and keeps their values apart', async () => {
    const project = createBaseProject('canvas-2d');
    const { id } = project.stages.hall!.data.nodes[2]!;
    project.stages.hall!.data.nodes[2] = {
      id,
      visualColor: '#ffffff',
      gridMesh: { columns: 8, rows: 8 },
      deformation: { kind: 'sway', amplitude: 10 },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: id }));
    const deformation = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.deformation;
    const enter = (label: string, value: string) => {
      const input = screen.getByLabelText(label);
      fireEvent.focus(input);
      fireEvent.change(input, { target: { value } });
      fireEvent.blur(input);
    };
    const image = { $ref: { collection: 'assets', id: 'tex' } };
    const influence = { image };
    // Without weights the behavior has nothing to blend.
    expect(screen.getByRole('option', { name: 'Weighted Transform' })).toBeDisabled();
    fireEvent.change(screen.getByLabelText('Influence Image'), { target: { value: 'tex' } });
    await waitFor(() =>
      expect(screen.getByRole('option', { name: 'Weighted Transform' })).toBeEnabled(),
    );
    fireEvent.change(screen.getByLabelText('Deformation Kind'), {
      target: { value: 'weightedTransform' },
    });
    await waitFor(() =>
      expect(deformation()).toEqual({ kind: 'weightedTransform', influence, r: {} }),
    );
    expect(screen.queryByLabelText('Deformation Clock')).toBeNull();
    expect(screen.queryByLabelText('Influence Channel')).toBeNull();
    expect(screen.queryByLabelText('B Rotation')).toBeNull();

    fireEvent.click(screen.getByRole('checkbox', { name: 'Blue' }));
    await waitFor(() => expect(deformation()).toMatchObject({ b: {} }));
    enter('R Rotation', '15');
    await waitFor(() => expect(deformation()).toMatchObject({ r: { rotation: 15 }, b: {} }));
    enter('B Scale X', '-1');
    await waitFor(() => expect(deformation()).toMatchObject({ b: { scale: [-1, 1] } }));
    enter('B Pivot Y', '1');
    await waitFor(() =>
      expect(deformation()).toEqual({
        kind: 'weightedTransform',
        influence,
        r: { rotation: 15 },
        b: { scale: [-1, 1], pivot: [0.5, 1] },
      }),
    );
    fireEvent.click(screen.getByRole('checkbox', { name: 'Red' }));
    await waitFor(() => expect(deformation()).not.toHaveProperty('r'));
    fireEvent.change(screen.getByLabelText('Deformation Kind'), { target: { value: 'sway' } });
    await waitFor(() => expect(deformation()).toEqual({ kind: 'sway', influence }));
  });

  it('gives each deformation kind its own controls and a start in Stage units', async () => {
    const project = createBaseProject('world-3d');
    const { id } = project.stages.hall!.data.nodes[2]!;
    project.stages.hall!.data.nodes[2] = {
      id,
      mesh: { primitive: 'plane', size: [1, 1, 1] },
      gridMesh: { columns: 8, rows: 8 },
      deformation: { kind: 'sway', amplitude: 0.1 },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: id }));
    const deformation = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.deformation;
    const choose = (label: string, value: string) =>
      fireEvent.change(screen.getByLabelText(label), { target: { value } });
    const enter = (label: string, value: string) => {
      const input = screen.getByLabelText(label);
      fireEvent.focus(input);
      fireEvent.change(input, { target: { value } });
      fireEvent.blur(input);
    };
    choose('Deformation Kind', 'bend');
    await waitFor(() => expect(deformation()).toEqual({ kind: 'bend', angle: 45, tilt: 90 }));
    expect(screen.queryByLabelText('Deformation Clock')).toBeNull();
    enter('Bend Pivot Y', '0.5');
    await waitFor(() => expect(deformation()).toMatchObject({ pivot: [0.5, 0.5] }));

    choose('Deformation Kind', 'wave');
    await waitFor(() => expect(deformation()).toMatchObject({ kind: 'wave', wavelength: 1 }));
    choose('Deformation Clock', 'unscaled');
    await waitFor(() => expect(deformation()).toMatchObject({ clock: 'unscaled' }));

    choose('Deformation Kind', 'expand');
    await waitFor(() => expect(deformation()).toEqual({ kind: 'expand', scale: [1.1, 1.1] }));
    enter('Strength', '0.5');
    await waitFor(() => expect(deformation()).toMatchObject({ strength: 0.5 }));

    // A map has nothing to read without an image.
    expect(screen.getByRole('option', { name: 'Displacement Map' })).toBeDisabled();
    choose('Influence Image', 'tex');
    await waitFor(() =>
      expect(screen.getByRole('option', { name: 'Displacement Map' })).toBeEnabled(),
    );
    choose('Deformation Kind', 'displacementMap');
    const start = {
      kind: 'displacementMap',
      influence: { image: { $ref: { collection: 'assets', id: 'tex' } } },
      amplitude: [0.1, 0.1],
    };
    await waitFor(() => expect(deformation()).toEqual(start));
    expect(screen.queryByLabelText('Influence Channel')).toBeNull();
    choose('Z Channel', 'r');
    await waitFor(() => expect(deformation()).toMatchObject({ channels: ['r', 'g', 'r'] }));
    fireEvent.click(screen.getByRole('checkbox', { name: 'Alpha Scales Movement' }));
    await waitFor(() => expect(deformation()).toMatchObject({ alphaInfluence: true }));
    enter('Depth', '-2');
    await waitFor(() =>
      expect(deformation()).toEqual({
        ...start,
        channels: ['r', 'g', 'r'],
        alphaInfluence: true,
        depth: -2,
      }),
    );

    choose('Deformation Kind', 'interactiveRipple');
    await waitFor(() =>
      expect(deformation()).toMatchObject({
        kind: 'interactiveRipple',
        radius: 1,
        amplitude: 0.1,
        wavelength: 0.5,
      }),
    );
    choose('Center Source', 'pointer');
    await waitFor(() => expect(deformation()).toMatchObject({ centerMode: 'pointer' }));
    choose('Deformation Clock', 'unscaled');
    await waitFor(() => expect(deformation()).toMatchObject({ clock: 'unscaled' }));
    enter('Phase', '90');
    await waitFor(() => expect(deformation()).toMatchObject({ phase: 90 }));
  });

  it('edits a Visual Mask and offers Node coordinates only to bounded groups', async () => {
    const project = createBaseProject('canvas-2d');
    const { id } = project.stages.hall!.data.nodes[2]!;
    project.stages.hall!.data.nodes[2] = { id, flatten: true, compositing: {} };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: id }));
    const mask = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.compositing?.mask;
    const image = { $ref: { collection: 'assets', id: 'tex' } };

    fireEvent.change(screen.getByLabelText('Mask Image'), { target: { value: 'tex' } });
    await waitFor(() => expect(mask()).toEqual({ image }));
    expect(screen.getByRole('option', { name: 'Node' })).toBeDisabled();
    fireEvent.change(screen.getByLabelText('Channel'), { target: { value: 'g' } });
    await waitFor(() => expect(mask()).toEqual({ image, channel: 'g' }));
    expect(screen.queryByLabelText('Cutoff')).toBeNull();
    fireEvent.change(screen.getByLabelText('Coverage'), { target: { value: 'threshold' } });
    await waitFor(() => expect(mask()?.coverage).toBe('threshold'));
    const feather = screen.getByLabelText('Feather');
    fireEvent.focus(feather);
    fireEvent.change(feather, { target: { value: '0.25' } });
    fireEvent.blur(feather);
    await waitFor(() => expect(mask()?.feather).toBe(0.25));

    fireEvent.click(screen.getByRole('button', { name: 'Remove Visual Mask' }));
    await waitFor(() => expect(mask()).toBeUndefined());
  });

  it('bakes color adjustments into one stored matrix and keeps a clip when its target goes', async () => {
    const project = createBaseProject('canvas-2d');
    const target = project.stages.hall!.data.nodes[2]!;
    const { id } = target;
    const clip = { x: 0, y: 0, width: 40, height: 20 };
    project.stages.hall!.data.nodes[2] = { id, flatten: true, compositing: { clip } };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: id }));
    const node = () => useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2];
    const edit = (label: string, value: string) => {
      const field = screen.getByLabelText(label);
      fireEvent.focus(field);
      fireEvent.change(field, { target: { value } });
      fireEvent.blur(field);
    };

    const toggle = screen.getByRole('switch', { name: 'Emission' });
    fireEvent.click(toggle);
    await waitFor(() => expect(node()?.compositing).toEqual({ clip, emission: {} }));
    edit('Emission Strength', '0');
    await waitFor(() => expect(node()?.compositing?.emission).toEqual({ strength: 0 }));
    edit('Emission Strength', '1');
    await waitFor(() => expect(node()?.compositing?.emission).toEqual({}));
    fireEvent.click(toggle);
    await waitFor(() => expect(node()?.compositing).toEqual({ clip }));

    edit('Brightness', '0.5');
    const half = [0.5, 0, 0, 0, 0, 0, 0.5, 0, 0, 0, 0, 0, 0.5, 0, 0, 0, 0, 0, 1, 0];
    await waitFor(() => expect(node()?.compositing).toEqual({ clip, colorMatrix: half }));
    // Adjustments stay relative to the matrix they started from.
    edit('Brightness', '1');
    await waitFor(() => expect(node()?.compositing).toEqual({ clip }));
    edit('Brightness', '0.5');
    await waitFor(() => expect(node()?.compositing?.colorMatrix).toEqual(half));
    edit('R ← +', '0.25');
    await waitFor(() => expect(node()?.compositing?.colorMatrix?.[4]).toBe(0.25));
    expect(screen.getByLabelText('Brightness')).toHaveValue('1');

    fireEvent.click(screen.getByRole('button', { name: '2D Layering' }));
    fireEvent.click(screen.getByRole('switch', { name: 'Flatten' }));
    await waitFor(() => expect(node()?.flatten).toBeUndefined());
    expect(node()?.compositing).toEqual({ clip });
    expect(screen.queryByLabelText('Brightness')).toBeNull();
    expect(screen.getByLabelText('Blend Mode')).toBeDisabled();
  });

  it('live-scrubs Compositing adjustments and restores input boxes on Reset + Undo/Redo', async () => {
    const flushRaf = stubRaf();
    const project = createBaseProject('canvas-2d');
    const { id } = project.stages.hall!.data.nodes[2]!;
    project.stages.hall!.data.nodes[2] = { id, visualColor: '#ffffff', compositing: {} };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: id }));
    const node = () => useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2];

    const brightnessInput = screen.getByLabelText('Brightness');
    const brightnessHandle = brightnessInput.parentElement?.querySelector(
      '[data-scrub-handle="label"]',
    ) as HTMLElement;
    const hueInput = screen.getByLabelText('Hue');
    const hueHandle = hueInput.parentElement?.querySelector(
      '[data-scrub-handle="label"]',
    ) as HTMLElement;
    expect(brightnessHandle).toBeTruthy();
    expect(hueHandle).toBeTruthy();

    // Drag Brightness by +200px (step 0.01, 4px/step -> +0.5 -> 1.5), then Escape cancels without commit.
    const historyBefore = useCommandStore.getState().history.entries.length;
    host.transientPatch.mockClear();
    host.transientClear.mockClear();
    fireEvent.pointerDown(brightnessHandle, { button: 0, pointerId: 40, clientX: 100 });
    fireEvent.pointerMove(brightnessHandle, { pointerId: 40, clientX: 300 });
    act(() => flushRaf());
    const expectedBright = bakeColorAdjustments(identityColorMatrix, {
      ...neutralColorAdjustments,
      brightness: 1.5,
    });
    expect(host.transientPatch).toHaveBeenCalledWith(
      expect.objectContaining({
        nodePath: [id],
        ops: [{ op: 'replace', path: '/compositing', value: { colorMatrix: expectedBright } }],
      }),
    );
    expect(useCommandStore.getState().history.entries.length).toBe(historyBefore);
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(host.transientClear).toHaveBeenCalled();
    expect(brightnessInput).toHaveValue('1');

    // Drag Brightness to 1.5 and release -> commits once; then drag Hue to 30 and release.
    host.transientPatch.mockClear();
    fireEvent.pointerDown(brightnessHandle, { button: 0, pointerId: 41, clientX: 100 });
    fireEvent.pointerMove(brightnessHandle, { pointerId: 41, clientX: 300 });
    act(() => flushRaf());
    fireEvent.pointerUp(brightnessHandle, { pointerId: 41, clientX: 300 });
    await waitFor(() => expect(node()?.compositing?.colorMatrix).toEqual(expectedBright));
    expect(brightnessInput).toHaveValue('1.5');

    host.transientPatch.mockClear();
    fireEvent.pointerDown(hueHandle, { button: 0, pointerId: 42, clientX: 100 });
    fireEvent.pointerMove(hueHandle, { pointerId: 42, clientX: 220 });
    act(() => flushRaf());
    const expectedBrightHue = bakeColorAdjustments(identityColorMatrix, {
      ...neutralColorAdjustments,
      brightness: 1.5,
      hueDeg: 30,
    });
    expect(host.transientPatch).toHaveBeenCalledWith(
      expect.objectContaining({
        nodePath: [id],
        ops: [{ op: 'replace', path: '/compositing/colorMatrix', value: expectedBrightHue }],
      }),
    );
    fireEvent.pointerUp(hueHandle, { pointerId: 42, clientX: 220 });
    await waitFor(() => expect(node()?.compositing?.colorMatrix).toEqual(expectedBrightHue));
    expect(hueInput).toHaveValue('30');

    // Click Reset -> reverts to neutral; Undo restores both matrix and input boxes; Redo returns to neutral.
    fireEvent.click(screen.getByRole('button', { name: 'Reset' }));
    await waitFor(() => expect(node()?.compositing).toEqual({}));
    expect(brightnessInput).toHaveValue('1');
    expect(hueInput).toHaveValue('0');

    await act(async () => {
      await projectEdits.undo();
    });
    await waitFor(() => expect(node()?.compositing?.colorMatrix).toEqual(expectedBrightHue));
    expect(brightnessInput).toHaveValue('1.5');
    expect(hueInput).toHaveValue('30');

    await act(async () => {
      await projectEdits.redo();
    });
    await waitFor(() => expect(node()?.compositing).toEqual({}));
    expect(brightnessInput).toHaveValue('1');
    expect(hueInput).toHaveValue('0');

    // With a Visual Mask image applied, scrubbing both Color Matrix and Mask parameters patches
    // leaf paths so the compiled mask.image reference is never overwritten with an authored $ref.
    fireEvent.change(screen.getByLabelText('Mask Image'), { target: { value: 'poster' } });
    await waitFor(() =>
      expect(node()?.compositing?.mask?.image).toEqual({
        $ref: { collection: 'assets', id: 'poster' },
      }),
    );

    host.transientPatch.mockClear();
    fireEvent.pointerDown(brightnessHandle, { button: 0, pointerId: 43, clientX: 100 });
    fireEvent.pointerMove(brightnessHandle, { pointerId: 43, clientX: 300 });
    await act(async () => {
      flushRaf();
    });
    expect(host.transientPatch).toHaveBeenCalledWith(
      expect.objectContaining({
        nodePath: [id],
        ops: [{ op: 'replace', path: '/compositing/colorMatrix', value: expectedBright }],
      }),
    );
    fireEvent.keyDown(window, { key: 'Escape' });

    const maskRotationInput = screen.getByLabelText('Mask Rotation');
    const maskRotationHandle = maskRotationInput.parentElement?.querySelector(
      '[data-scrub-handle="label"]',
    ) as HTMLElement;
    expect(maskRotationHandle).toBeTruthy();
    host.transientPatch.mockClear();
    fireEvent.pointerDown(maskRotationHandle, { button: 0, pointerId: 44, clientX: 100 });
    fireEvent.pointerMove(maskRotationHandle, { pointerId: 44, clientX: 160 });
    await act(async () => {
      flushRaf();
    });
    expect(host.transientPatch).toHaveBeenCalledWith(
      expect.objectContaining({
        nodePath: [id],
        ops: [{ op: 'replace', path: '/compositing/mask/rotation', value: 15 }],
      }),
    );
    fireEvent.pointerUp(maskRotationHandle, { pointerId: 44, clientX: 160 });
    await waitFor(() => expect(node()?.compositing?.mask?.rotation).toBe(15));
  });

  it('blurs only a flattened group and drops the radius with it', async () => {
    const project = createBaseProject('canvas-2d');
    const { id } = project.stages.hall!.data.nodes[2]!;
    project.stages.hall!.data.nodes[2] = {
      id,
      visualColor: '#ffffff',
      flatten: true,
      compositing: { blendMode: 'add' },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: id }));
    const node = () => useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2];
    const edit = (value: string) => {
      const field = screen.getByLabelText('Blur Radius');
      fireEvent.focus(field);
      fireEvent.change(field, { target: { value } });
      fireEvent.blur(field);
    };
    edit('12');
    await waitFor(() => expect(node()?.compositing).toEqual({ blendMode: 'add', blurRadius: 12 }));
    edit('0');
    await waitFor(() => expect(node()?.compositing).toEqual({ blendMode: 'add' }));
    edit('64');
    await waitFor(() => expect(node()?.compositing?.blurRadius).toBe(64));

    fireEvent.click(screen.getByRole('button', { name: '2D Layering' }));
    fireEvent.click(screen.getByRole('switch', { name: 'Flatten' }));
    await waitFor(() => expect(node()?.flatten).toBeUndefined());
    expect(node()?.compositing).toEqual({ blendMode: 'add' });
    expect(screen.queryByLabelText('Blur Radius')).toBeNull();
  });

  it('keeps gray neutral under saturation and hue and applies tint last', () => {
    const apply = (matrix: number[], [r, g, b]: [number, number, number]) =>
      [0, 5, 10, 15].map(
        (row) =>
          matrix[row]! * r +
          matrix[row + 1]! * g +
          matrix[row + 2]! * b +
          matrix[row + 3]! +
          matrix[row + 4]!,
      );
    const bake = (patch: object) =>
      bakeColorAdjustments(identityColorMatrix, { ...neutralColorAdjustments, ...patch });
    const near = (actual: number[], expected: number[]) =>
      actual.forEach((value, index) => expect(value).toBeCloseTo(expected[index]!, 4));
    expect(bake({})).toEqual(identityColorMatrix);
    near(apply(bake({ saturation: 0, hueDeg: 70 }), [0.4, 0.4, 0.4]), [0.4, 0.4, 0.4, 1]);
    near(apply(bake({ hueDeg: 120 }), [1, 0, 0]), [0, 1, 0, 1]);
    near(apply(bake({ contrast: 2 }), [0.25, 0.5, 1]), [0, 0.5, 1.5, 1]);
    near(apply(bake({ saturation: 0 }), [1, 0, 0]), [0.2126, 0.2126, 0.2126, 1]);
    near(apply(bake({ brightness: 0.5, tint: '#ff0000' }), [1, 1, 1]), [0.5, 0, 0, 1]);
  });

  it('previews a color drag live and saves it as one undo step on release', async () => {
    const flushRaf = stubRaf();
    admitNativeRendererCommandFixture(createBaseProject('world-3d'));
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'spot-key' }));
    const color = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[4]?.light as
        | { color?: string }
        | undefined;
    const steps = () => useCommandStore.getState().history.entries.length;
    const before = color()?.color;
    const stepsBefore = steps();

    fireEvent.click(screen.getByRole('button', { name: /choose color/i }));
    const area = await screen.findByLabelText(/^Color area/);
    area.setPointerCapture = vi.fn();
    area.hasPointerCapture = () => false;
    area.getBoundingClientRect = () => new DOMRect(0, 0, 100, 100);
    const drag = async (points: readonly [number, number][]) => {
      const [first, ...rest] = points;
      fireEvent.pointerDown(area, {
        button: 0,
        buttons: 1,
        clientX: first![0],
        clientY: first![1],
      });
      for (const [clientX, clientY] of rest)
        fireEvent.pointerMove(area, { buttons: 1, clientX, clientY });
      await act(async () => flushRaf());
    };

    host.transientPatch.mockClear();
    host.transientClear.mockClear();
    await drag([
      [20, 20],
      [50, 40],
      [80, 60],
    ]);
    const op = host.transientPatch.mock.lastCall?.[0].ops[0];
    expect(op).toMatchObject({ path: '/light/color', value: expect.stringMatching(/^#/) });
    expect(steps()).toBe(stepsBefore);
    expect(color()?.color).toBe(before);

    // Escape restores the saved color.
    fireEvent.keyDown(area, { key: 'Escape' });
    expect(host.transientClear).toHaveBeenCalled();
    fireEvent.pointerUp(area);
    expect(steps()).toBe(stepsBefore);

    await drag([
      [30, 30],
      [60, 30],
      [90, 30],
    ]);
    const last = (host.transientPatch.mock.lastCall![0].ops[0] as { value: string }).value;
    fireEvent.pointerUp(area);
    await waitFor(() => expect(color()?.color).toBe(last));
    expect(steps()).toBe(stepsBefore + 1);
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(color()?.color).toBe(before);
    flushRaf();
  });

  it('edits World 3D Camera projection/FOV and Light ColorField, live-scrubs intensity/cones, and toggles nested Shadows', async () => {
    const flushRaf = stubRaf();
    admitNativeRendererCommandFixture(createBaseProject('world-3d'));
    render(<StageEditor tab={tab} />);

    // Select alt orthographic camera and switch to perspective
    fireEvent.click(screen.getByRole('button', { name: 'cam-alt' }));
    const vertSizeInput = screen.getByLabelText('Vertical Size');
    fireEvent.focus(vertSizeInput);
    fireEvent.change(vertSizeInput, { target: { value: '8' } });
    fireEvent.blur(vertSizeInput);
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[1]?.camera,
      ).toMatchObject({ projection: 'orthographic-3d', verticalSize: 8 }),
    );

    fireEvent.change(screen.getByLabelText('Projection'), {
      target: { value: 'perspective-3d' },
    });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[1]?.camera?.projection,
      ).toBe('perspective-3d'),
    );

    // Select spot light: verify ColorField trigger, live-scrub intensity, cone editing, and nested Shadows toggle
    fireEvent.click(screen.getByRole('button', { name: 'spot-key' }));
    expect(screen.getByRole('button', { name: /choose color/i })).toBeInTheDocument();

    const intensityInput = screen.getByLabelText('Intensity');
    const intensityHandle = intensityInput.parentElement?.querySelector(
      '[data-scrub-handle="label"]',
    ) as HTMLElement;
    expect(intensityHandle).toBeTruthy();
    const historyBeforeLight = useCommandStore.getState().history.entries.length;
    host.transientPatch.mockClear();
    fireEvent.pointerDown(intensityHandle, { button: 0, pointerId: 30, clientX: 100 });
    fireEvent.pointerMove(intensityHandle, { pointerId: 30, clientX: 140 });
    act(() => flushRaf());
    expect(host.transientPatch).toHaveBeenCalledWith(
      expect.objectContaining({
        nodePath: ['spot-key'],
        ops: [{ op: 'replace', path: '/light/intensity', value: 2.5 }],
      }),
    );
    expect(useCommandStore.getState().history.entries.length).toBe(historyBeforeLight);
    fireEvent.pointerUp(intensityHandle, { pointerId: 30, clientX: 140 });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[4]?.light?.intensity,
      ).toBe(2.5),
    );
    expect(useCommandStore.getState().history.entries.length).toBe(historyBeforeLight + 1);

    const innerConeInput = screen.getByLabelText('Inner cone angle (°)');
    fireEvent.focus(innerConeInput);
    fireEvent.change(innerConeInput, { target: { value: '25' } });
    fireEvent.blur(innerConeInput);
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[4]?.light,
      ).toMatchObject({ innerConeAngleDeg: 25 }),
    );

    // Expand nested Shadows block and enable castShadows
    const shadowsToggle = screen.getByRole('button', { name: /Shadows/i });
    expect(shadowsToggle).toHaveAttribute('aria-expanded', 'false');
    fireEvent.click(shadowsToggle);
    expect(shadowsToggle).toHaveAttribute('aria-expanded', 'true');

    fireEvent.click(screen.getByRole('switch', { name: 'Cast shadows' }));
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[4]?.light,
      ).toMatchObject({ castShadows: true }),
    );

    // Switch to hemisphere light -> skyColor and groundColor ColorFields appear
    fireEvent.change(screen.getByLabelText('Light kind'), { target: { value: 'hemisphere' } });
    await waitFor(() => {
      expect(screen.getByRole('button', { name: /choose sky color/i })).toBeInTheDocument();
      expect(screen.getByRole('button', { name: /choose ground color/i })).toBeInTheDocument();
    });
    flushRaf();
  });

  it('edits Canvas tone mapping, Stage Outputs, and Canvas Layout through history', async () => {
    const project = createBaseProject('canvas-2d');
    project.stages.hall!.data.toneMapping = 'none';
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);

    const read = () => useProjectStore.getState().admittedProject!.stages.hall!.data;
    const curve = screen.getByLabelText<HTMLSelectElement>('Tone mapping');
    expect(Array.from(curve.options, (option) => option.value)).toEqual(['none']);
    expect(curve).toHaveValue('none');
    const reset = screen.getByRole('button', { name: 'Reset tone mapping' });
    fireEvent.click(reset);
    await waitFor(() => expect(read().toneMapping).toBeUndefined());
    expect(curve).toHaveValue('none');
    expect(reset).toBeDisabled();
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read().toneMapping).toBe('none');

    // Stage Root is selected initially -> Stage Outputs panel is visible
    expect(screen.getByText('Stage Outputs')).toBeInTheDocument();
    expect(screen.getByLabelText('Output 1 camera')).toHaveValue('cam-main');

    // Switch Output 1 camera to cam-close
    fireEvent.change(screen.getByLabelText('Output 1 camera'), {
      target: { value: 'cam-close' },
    });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.outputs?.[0]?.camera.terminal,
      ).toEqual(['cam-close']),
    );

    // Add a second output (defaults to surface target since viewport exists)
    fireEvent.click(screen.getByRole('button', { name: 'Add Output' }));
    await waitFor(() =>
      expect(useProjectStore.getState().admittedProject?.stages.hall?.data.outputs).toHaveLength(2),
    );
    expect(
      useProjectStore.getState().admittedProject?.stages.hall?.data.outputs?.[1]?.target,
    ).toEqual({ kind: 'surface', surface: 'surface' });

    // Remove the added output
    fireEvent.click(screen.getByRole('button', { name: 'Remove output 2' }));
    await waitFor(() =>
      expect(useProjectStore.getState().admittedProject?.stages.hall?.data.outputs).toHaveLength(1),
    );

    // Undo restores the removed output cleanly
    await act(async () => {
      await projectEdits.undo();
    });
    expect(useProjectStore.getState().admittedProject?.stages.hall?.data.outputs).toHaveLength(2);

    // Select Canvas Layout node and edit mode, order, and condition
    fireEvent.click(screen.getByRole('button', { name: 'overlay-ui' }));
    fireEvent.change(screen.getByLabelText('Mode'), { target: { value: 'screen' } });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[3]?.canvasLayout?.mode,
      ).toBe('screen'),
    );

    const orderInput = screen.getByLabelText('Order');
    fireEvent.focus(orderInput);
    fireEvent.change(orderInput, { target: { value: '5' } });
    fireEvent.blur(orderInput);
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[3]?.canvasLayout?.order,
      ).toBe(5),
    );

    fireEvent.click(screen.getByRole('button', { name: 'Add Condition' }));
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[3]?.canvasLayout
          ?.condition,
      ).toEqual({ kind: 'always' }),
    );
  });
});
