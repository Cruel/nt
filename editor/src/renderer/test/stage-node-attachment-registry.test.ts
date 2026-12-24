import { describe, expect, it } from 'vite-plus/test';
import {
  attachmentAutoPairRequirements,
  attachmentViolations,
  availableStageNodeAttachments,
  billboardViolation,
  gridMeshEligible,
  gridMeshFits,
  gridMeshViolation,
  withoutOrphanedGridMesh,
  inferStageNodeEditorContext,
  stageBlendModes,
} from '../../shared/project-schema/stage-node-attachments';
import {
  compositionDataSchema,
  stageDataSchema,
} from '../../shared/project-schema/authoring-spatial';

describe('Stage Node attachment registry', () => {
  it('excludes every pair of primary drawables across both registry and Zod schemas', () => {
    const fields = ['visual', 'mesh', 'model', 'text'] as const;
    for (const [i, a] of fields.entries()) {
      for (const b of fields.slice(i + 1)) {
        expect(attachmentViolations('world-3d', { [a]: {}, [b]: {} })).toEqual([a, b]);
      }
    }

    const rejected = stageDataSchema.safeParse({
      kind: 'stage',
      space: 'world-3d',
      nodes: [
        {
          id: 'conflict',
          visualColor: '#ffffff',
          mesh: { primitive: 'plane', size: [1, 1, 1] },
        },
      ],
    });
    expect(rejected.success).toBe(false);
  });

  it('preserves the intentional overlay and plane pairings', () => {
    expect(attachmentViolations('canvas-2d', { visualColor: '#fff', canvasLayout: {} })).toEqual(
      [],
    );
    expect(
      attachmentViolations('world-3d', { mesh: { primitive: 'plane' }, layoutSurface: {} }),
    ).toEqual([]);
    expect(
      attachmentViolations('world-3d', { mesh: { primitive: 'box' }, layoutSurface: {} }),
    ).toContain('layoutSurface');
    expect(
      attachmentViolations('world-3d', {
        mesh: { primitive: 'plane', materialApplication: {} },
        layoutSurface: {},
      }),
    ).toContain('layoutSurface');

    const canvasOverlay = stageDataSchema.safeParse({
      kind: 'stage',
      space: 'canvas-2d',
      nodes: [
        {
          id: 'overlay',
          bounds: { x: 0, y: 0, width: 100, height: 100 },
          visualColor: '#ffffff',
          canvasLayout: {
            layout: { $ref: { collection: 'layouts', id: 'hud' } },
            mode: 'bounds',
          },
        },
      ],
    });
    expect(canvasOverlay.success).toBe(true);
  });

  it('enforces composition mount exclusivity across spaces and schemas', () => {
    const forbidden = [
      'visual',
      'mesh',
      'model',
      'text',
      'camera',
      'light',
      'layoutSurface',
      'canvasLayout',
    ] as const;
    for (const attachment of forbidden) {
      expect(attachmentViolations(undefined, { composition: {}, [attachment]: {} })).toContain(
        'composition',
      );
    }
    expect(
      attachmentViolations(undefined, {
        composition: {},
        controller: {},
        motion: {},
        reactiveDrivers: [{}],
        inputRegions: [{ shape: 'bounds' }],
        dropSurface: {},
      }),
    ).toEqual([]);

    const badComp = compositionDataSchema.safeParse({
      kind: 'composition',
      nodes: [
        {
          id: 'mount',
          composition: { $ref: { collection: 'compositions', id: 'card' } },
          text: {
            content: { markup: 'plain', source: { kind: 'inline', text: 'Hi' } },
            bounds: { x: 0, y: 0, width: 100, height: 40 },
          },
        },
      ],
    });
    expect(badComp.success).toBe(false);
  });

  it('enforces billboard parity across canvas-2d and billboard-incompatible attachments', () => {
    expect(billboardViolation('canvas-2d', { transform: { billboard: 'full' } })).toBe(true);
    expect(billboardViolation('world-3d', { transform: { billboard: 'full' } })).toBe(false);
    expect(billboardViolation('canvas-2d', { transform: { billboard: 'none' } })).toBe(false);

    const canvasBillboard = stageDataSchema.safeParse({
      kind: 'stage',
      space: 'canvas-2d',
      nodes: [{ id: 'bill', transform: { billboard: 'full' } }],
    });
    expect(canvasBillboard.success).toBe(false);

    expect(
      attachmentViolations('world-3d', {
        transform: { billboard: 'y-axis' },
        camera: {},
      }),
    ).toContain('camera');
    expect(
      attachmentViolations('world-3d', {
        transform: { billboard: 'full' },
        dropSurface: {},
      }),
    ).toContain('dropSurface');
    const worldBillboardAvailable = availableStageNodeAttachments('world-3d', {
      transform: { billboard: 'full' },
    });
    expect([...worldBillboardAvailable.common, ...worldBillboardAvailable.advanced]).not.toContain(
      'camera',
    );
    expect([...worldBillboardAvailable.common, ...worldBillboardAvailable.advanced]).not.toContain(
      'dropSurface',
    );
  });

  it('limits a Layout Surface to one rectangular Input Region and supports auto-pair on raw nodes', () => {
    const rawWorld = availableStageNodeAttachments('world-3d', {});
    expect(rawWorld.advanced).toContain('layoutSurface');
    expect(attachmentAutoPairRequirements('layoutSurface', {})).toEqual(['mesh']);
    expect(
      attachmentAutoPairRequirements('layoutSurface', { mesh: { primitive: 'plane' } }),
    ).toEqual([]);

    // Cannot auto-pair layoutSurface onto a node with a conflicting drawable or composition.
    const onModel = availableStageNodeAttachments('world-3d', { model: {} });
    expect([...onModel.common, ...onModel.advanced]).not.toContain('layoutSurface');

    const panel = {
      mesh: { primitive: 'plane' },
      layoutSurface: {},
      inputRegions: [{ shape: 'rect' }],
    };
    expect(attachmentViolations('world-3d', panel)).toEqual([]);
    const { common, advanced } = availableStageNodeAttachments('world-3d', panel);
    expect([...common, ...advanced]).not.toContain('inputRegions');
    expect(
      attachmentViolations('world-3d', {
        ...panel,
        inputRegions: [...panel.inputRegions, ...panel.inputRegions],
      }),
    ).toContain('layoutSurface');
  });

  it('targets Compositing at drawables and flattened groups only', () => {
    const offered = (space: string, node: object) => {
      const { common, advanced } = availableStageNodeAttachments(space, node);
      return [...common, ...advanced].includes('compositing');
    };
    expect(offered('canvas-2d', { visualColor: '#fff' })).toBe(true);
    expect(offered('world-3d', { mesh: { primitive: 'box' } })).toBe(true);
    expect(offered('canvas-2d', { flatten: true })).toBe(true);
    expect(offered('canvas-2d', { flatten: true, text: {} })).toBe(true);
    expect(offered('canvas-2d', {})).toBe(false);
    expect(offered('canvas-2d', { text: {} })).toBe(false);
    expect(offered('world-3d', { model: {} })).toBe(false);
    expect(offered('world-3d', { mesh: { primitive: 'plane' }, layoutSurface: {} })).toBe(false);

    const parse = (node: object, space = 'world-3d') =>
      stageDataSchema.safeParse({ kind: 'stage', space, nodes: [{ id: 'node', ...node }] }).success;
    for (const blendMode of stageBlendModes) {
      const compositing = { blendMode };
      expect(parse({ visualColor: '#ffffff', compositing }, 'canvas-2d')).toBe(true);
      expect(parse({ mesh: { primitive: 'box', transparent: true }, compositing })).toBe(true);
      expect(parse({ mesh: { primitive: 'box' }, compositing })).toBe(blendMode === 'normal');
      expect(parse({ compositing })).toBe(false);
    }
    expect(parse({ visualColor: '#ffffff', compositing: {} })).toBe(true);
    expect(parse({ visualColor: '#ffffff', compositing: { blendMode: 'overlay' } })).toBe(false);
  });

  it('groups valid + Add Attachment options contextually into Common and Advanced', () => {
    expect(inferStageNodeEditorContext({})).toBe('empty');
    expect(inferStageNodeEditorContext({ model: {} })).toBe('drawable');
    expect(inferStageNodeEditorContext({ camera: {} })).toBe('cameraLight');
    expect(inferStageNodeEditorContext({ composition: {} })).toBe('composition');

    // On a Model node: behaviors are Common, Camera/Light are Advanced, conflicting drawables omitted.
    const onModel = availableStageNodeAttachments('world-3d', { model: {} });
    expect(onModel.common).toEqual([
      'inputRegions',
      'dropSurface',
      'controller',
      'reactiveDrivers',
      'motion',
    ]);
    expect(onModel.advanced).toEqual(['camera', 'light']);

    // On a Camera node: Controller/ReactiveDrivers/Motion are Common, drawables & Light are Advanced.
    const onCamera = availableStageNodeAttachments('world-3d', { camera: {} });
    expect(onCamera.common).toEqual(['controller', 'reactiveDrivers', 'motion']);
    expect(onCamera.advanced).toContain('light');
    expect(onCamera.advanced).toContain('mesh');
    expect(onCamera.advanced).not.toContain('camera');

    // On a Canvas2D Visual node: behaviors are Common, CanvasLayout/Camera/Flatten are Advanced, 3D items omitted.
    const onVisual2d = availableStageNodeAttachments('canvas-2d', { visualColor: '#fff' });
    expect(onVisual2d.common).toEqual([
      'inputRegions',
      'dropSurface',
      'controller',
      'reactiveDrivers',
      'motion',
      'compositing',
    ]);
    expect(onVisual2d.advanced).toEqual(['camera', 'canvasLayout', 'flatten']);
    expect([...onVisual2d.common, ...onVisual2d.advanced]).not.toContain('mesh');
    expect([...onVisual2d.common, ...onVisual2d.advanced]).not.toContain('text');

    // On a Composition mount: Controller/ReactiveDrivers/Motion are Common, InputRegions/DropSurface are Advanced.
    const onComposition = availableStageNodeAttachments('world-3d', { composition: {} });
    expect(onComposition.common).toEqual(['controller', 'reactiveDrivers', 'motion']);
    expect(onComposition.advanced).toEqual(['inputRegions', 'dropSurface']);
  });

  it('admits one grid mesh on each registered host and rejects every other drawable', () => {
    const plane = { mesh: { primitive: 'plane' } };
    expect(gridMeshEligible('canvas-2d', { visualColor: '#fff' })).toBe(true);
    expect(gridMeshEligible('canvas-2d', { flatten: true })).toBe(true);
    expect(gridMeshEligible('world-3d', plane)).toBe(true);
    expect(gridMeshEligible('world-3d', { ...plane, layoutSurface: {} })).toBe(true);
    expect(gridMeshEligible('world-3d', { visual: {} })).toBe(false);
    expect(gridMeshEligible('world-3d', { mesh: { primitive: 'box' } })).toBe(false);
    for (const node of [{}, { flatten: false }, { text: {} }, { canvasLayout: {} }])
      expect(gridMeshEligible('canvas-2d', node)).toBe(false);
    // A Composition has no space until it is mounted.
    expect(gridMeshEligible(undefined, { visual: {} })).toBe(true);
    expect(gridMeshEligible(undefined, plane)).toBe(true);
    expect(gridMeshEligible(undefined, { model: {} })).toBe(false);
  });

  it('keeps every grid vertex below the primitive-restart index', () => {
    for (const [columns, rows] of [
      [1, 1],
      [254, 254],
      [255, 254],
      [254, 255],
    ])
      expect(gridMeshFits({ columns: columns!, rows: rows! })).toBe(true);
    for (const [columns, rows] of [
      [0, 1],
      [1, 0],
      [256, 1],
      [1, 256],
      [255, 255],
      [1.5, 1],
    ])
      expect(gridMeshFits({ columns: columns!, rows: rows! })).toBe(false);
    const oversized = { columns: 255, rows: 255 };
    expect(gridMeshViolation('canvas-2d', { visual: {}, gridMesh: oversized })).not.toBeNull();
    expect(gridMeshViolation('canvas-2d', { flatten: true, gridMesh: oversized })).not.toBeNull();
    expect(
      gridMeshViolation('world-3d', { mesh: { primitive: 'plane' }, gridMesh: oversized }),
    ).not.toBeNull();
  });

  it('drops a grid mesh only when an edit removes its last host', () => {
    const gridMesh = { columns: 2, rows: 2 };
    const visual = { visual: {}, gridMesh };
    expect(withoutOrphanedGridMesh('canvas-2d', visual)).toBe(visual);
    expect(
      withoutOrphanedGridMesh('canvas-2d', { flatten: undefined, gridMesh }),
    ).not.toHaveProperty('gridMesh');
  });
});
