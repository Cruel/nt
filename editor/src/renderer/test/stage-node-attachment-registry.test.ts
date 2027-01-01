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
  identityColorMatrix,
  maximumLocalEdge,
  resolveStageParameter,
  resolveStageParameterPath,
  stageBlendModes,
  stageParameterAccepts,
  stageNodeParameterPaths,
  stageParameterPaths,
  stageParameters,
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
        motion: [{}, {}],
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
    // A Canvas container can always clip its children.
    expect(offered('canvas-2d', {})).toBe(true);
    expect(offered('canvas-2d', { text: {} })).toBe(true);
    expect(offered('world-3d', {})).toBe(false);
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

  it('admits blur from 0 to 64 on flattened Canvas groups only', () => {
    const parse = (node: object, space = 'canvas-2d') =>
      stageDataSchema.safeParse({ kind: 'stage', space, nodes: [{ id: 'node', ...node }] }).success;
    const blur = (blurRadius: number) => ({ compositing: { blurRadius } });
    expect(parse({ flatten: true, ...blur(64) })).toBe(true);
    expect(parse({ flatten: true, ...blur(64.5) })).toBe(false);
    expect(parse({ flatten: true, ...blur(-1) })).toBe(false);
    expect(parse({ visualColor: '#ffffff', ...blur(0) })).toBe(true);
    expect(parse({ visualColor: '#ffffff', ...blur(1) })).toBe(false);
    expect(parse({ visualColor: '#ffffff', ...blur(1) }, 'world-3d')).toBe(false);
    const clip = { x: 0, y: 0, width: 10, height: 10 };
    expect(parse({ compositing: { clip, blurRadius: 0 } })).toBe(true);
    expect(parse({ compositing: { clip, blurRadius: 1 } })).toBe(false);
  });

  it('admits emission on artwork and flattened groups with opaque tint and numeric masks', () => {
    const parse = (node: object, emission: object, space = 'canvas-2d') =>
      stageDataSchema.safeParse({
        kind: 'stage',
        space,
        nodes: [{ id: 'node', ...node, compositing: { emission } }],
      }).success;
    const image = { $ref: { collection: 'assets', id: 'mask' } };
    const visual = { visualColor: '#fff' };
    expect(parse(visual, {})).toBe(true);
    expect(parse({ flatten: true }, { strength: 0, mask: { image } })).toBe(true);
    expect(parse({ mesh: { primitive: 'box' } }, { strength: 64 }, 'world-3d')).toBe(true);
    expect(
      parse(
        {
          mesh: {
            primitive: 'box',
            materialApplication: { material: { $ref: { collection: 'materials', id: 'lit' } } },
          },
        },
        {},
        'world-3d',
      ),
    ).toBe(false);
    for (const channel of ['r', 'g', 'b', 'a'])
      expect(parse(visual, { tint: '#ffa040', mask: { image, channel } }, 'world-3d')).toBe(true);
    for (const invalid of [
      { strength: -1 },
      { strength: 65 },
      { tint: '#ff000080' },
      { mask: {} },
      { mask: { image, channel: 'rgb' } },
    ])
      expect(parse(visual, invalid)).toBe(false);
  });

  it('admits Visual Masks on transparent drawables and bounded local-space groups', () => {
    const parse = (node: object, space = 'canvas-2d') =>
      stageDataSchema.safeParse({ kind: 'stage', space, nodes: [{ id: 'node', ...node }] }).success;
    const mask = { image: { $ref: { collection: 'assets', id: 'mask' } } };
    const local = { mask: { ...mask, coordinates: 'local' } };
    const bounds = { x: 0, y: 0, width: 10, height: 10 };
    expect(parse({ visualColor: '#ffffff', compositing: { mask } })).toBe(true);
    expect(parse({ visualColor: '#ffffff', compositing: { mask } }, 'world-3d')).toBe(true);
    expect(parse({ compositing: { mask } })).toBe(false);
    expect(parse({ compositing: { mask, clip: bounds } })).toBe(false);
    expect(parse({ mesh: { primitive: 'plane' }, compositing: { mask } }, 'world-3d')).toBe(false);
    expect(
      parse({ mesh: { primitive: 'plane', transparent: true }, compositing: { mask } }, 'world-3d'),
    ).toBe(true);
    expect(parse({ flatten: true, compositing: { mask } })).toBe(true);
    expect(parse({ flatten: true, compositing: local })).toBe(false);
    expect(parse({ flatten: true, flattenBounds: bounds, compositing: local })).toBe(true);
    for (const invalid of [
      { channel: 'x' },
      { scale: [0, 1] },
      { cutoff: 2 },
      { feather: -1 },
      { rows: [] },
    ])
      expect(
        parse({ visualColor: '#ffffff', compositing: { mask: { ...mask, ...invalid } } }),
      ).toBe(false);
  });

  it('admits clip-only Compositing on Canvas containers and bounds local rectangles', () => {
    const parse = (node: object, space = 'canvas-2d') =>
      stageDataSchema.safeParse({ kind: 'stage', space, nodes: [{ id: 'node', ...node }] }).success;
    const clip = { x: 0, y: 0, width: 100, height: 50 };
    const identity = [...identityColorMatrix];
    const graded = identity.map((value, index) => (index === 4 ? 0.25 : value));
    expect(parse({ compositing: { clip } })).toBe(true);
    expect(parse({ compositing: { clip, blendMode: 'normal', colorMatrix: identity } })).toBe(true);
    expect(parse({ compositing: {} })).toBe(false);
    expect(parse({ compositing: { clip, blendMode: 'add' } })).toBe(false);
    expect(parse({ compositing: { clip, colorMatrix: graded } })).toBe(false);
    expect(parse({ flatten: true, compositing: { clip, colorMatrix: graded } })).toBe(true);
    expect(parse({ visualColor: '#ffffff', compositing: { clip } }, 'world-3d')).toBe(false);
    expect(
      parse({ visualColor: '#ffffff', compositing: { colorMatrix: graded } }, 'world-3d'),
    ).toBe(true);
    expect(parse({ visualColor: '#fff', compositing: { colorMatrix: graded.slice(1) } })).toBe(
      false,
    );

    const edge = maximumLocalEdge;
    const rectangles: [object, boolean][] = [
      [{ x: -edge, y: -edge, width: 2 * edge, height: 2 * edge }, true],
      [{ x: edge - 1, y: 0, width: 2, height: 1 }, false],
      [{ x: 0, y: -edge - 1, width: 2, height: 1 }, false],
      [{ x: 0, y: 0, width: 0, height: 1 }, false],
    ];
    for (const [rect, valid] of rectangles) {
      expect(parse({ compositing: { clip: rect } })).toBe(valid);
      expect(parse({ flatten: true, flattenBounds: rect })).toBe(valid);
    }
    expect(parse({ flattenBounds: clip })).toBe(false);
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
      'colliders',
      'dropSurface',
      'controller',
      'reactiveDrivers',
      'motion',
      'audioSource',
      'simulationSurface',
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
      'colliders',
      'dropSurface',
      'controller',
      'reactiveDrivers',
      'motion',
      'compositing',
      'audioSource',
      'simulationSurface',
      'deformation',
    ]);
    expect(onVisual2d.advanced).toEqual(['camera', 'canvasLayout', 'flatten']);
    expect([...onVisual2d.common, ...onVisual2d.advanced]).not.toContain('mesh');
    expect([...onVisual2d.common, ...onVisual2d.advanced]).not.toContain('text');

    // On a Composition mount: Controller/ReactiveDrivers/Motion are Common, InputRegions/DropSurface are Advanced.
    const onComposition = availableStageNodeAttachments('world-3d', { composition: {} });
    expect(onComposition.common).toEqual(['controller', 'reactiveDrivers', 'motion']);
    expect(onComposition.advanced).toEqual(['inputRegions', 'colliders', 'dropSurface']);
  });

  it('admits one Audio Source beside any attachment except a Composition mount', () => {
    const asset = { $ref: { collection: 'assets', id: 'hum' } };
    const parse = (audioSource: object, node: object = {}, space = 'canvas-2d') =>
      stageDataSchema.safeParse({
        kind: 'stage',
        space,
        nodes: [{ id: 'node', ...node, audioSource: { asset, playback: 'loop', ...audioSource } }],
      }).success;
    expect(parse({})).toBe(true);
    expect(parse({ purpose: 'sound-effect', pausePolicy: 'unscaled' })).toBe(true);
    expect(parse({}, { visualColor: '#fff' })).toBe(true);
    expect(parse({}, { mesh: { primitive: 'box' } }, 'world-3d')).toBe(true);
    expect(parse({ mode: 'pan' }, { camera: { projection: 'canvas-2d' } })).toBe(true);
    const composition = { $ref: { collection: 'compositions', id: 'card' } };
    expect(parse({}, { composition })).toBe(false);
    for (const rejected of [
      { playback: 'once' },
      { purpose: 'music' },
      { purpose: 'voice' },
      { gain: 1.1 },
      { pitch: 0.2 },
      { loopRange: {} },
      { mode: 'pan', attenuation: {} },
    ])
      expect(parse(rejected), JSON.stringify(rejected)).toBe(false);
  });

  it('admits deformation on gridded Canvas artwork and bounded groups', () => {
    const parse = (node: object, space = 'canvas-2d') =>
      stageDataSchema.safeParse({ kind: 'stage', space, nodes: [{ id: 'node', ...node }] }).success;
    const gridMesh = { columns: 4, rows: 4 };
    const flattenBounds = { x: 0, y: 0, width: 10, height: 10 };
    const visual = { visualColor: '#ffffff', gridMesh };
    const deformation = { kind: 'sway', amplitude: 4 };
    expect(parse({ ...visual, deformation })).toBe(true);
    expect(parse({ ...visual, deformation }, 'world-3d')).toBe(true);
    expect(parse({ visualColor: '#ffffff', deformation })).toBe(false);
    expect(parse({ flatten: true, gridMesh, deformation })).toBe(false);
    expect(parse({ flatten: true, flattenBounds, gridMesh, deformation })).toBe(true);
    const influence = { image: { $ref: { collection: 'assets', id: 'weights' } }, channel: 'g' };
    expect(parse({ ...visual, deformation: { ...deformation, influence } })).toBe(true);
    for (const invalid of [
      { kind: 'bend' },
      { direction: [0, 0] },
      { amplitude: -1 },
      { frequency: 61 },
      { anchor: [0, 2] },
      { clock: 'ambient' },
      { influence: { ...influence, channel: 'x' } },
    ])
      expect(parse({ ...visual, deformation: { ...deformation, ...invalid } })).toBe(false);

    const weighted = { kind: 'weightedTransform', influence: { image: influence.image } };
    const slot = { pivot: [0, 1], translation: [4, -4], scale: [-1, 2], rotation: 400 };
    expect(parse({ ...visual, deformation: { ...weighted, r: slot, g: {}, b: {}, a: slot } })).toBe(
      true,
    );
    for (const invalid of [
      { influence: undefined },
      { influence },
      { clock: 'unscaled' },
      { amplitude: 1 },
      { x: {} },
      { r: { pivot: [0, 17] } },
      { r: { scale: 1 } },
      { r: { rotation: '5' } },
      { r: { speed: 1 } },
    ])
      expect(parse({ ...visual, deformation: { ...weighted, ...invalid } })).toBe(false);

    const image = { image: influence.image };
    const accepted = [
      { kind: 'bend', axis: [0, 1], pivot: [0, -16], angle: -360, falloff: 2, tilt: 400 },
      { kind: 'bend', influence },
      { kind: 'wave', direction: [1, 1], amplitude: 4, wavelength: 50, speed: -9, phase: 700 },
      { kind: 'wave', tilt: 90, clock: 'unscaled', influence },
      { kind: 'expand', pivot: [0, 1], scale: [0, 2], strength: 0.5, influence },
      { kind: 'displacementMap', influence: image, amplitude: [-4, 4], depth: -1 },
      {
        kind: 'displacementMap',
        influence: image,
        channels: ['b', 'b', 'r'],
        alphaInfluence: true,
        uvOffset: [1, 0],
        uvScale: [2, 0.5],
        uvRotation: 45,
      },
      {
        kind: 'interactiveRipple',
        centerMode: 'pointer',
        center: [0.25, 0.75],
        radius: 50,
        amplitude: 8,
        wavelength: 40,
        speed: 12,
        phase: 90,
        clock: 'unscaled',
        influence,
      },
    ];
    for (const value of accepted) expect(parse({ ...visual, deformation: value })).toBe(true);
    const refused = [
      { kind: 'bend', axis: [0, 0] },
      { kind: 'bend', angle: 361 },
      { kind: 'bend', falloff: 0 },
      { kind: 'bend', clock: 'gameplay' },
      { kind: 'wave', wavelength: 0 },
      { kind: 'wave', amplitude: -1 },
      { kind: 'wave', frequency: 1 },
      { kind: 'expand', scale: [-1, 1] },
      { kind: 'expand', strength: 1.5 },
      { kind: 'displacementMap', amplitude: [1, 1] },
      { kind: 'displacementMap', influence },
      { kind: 'displacementMap', influence: image, channels: ['r', 'g'] },
      { kind: 'displacementMap', influence: image, channels: ['r', 'g', 'a'] },
      { kind: 'displacementMap', influence: image, uvScale: [0, 1] },
      { kind: 'interactiveRipple', centerMode: 'world' },
      { kind: 'interactiveRipple', radius: -1 },
      { kind: 'interactiveRipple', amplitude: -1 },
      { kind: 'interactiveRipple', wavelength: 0 },
    ];
    for (const value of refused) expect(parse({ ...visual, deformation: value })).toBe(false);
  });

  it('admits deformation on gridded World planes and Visuals', () => {
    const parse = (node: object) =>
      stageDataSchema.safeParse({
        kind: 'stage',
        space: 'world-3d',
        nodes: [{ id: 'node', ...node }],
      }).success;
    const gridMesh = { columns: 4, rows: 4 };
    const deformation = { kind: 'sway', amplitude: 0.1 };
    const plane = { mesh: { primitive: 'plane', size: [1, 1, 1] } };
    const box = { mesh: { primitive: 'box', size: [1, 1, 1] } };
    expect(parse({ ...plane, gridMesh, deformation })).toBe(true);
    expect(
      parse({ visualColor: '#fff', gridMesh, deformation, compositing: { emission: {} } }),
    ).toBe(true);
    expect(parse({ ...plane, deformation })).toBe(false);
    expect(parse({ ...box, gridMesh, deformation })).toBe(false);
    const layoutSurface = { layout: { $ref: { collection: 'layouts', id: 'panel' } } };
    expect(
      attachmentViolations('world-3d', { ...plane, gridMesh, deformation, layoutSurface }),
    ).toContain('deformation');
    const offered = (node: object) => {
      const { common, advanced } = availableStageNodeAttachments('world-3d', node);
      return [...common, ...advanced].includes('deformation');
    };
    expect(offered(plane)).toBe(true);
    expect(offered(box)).toBe(false);
    expect(offered({ ...plane, layoutSurface })).toBe(false);
  });

  it('resolves one address per numeric control and refuses the rest', () => {
    const sway = { attachment: 'deformation', behavior: 'sway' };
    const direction = resolveStageParameter({ ...sway, parameter: 'direction' }, 'authored');
    if (typeof direction === 'string') throw new Error(direction);
    expect(direction).toMatchObject({ type: 'vector2', unit: 'direction', default: [1, 0] });
    expect(stageParameterAccepts(direction, [0, 1])).toBe(true);
    expect(stageParameterAccepts(direction, [0, 0])).toBe(false);
    expect(stageParameterAccepts(direction, 1)).toBe(false);
    expect(resolveStageParameter({ ...sway, parameter: 'speed' }, 'authored')).toBe(
      'unknown-address',
    );
    expect(resolveStageParameter({ ...sway, influence: 'r', parameter: 'phase' }, 'authored')).toBe(
      'invalid-influence',
    );
    expect(resolveStageParameter({ ...sway, parameter: 'phase' }, 'reactive-driver')).toMatchObject(
      { type: 'number', unit: 'degrees' },
    );
    expect(
      resolveStageParameter({ ...sway, parameter: 'phase' }, 'stage-controller'),
    ).toMatchObject({ type: 'number', unit: 'degrees' });
    expect(
      resolveStageParameter({ ...sway, parameter: 'phase' }, 'disallowed-writer' as never),
    ).toBe('unsupported-writer');
    expect(
      stageParameters('compositing', undefined, 'authored').map(({ parameter }) => parameter),
    ).toEqual([
      'blurRadius',
      'mask.offset',
      'mask.scale',
      'mask.rotation',
      'mask.cutoff',
      'mask.feather',
      'emission.tint',
      'emission.strength',
    ]);
    const tint = resolveStageParameterPath('compositing.emission.tint', 'composition-input');
    if (typeof tint === 'string') throw new Error(tint);
    expect(tint).toMatchObject({ type: 'rgb', default: [1, 1, 1] });
    for (const [value, accepted] of [
      [[0.1, 0.2, 0.9], true],
      [[0, 0], false],
      [[0, 0, 0, 1], false],
      [[0, 0, 1.1], false],
      [[0, 0, NaN], false],
      [1, false],
    ] as const)
      expect(stageParameterAccepts(tint, value)).toBe(accepted);
    expect(
      stageParameters('deformation', 'sway', 'reactive-driver').map(({ parameter }) => parameter),
    ).toEqual(['direction', 'amplitude', 'frequency', 'tilt', 'phase', 'anchor']);
    expect(
      stageParameters('deformation', 'sway', 'stage-controller').map(({ parameter }) => parameter),
    ).toEqual(['direction', 'amplitude', 'frequency', 'tilt', 'phase', 'anchor']);
  });

  it('gives every run-time writer the same canonical paths', () => {
    const paths = stageParameterPaths('authored');
    expect(paths).toContain('compositing.blurRadius');
    expect(paths).toContain('deformation.sway.amplitude');
    for (const writer of [
      'composition-input',
      'motion-track',
      'scene',
      'lua',
      'reactive-driver',
      'stage-controller',
    ] as const) {
      // Reactive Drivers add numeric offsets, which a color does not take.
      expect(stageParameterPaths(writer)).toEqual(
        paths.filter(
          (path) => writer !== 'reactive-driver' || path !== 'compositing.emission.tint',
        ),
      );
    }
    for (const path of paths)
      expect(resolveStageParameterPath(path, 'lua')).toMatchObject({ writers: expect.anything() });
    for (const path of ['compositing.blendMode', 'compositing.colorMatrix', 'sway.phase', ''])
      expect(resolveStageParameterPath(path, 'lua')).toBe('unknown-address');

    const eligible = (node: Parameters<typeof stageNodeParameterPaths>[0]) =>
      stageNodeParameterPaths(node, 'motion-track');
    expect(eligible({ compositing: {} })).toEqual([]);
    expect(eligible({ flatten: true })).toEqual(['compositing.blurRadius']);
    expect(eligible({ compositing: { mask: {} } })).toHaveLength(5);
    // Motion Tracks are numeric, so the Boolean particleEmitter.emitting is absent.
    expect(eligible({ particleEmitter: {} })).toEqual([
      'particleEmitter.rateScale',
      'particleEmitter.speedScale',
    ]);
    expect(eligible({ simulationSurface: {} })).toEqual(['simulationSurface.timeScale']);
    expect(paths).not.toContain('particleEmitter.emitting');
    expect(eligible({ deformation: { kind: 'sway' } })).toContain('deformation.sway.tilt');
    for (const [kind, count] of [
      ['bend', 5],
      ['wave', 6],
      ['expand', 3],
      ['displacementMap', 5],
      ['interactiveRipple', 6],
    ] as const)
      expect(eligible({ deformation: { kind } })).toHaveLength(count);
    // Only the slots that a Node carries take values, each at its own four addresses.
    const slot = (name: string) =>
      ['pivot', 'translation', 'scale', 'rotation'].map(
        (parameter) => `deformation.weightedTransform.${name}.${parameter}`,
      );
    expect(eligible({ deformation: { kind: 'weightedTransform', r: {}, a: {} } }).sort()).toEqual(
      [...slot('r'), ...slot('a')].sort(),
    );
    for (const path of ['b', 'x', ''].map((name) => `deformation.weightedTransform.${name}`))
      expect(resolveStageParameterPath(`${path}.speed`, 'lua')).toBe('unknown-address');
    const scale = {
      attachment: 'deformation',
      behavior: 'weightedTransform',
      parameter: 'scale',
    };
    expect(resolveStageParameter({ ...scale, influence: 'a' }, 'scene')).toMatchObject({
      unit: 'ratio',
    });
    expect(resolveStageParameter({ ...scale, influence: 'x' }, 'scene')).toBe('invalid-influence');
    expect(resolveStageParameter(scale, 'scene')).toBe('invalid-influence');
  });

  it('admits one grid mesh on each registered host and rejects every other drawable', () => {
    const plane = { mesh: { primitive: 'plane' } };
    expect(gridMeshEligible('canvas-2d', { visualColor: '#fff' })).toBe(true);
    expect(gridMeshEligible('canvas-2d', { flatten: true })).toBe(true);
    expect(gridMeshEligible('world-3d', plane)).toBe(true);
    expect(gridMeshEligible('world-3d', { ...plane, layoutSurface: {} })).toBe(true);
    expect(gridMeshEligible('world-3d', { visual: {} })).toBe(true);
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
