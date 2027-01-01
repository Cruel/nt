import { describe, expect, it } from 'vite-plus/test';
import {
  compositionRecordSchema,
  roomRecordSchema,
  stageRecordSchema,
  motionTrackRecordSchema,
  materialRecordSchema,
} from '../../shared/project-schema/authoring-records';
import { defaultRoomData, validateRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
} from '../../shared/project-schema/authoring-interactables';
import {
  inlineStageDataSchema,
  normalizeInlineStage,
  roomInlineStageMountSchema,
  roomStageSlotId,
  stageDataSchema,
  compositionDataSchema,
  reactiveDriverSchema,
  defaultStageData,
  seedDefaultStageLights,
  spatialLightSchema,
  modelAttachmentSchema,
  type AmbientMotionEntryData,
  type StageNodeData,
} from '../../shared/project-schema/authoring-spatial';
import { removeAmbientEntry, removeAmbientMotion } from '../editors/stages/ambient-motion-editing';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import {
  defaultSceneStep,
  sceneStepDataSchema,
} from '../../shared/project-schema/authoring-scenes';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { compileNativeFixture, nativeIt, nativeMessageIds } from './native-compiler-fixture';
import { structuredMessageId } from '../../shared/authoring-structured-messages';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';

it('requires brush bounds only when a Node has no bounded artwork', () => {
  const simulationSurface = {
    material: { material: { $ref: { collection: 'materials', id: 'water' } } },
    resolution: { width: 16, height: 16 },
    pointerBrush: {},
  };
  const node = { id: 'brush', simulationSurface };
  const composition = { kind: 'composition', nodes: [node] };
  expect(compositionDataSchema.safeParse(composition).success).toBe(false);
  expect(
    compositionDataSchema.safeParse({
      ...composition,
      nodes: [{ ...node, mesh: { primitive: 'plane', size: [1, 1, 1] } }],
    }).success,
  ).toBe(true);
  expect(
    compositionDataSchema.safeParse({
      ...composition,
      nodes: [
        {
          ...node,
          simulationSurface: {
            ...simulationSurface,
            pointerBrush: { interactionBounds: { x: 0, y: 0, width: 1, height: 1 } },
          },
        },
      ],
    }).success,
  ).toBe(true);
});

it('bounds Particle Emitters and keeps their coloring in the draw Material', () => {
  const material = (id: string) => ({ material: { $ref: { collection: 'materials', id } } });
  const particleEmitter = { processMaterial: material('move'), drawMaterial: material('spark') };
  const composes = (node: object) =>
    compositionDataSchema.safeParse({ kind: 'composition', nodes: [node] }).success;
  const accepts = (emitter: object, node: object = {}) =>
    composes({ id: 'sparks', ...node, particleEmitter: { ...particleEmitter, ...emitter } });
  const bounds = { x: -50, y: -50, width: 100, height: 100 };
  expect(accepts({})).toBe(true);
  expect(
    accepts({
      maxParticles: 65536,
      emitting: false,
      oneShot: true,
      burstCount: 65536,
      rate: 0,
      localSpace: false,
      fixedFps: 120,
      maxSubsteps: 8,
      seed: 4294967295,
      prewarmSteps: 240,
      pausePolicy: 'unscaled',
      pointerBrush: { interactionBounds: bounds },
    }),
  ).toBe(true);
  for (const invalid of [
    { maxParticles: 0 },
    { maxParticles: 65537 },
    { burstCount: 0 },
    { burstCount: 1025 },
    { maxParticles: 8, burstCount: 9 },
    { rate: -1 },
    { fixedFps: 14 },
    { maxSubsteps: 9 },
    { prewarmSteps: 241 },
    { pausePolicy: 'never' },
    { timeScale: 1 },
    { pointerBrush: {} },
  ])
    expect(accepts(invalid), JSON.stringify(invalid)).toBe(false);
  expect(accepts({}, { compositing: { blendMode: 'add' } })).toBe(true);
  const colorMatrix = [1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0];
  expect(accepts({}, { compositing: { colorMatrix } })).toBe(false);
  expect(
    accepts(
      {},
      { simulationSurface: { material: material('water'), resolution: { width: 16, height: 16 } } },
    ),
  ).toBe(false);
});

it('admits authored humanoid Model intents and named explicit chains', () => {
  const ref = (id: string) => ({ $ref: { collection: 'assets', id } });
  const chain = {
    binding: { start: 'upper', mid: 'forearm', end: 'hand' },
    target: { kind: 'stageNode', address: { compositionInstances: [], terminal: ['target'] } },
    poleVector: [0, 1, 0],
    weight: 0.5,
    smoothMs: 100,
  };
  const model = {
    asset: ref('actor'),
    clips: [{ clip: 'Walk', clipAsset: ref('motion') }],
    expressionWeights: { happy: 0.75 },
    gaze: { kind: 'activeCamera', smoothMs: 60 },
    ik: [chain, { ...chain, binding: { limb: 'rightArm' } }],
  };
  expect(modelAttachmentSchema.parse(model)).toEqual(model);
  expect(modelAttachmentSchema.safeParse({ ...model, gaze: { kind: 'pointer' } }).success).toBe(
    false,
  );
  expect(modelAttachmentSchema.safeParse({ ...model, ik: Array(5).fill(chain) }).success).toBe(
    false,
  );
  expect(
    modelAttachmentSchema.safeParse({ ...model, expressionWeights: { happy: 2 } }).success,
  ).toBe(false);
  expect(
    modelAttachmentSchema.safeParse({ ...model, ik: [{ ...chain, weight: -1 }] }).success,
  ).toBe(false);
});

it('admits only kind-specific World3D Light fields and valid shadow bounds', () => {
  expect(
    spatialLightSchema.safeParse({ kind: 'spot', castShadows: true, outerConeAngleDeg: 0 }).success,
  ).toBe(false);
  expect(
    spatialLightSchema.safeParse({ kind: 'spot', castShadows: true, range: 0.1 }).success,
  ).toBe(false);
  expect(
    spatialLightSchema.safeParse({ kind: 'spot', innerConeAngleDeg: 45, outerConeAngleDeg: 30 })
      .success,
  ).toBe(false);
  expect(spatialLightSchema.safeParse({ kind: 'point', castShadows: true }).success).toBe(false);
  expect(spatialLightSchema.safeParse({ kind: 'directional', shadowFar: 0.1 }).success).toBe(false);
  expect(spatialLightSchema.safeParse({ kind: 'directional', shadowResolution: 768 }).success).toBe(
    false,
  );
  expect(
    spatialLightSchema.safeParse({ kind: 'spot', innerConeAngleDeg: 20, outerConeAngleDeg: 20 })
      .success,
  ).toBe(true);
  const nodes = [{ id: 'parent', children: [{ id: 'light', light: { kind: 'hemisphere' } }] }];
  expect(stageDataSchema.safeParse({ kind: 'stage', space: 'world-3d', nodes }).success).toBe(true);
  expect(stageDataSchema.safeParse({ kind: 'stage', space: 'canvas-2d', nodes }).success).toBe(
    false,
  );
  expect(
    stageDataSchema.safeParse({
      kind: 'stage',
      space: 'world-3d',
      nodes: [],
      springWind: [1, 0, 0],
    }).success,
  ).toBe(true);
  expect(
    stageDataSchema.safeParse({
      kind: 'stage',
      space: 'canvas-2d',
      nodes: [],
      springWind: [0, 0, 0],
    }).success,
  ).toBe(false);
  expect(
    stageDataSchema.safeParse({
      kind: 'stage',
      space: 'world-3d',
      nodes: [],
      springWind: [1, Infinity, 0],
    }).success,
  ).toBe(false);
  expect(compositionDataSchema.safeParse({ kind: 'composition', nodes }).success).toBe(true);
});

it('admits only neutral tone mapping on standalone and inline Canvas Stages', () => {
  const canvas = { space: 'canvas-2d', nodes: [] };
  for (const [schema, stage] of [
    [stageDataSchema, { ...canvas, kind: 'stage' }],
    [inlineStageDataSchema, canvas],
  ] as const) {
    expect(schema.parse(stage).toneMapping).toBeUndefined();
    expect(schema.parse({ ...stage, toneMapping: 'none' }).toneMapping).toBe('none');
    for (const toneMapping of ['aces', 'reinhard']) {
      const invalid = schema.safeParse({ ...stage, toneMapping });
      expect(invalid.error?.issues[0]?.path).toEqual(['toneMapping']);
    }
    for (const toneMapping of ['aces', 'reinhard', 'none']) {
      expect(schema.parse({ ...stage, space: 'world-3d', toneMapping }).toneMapping).toBe(
        toneMapping,
      );
    }
  }
});

it('keeps authored Canvas tone mapping sparse in standalone and inline Stage YAML', () => {
  for (const toneMapping of [undefined, 'none'] as const) {
    const data = { ...defaultStageData(), ...(toneMapping && { toneMapping }) };
    const stage = { id: 'canvas', label: 'Canvas', data };
    const stageYaml = encodeSparseRecordYaml('stages', stage);
    expect(stageYaml.includes('toneMapping:')).toBe(toneMapping !== undefined);
    expect(
      stageRecordSchema.parse(decodeSparseRecordYaml('stages', stageYaml)).data.toneMapping,
    ).toBe(toneMapping);

    const room = {
      id: 'hall',
      label: 'Hall',
      data: {
        ...defaultRoomData('Hall'),
        stages: [{ inline: { id: 'canvas', nodes: [], ...(toneMapping && { toneMapping }) } }],
      },
    };
    const roomYaml = encodeSparseRecordYaml('rooms', room);
    const mount = roomRecordSchema.parse(decodeSparseRecordYaml('rooms', roomYaml)).data.stages[0]!;
    expect('inline' in mount && normalizeInlineStage(mount.inline).toneMapping).toBe(toneMapping);
  }
});

it('validates sparse Light Scene cue patches, including an explicit reset', () => {
  const cue = defaultSceneStep('set-stage-light');
  expect(sceneStepDataSchema.safeParse(cue).success).toBe(true);
  expect(sceneStepDataSchema.safeParse({ ...cue, patch: {} }).success).toBe(true);
  expect(sceneStepDataSchema.safeParse({ ...cue, patch: { intensity: -1 } }).success).toBe(false);
  expect(sceneStepDataSchema.safeParse({ ...cue, patch: { castShadows: true } }).success).toBe(
    false,
  );
  expect(
    sceneStepDataSchema.safeParse({
      ...cue,
      patch: { innerConeAngleDeg: 30, outerConeAngleDeg: 20 },
    }).success,
  ).toBe(false);
});

it('validates sparse Stage parameter cue patches against their descriptors', () => {
  const cue = defaultSceneStep('set-stage-parameters');
  const accepts = (patch: object) => sceneStepDataSchema.safeParse({ ...cue, patch }).success;
  expect(accepts({})).toBe(true);
  expect(accepts({ 'compositing.blurRadius': 0, 'deformation.sway.anchor': [0, 1] })).toBe(true);
  expect(accepts({ 'compositing.blurRadius': 65 })).toBe(false);
  expect(accepts({ 'audioSource.gain': 0, 'audioSource.pitch': 4 })).toBe(true);
  expect(accepts({ 'audioSource.pitch': 0.2 })).toBe(false);
  expect(accepts({ 'audioSource.playing': 1 })).toBe(false);
  expect(accepts({ 'compositing.mask.scale': [0, 1] })).toBe(false);
  expect(accepts({ 'deformation.sway.tilt': -90 })).toBe(true);
  expect(accepts({ 'deformation.sway.anchor': 1 })).toBe(false);
  expect(accepts({ 'compositing.blendMode': 'add' })).toBe(false);
  expect(
    accepts({ 'compositing.emission.strength': 0, 'compositing.emission.tint': [0.1, 0.2, 0.9] }),
  ).toBe(true);
  expect(accepts({ 'compositing.emission.strength': 65 })).toBe(false);
  for (const tint of [[0, 1], [0, 0, 1, 1], [0, 0, 1.1], 1, '#0000ff'])
    expect(accepts({ 'compositing.emission.tint': tint })).toBe(false);
});

it('validates Audio Source cues, where null clears and inherit does not', () => {
  const accepts = (cue: object) => sceneStepDataSchema.safeParse(cue).success;
  const playing = defaultSceneStep('set-stage-audio-playing');
  const range = defaultSceneStep('set-stage-audio-loop-range');
  for (const value of [true, false, null])
    expect(accepts({ ...playing, playing: value })).toBe(true);
  for (const value of [undefined, 1, 'inherit'])
    expect(accepts({ ...playing, playing: value })).toBe(false);
  for (const value of [null, 'inherit', 'full', { startMs: 0, endMs: 1 }])
    expect(accepts({ ...range, loopRange: value })).toBe(true);
  for (const value of [undefined, 'none', true, { startMs: 1, endMs: 1 }, { startMs: 0 }])
    expect(accepts({ ...range, loopRange: value })).toBe(false);
  expect(accepts(defaultSceneStep('trigger-stage-audio'))).toBe(true);
});

it('lets each Audio Source playback mode take only its own fields', () => {
  const asset = { $ref: { collection: 'assets', id: 'hum' } };
  const accepts = (source: object) => {
    const stage = defaultStageData();
    const node = { id: 'bell', audioSource: { asset, ...source } };
    return stageDataSchema.safeParse({ ...stage, nodes: [...stage.nodes, node] }).success;
  };
  const interval = { playback: 'interval', minIntervalMs: 1, maxIntervalMs: 86_400_000 };
  for (const source of [
    { playback: 'loop', playing: false, loopRange: 'full' },
    { playback: 'one-shot', pitchJitter: 12 },
    { ...interval, playing: false, pitchJitter: 0 },
  ])
    expect(accepts(source)).toBe(true);
  for (const source of [
    { playback: 'loop', pitchJitter: 0 },
    { playback: 'loop', minIntervalMs: 1 },
    { playback: 'one-shot', playing: true },
    { playback: 'one-shot', loopRange: 'inherit' },
    { playback: 'one-shot', pitchJitter: 12.1 },
    { playback: 'interval', minIntervalMs: 1 },
    { ...interval, loopRange: 'full' },
    { ...interval, minIntervalMs: 0 },
    { ...interval, minIntervalMs: 1.5 },
    { ...interval, maxIntervalMs: 86_400_001 },
    { ...interval, minIntervalMs: 3, maxIntervalMs: 2 },
  ])
    expect(accepts(source), JSON.stringify(source)).toBe(false);
});

it('seeds new World3D templates without changing Canvas or opt-out templates', () => {
  const seeded = stageDataSchema.parse(defaultStageData('world-3d'));
  expect(seeded.nodes.map((node) => node.id)).toEqual([
    'camera',
    'default-ambient-light',
    'default-key-light',
  ]);
  expect(defaultStageData('world-3d', false).nodes).toHaveLength(1);
  expect(defaultStageData('canvas-2d').nodes).toHaveLength(1);
  const collision = seedDefaultStageLights([
    { id: 'default-ambient-light' },
    { id: 'default-ambient-light-2' },
  ]);
  expect(collision[2]?.id).toBe('default-ambient-light-3');
});

const stageSource = `id: classroom-3d
label: Classroom
data:
  space: world-3d
  nodes:
    - id: main-cam
      transform: { position: [0, 1.5, 4], rotationDeg: [0, 0, 0] }
      camera: { projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100 }
    - id: desk-box
      mesh: { primitive: box, size: [1, 1, 1], texture: desk-tex }
      inputRegion: { shape: bounds, target: { kind: feature, room: classroom, feature: desk } }
    - id: lantern-a
      composition: hanging-lantern
      children:
        - id: light
          visual: { kind: image, image: lantern-sprite }
`;

describe('spatial authoring source', () => {
  it('round-trips speech reactivity and rejects invalid scalar and vector operands', () => {
    const source = `id: speaking
label: Speaking
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d}
    - id: portrait
      reactiveDrivers:
        - type: speech-reactive
          property: position
          source: auto
          speaker: hero
          threshold: 0.1
          gain: 2
          attackMs: 0
          releaseMs: 200
          amplitude: [4, -2, 0]
`;
    const record = stageRecordSchema.parse(decodeSparseRecordYaml('stages', source));
    const driver = record.data.nodes[1]!.reactiveDrivers![0]!;
    expect(driver).toMatchObject({
      type: 'speech-reactive',
      speaker: 'hero',
      amplitude: [4, -2, 0],
    });
    expect(
      stageRecordSchema.parse(
        decodeSparseRecordYaml('stages', encodeSparseRecordYaml('stages', record)),
      ),
    ).toEqual(record);
    for (const fields of [
      { source: 'always' },
      { threshold: 0.951 },
      { gain: 0 },
      { gain: 17 },
      { attackMs: 1001 },
      { releaseMs: 2001 },
      { amplitude: 1 },
    ]) {
      expect(reactiveDriverSchema.safeParse({ ...driver, ...fields }).success).toBe(false);
    }
    const scalar = {
      ...driver,
      property: 'materialParameter',
      parameter: 'u_strength',
      amplitude: -0.5,
    };
    expect(reactiveDriverSchema.safeParse(scalar).success).toBe(true);
    expect(reactiveDriverSchema.safeParse({ ...scalar, amplitude: [1, 2, 3] }).success).toBe(false);
  });
  it('round-trips Controller declarations and enforces activity ownership', () => {
    const record = stageRecordSchema.parse(
      decodeSparseRecordYaml(
        'stages',
        `id: activity
label: Activity
data:
  space: canvas-2d
  nodes:
    - id: root
      controller:
        script: activity-script
        clock: unscaled
        fixedStepMs: 16
        maxTransientNodes: 128
        hudLayout: activity-hud
        escapeBehavior: cancel-activity
        dependencies:
          assets: [sprite]
          textStyles: [caption]
        activityContract:
          allowCancel: true
          inputs:
            difficulty: {type: integer}
          outcomes:
            complete:
              payload: {type: number}
            failed: {}
`,
      ),
    );
    const root = record.data.nodes[0]!;
    expect(root.controller?.script).toEqual({
      $ref: { collection: 'scripts', id: 'activity-script' },
    });
    expect(root.controller?.hudLayout).toEqual({
      $ref: { collection: 'layouts', id: 'activity-hud' },
    });
    expect(
      stageRecordSchema.parse(
        decodeSparseRecordYaml('stages', encodeSparseRecordYaml('stages', record)),
      ),
    ).toEqual(record);
    expect(compositionDataSchema.safeParse({ kind: 'composition', nodes: [root] }).success).toBe(
      false,
    );
    expect(
      stageDataSchema.safeParse({
        ...record.data,
        nodes: [root, { ...root, id: 'second' }],
      }).success,
    ).toBe(false);
    expect(
      stageDataSchema.safeParse({
        ...record.data,
        nodes: [{ ...root, controller: { ...root.controller, fixedStepMs: 7 } }],
      }).success,
    ).toBe(false);
    expect(
      stageDataSchema.safeParse({
        ...record.data,
        nodes: [{ ...root, controller: { ...root.controller, activityContract: undefined } }],
      }).success,
    ).toBe(false);
  });
  nativeIt(
    'lowers claimed Stage slots and preserves their localized labels without legacy placements',
    () => {
      const source = `id: hall
label: Hall
data:
  displayName: Hall
  stages:
    - inline:
        nodes:
          - id: key-slot
            transform: {position: [100, 200, 0]}
            bounds: {x: 0, "y": 0, width: 200, height: 200}
            painterOrder: 10
      slotClaims:
        - node: [key-slot]
          placementId: key-slot
          label: Key slot
          occupants:
            - id: key
              interactable: key
              condition: {kind: always}
`;
      const project = createAuthoringProject();
      const room = roomRecordSchema.parse(decodeSparseRecordYaml('rooms', source));
      project.rooms.hall = room;
      project.interactables.key = { id: 'key', label: 'Key', data: defaultInteractableData('Key') };
      project.interactableInstances.key = defaultInteractableInstanceData('key', 'key');
      project.entrypoint = { kind: 'room', id: 'hall' };
      const result = compileNativeFixture(project);
      expect(result.roomStageMounts?.hall?.[0]?.slotClaims).toMatchObject([
        {
          node: ['key-slot'],
          placementId: 'key-slot',
          label: { markup: 'plain', source: { kind: 'message' } },
          occupants: [
            {
              id: 'key',
              interactable: { kind: 'interactable', id: 'key' },
              condition: { kind: 'always' },
            },
          ],
        },
      ]);
      const mount = room.data.stages![0]!;
      mount.slotClaims![0]!.occupants!.push(mount.slotClaims![0]!.occupants![0]!);
      expect(validateRoomData(project, 'hall', room)).toEqual(
        expect.arrayContaining([
          expect.objectContaining({ code: 'spatial.duplicate_slot_occupant' }),
        ]),
      );
    },
  );

  it('does not let a retired placement bypass Stage slot geometry or ownership checks', () => {
    const project = createAuthoringProject();
    const data = defaultRoomData('Hall');
    data.stages = [
      {
        inline: { id: 'default', space: 'canvas-2d', nodes: [{ id: 'slot' }] },
        slotClaims: [
          { node: ['slot'], placementId: 'slot' },
          { node: ['slot'], placementId: 'slot' },
        ],
      },
    ];
    const room = { id: 'hall', label: 'Hall', data };
    project.rooms.hall = room;
    expect(validateRoomData(project, 'hall', room)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ code: 'spatial.invalid_slot_geometry' }),
        expect.objectContaining({ code: 'spatial.duplicate_slot_claim' }),
      ]),
    );
  });
  it('round-trips Stage cast occurrence selections and painter order', () => {
    const source = `id: hall
label: Hall
data:
  displayName: Hall
  stages:
    - inline:
        nodes:
          - id: guide
            transform: {position: [960, 972, 0]}
            painterOrder: 10
        cast:
          - id: guide
            node: [guide]
            character: pilot-guide
            condition: always
            profileId: stage
            poseId: standing
            expressionId: smile
            appearanceId: uniform
            idleId: bob-game
`;
    const room = roomRecordSchema.parse(decodeSparseRecordYaml('rooms', source));
    const mount = room.data.stages![0]!;
    if (!('inline' in mount)) throw new Error('Expected Inline Stage.');
    expect(mount.inline.nodes[0]?.painterOrder).toBe(10);
    expect(mount.inline.cast?.[0]).toMatchObject({
      profileId: 'stage',
      poseId: 'standing',
      expressionId: 'smile',
      appearanceId: 'uniform',
      idleId: 'bob-game',
    });
    expect(
      roomRecordSchema.parse(decodeSparseRecordYaml('rooms', encodeSparseRecordYaml('rooms', room)))
        .data.stages,
    ).toEqual(room.data.stages);
  });
  it('round-trips a Stage-owned VN backdrop with solid fill, raster crop and camera containment', () => {
    const source = `id: hall
label: Hall
data:
  displayName: Hall
  stages:
    - inline:
        nodes:
          - id: camera
            camera:
              projection: canvas-2d
              referenceSize: [1920, 1080]
              containment: {x: 0, "y": 0, width: 1920, height: 1080}
          - id: background-color
            visualColor: "#151827"
            bounds: {x: 0, "y": 0, width: 1920, height: 1080}
          - id: background
            visual: {kind: image, image: wall}
            bounds: {x: 0, "y": 0, width: 1920, height: 1080}
            sourceUv: {x: 0.1, "y": 0, width: 0.8, height: 1}
`;
    const room = roomRecordSchema.parse(decodeSparseRecordYaml('rooms', source));
    const mount = room.data.stages![0]!;
    if (!('inline' in mount)) throw new Error('Expected Inline Stage.');
    const stage = normalizeInlineStage(mount.inline);
    expect(stage.nodes[0]?.camera).toMatchObject({
      containment: { x: 0, y: 0, width: 1920, height: 1080 },
    });
    expect(stage.nodes[1]?.visualColor).toBe('#151827');
    expect(stage.nodes[2]?.sourceUv).toEqual({ x: 0.1, y: 0, width: 0.8, height: 1 });
    const roundTrip = roomRecordSchema.parse(
      decodeSparseRecordYaml('rooms', encodeSparseRecordYaml('rooms', room)),
    );
    expect(roundTrip.data.stages).toEqual(room.data.stages);
    expect(
      stageDataSchema.safeParse({ ...stage, nodes: [{ id: 'bad', visualColor: '#badcolor' }] })
        .success,
    ).toBe(false);
    expect(
      stageDataSchema.safeParse({
        ...stage,
        nodes: [{ id: 'bad', sourceUv: { x: 0.8, y: 0, width: 0.5, height: 1 } }],
      }).success,
    ).toBe(false);
  });
  it('normalizes compact inline Stage source into the standalone Stage node vocabulary', () => {
    const { inline } = roomInlineStageMountSchema.parse({
      inline: {
        background: {
          visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'wall' } } },
        },
        nodes: [{ id: 'note' }],
      },
    });
    expect(inline.id).toBe('default');
    const stage = normalizeInlineStage(inline);
    expect(stageDataSchema.parse(stage)).toEqual(stage);
    expect(stage).toMatchObject({
      kind: 'stage',
      continuity: 'room-local',
      space: 'canvas-2d',
      nodes: [
        { id: 'background', bounds: { x: 0, y: 0, width: 1920, height: 1080 } },
        { id: 'camera', camera: { projection: 'canvas-2d' } },
        { id: 'note' },
      ],
    });
    expect(inlineStageDataSchema.safeParse({ continuity: 'continuous' }).success).toBe(false);
    expect(roomInlineStageMountSchema.safeParse({ inline, stage: 'other' }).success).toBe(false);
  });

  it('preserves explicit cameras and rejects shorthand identity collisions', () => {
    const inline = inlineStageDataSchema.parse({
      id: 'foreground',
      background: {},
      nodes: [{ id: 'lens', camera: { projection: 'canvas-2d', referenceSize: [800, 600] } }],
    });
    expect(normalizeInlineStage(inline).nodes).toMatchObject([
      { id: 'background', bounds: { x: 0, y: 0, width: 800, height: 600 } },
      { id: 'lens' },
    ]);
    expect(() => normalizeInlineStage({ ...inline, nodes: [{ id: 'background' }] })).toThrow();
    expect(() => normalizeInlineStage({ ...inline, nodes: [{ id: 'camera' }] })).toThrow();
    expect(() => normalizeInlineStage({ ...inline, space: 'world-3d' })).toThrow();
  });

  it('reserves inherit for the Room camera handoff policy, not Camera node IDs', () => {
    const record = decodeSparseRecordYaml(
      'stages',
      stageSource.replace('id: main-cam', 'id: inherit'),
    );
    expect(stageRecordSchema.safeParse(record).success).toBe(false);
    expect(
      stageRecordSchema.safeParse(
        decodeSparseRecordYaml('stages', stageSource.replace('id: desk-box', 'id: inherit')),
      ).success,
    ).toBe(true);
  });
  nativeIt('round-trips named normalized Input Regions and lowers their geometry', () => {
    const project = createAuthoringProject();
    project.rooms.classroom = {
      id: 'classroom',
      label: 'Classroom',
      data: defaultRoomData('Classroom'),
    };
    project.entrypoint = { kind: 'room', id: 'classroom' };
    const stage = stageRecordSchema.parse(
      decodeSparseRecordYaml(
        'stages',
        `id: regions
label: Regions
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d}
    - id: visual
      bounds: {x: 0, "y": 0, width: 100, height: 100}
      inputRegions:
        - {id: triangle, shape: polygon, polygon: [[0, 0], [1, 0], [0, 1]], hitTolerance: 4, inputOrder: 2}
        - {id: square, shape: normalized-rect, rect: {x: 0.2, "y": 0.2, width: 0.6, height: 0.6}}
`,
      ),
    );
    expect(
      stageRecordSchema.parse(
        decodeSparseRecordYaml('stages', encodeSparseRecordYaml('stages', stage)),
      ),
    ).toEqual(stage);
    project.stages.regions = stage;
    const result = compileNativeFixture(project);
    expect(result.stages?.[0]?.nodes[1]?.inputRegions).toEqual(stage.data.nodes[1]?.inputRegions);
  });
  nativeIt('lowers a named indexed mask and its custom HotspotOverlay Material', () => {
    const project = createAuthoringProject();
    project.rooms.classroom = {
      id: 'classroom',
      label: 'Classroom',
      data: defaultRoomData('Classroom'),
    };
    project.entrypoint = { kind: 'room', id: 'classroom' };
    project.assets.mask = {
      id: 'mask',
      label: 'Mask',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/mask.png' },
        aliases: [],
        extension: '.png',
        sampling: 'nearest',
        imageMetadata: { width: 4, height: 1, hasAlpha: true, orientation: 1 },
      },
    };
    project.materials.overlay = {
      id: 'overlay',
      label: 'Overlay',
      data: defaultMaterialData('Overlay', 'hotspot-overlay-custom'),
    };
    const stage = stageRecordSchema.parse(
      decodeSparseRecordYaml(
        'stages',
        `id: regions
label: Regions
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d}
    - id: visual
      visual: {kind: image, image: mask}
      bounds: {x: 0, "y": 0, width: 100, height: 100}
      compositing: {emission: {strength: 0, mask: {image: mask, channel: g}}}
      inputRegions:
        - id: masked
          shape: bounds
          alphaMask: mask
          maskMode: indexed
          maskIndex: 2
          hitTolerance: 4
          highlight: {kind: material, materialApplication: {material: overlay}}
    - id: label
      flatten: true
      compositing: {emission: {}}
`,
      ),
    );
    project.stages.regions = stage;
    expect(
      stageRecordSchema.parse(
        decodeSparseRecordYaml('stages', encodeSparseRecordYaml('stages', stage)),
      ),
    ).toEqual(stage);
    const result = compileNativeFixture(project);
    expect(result.stages?.[0]?.nodes[1]?.compositing?.emission).toEqual({
      strength: 0,
      mask: { image: { kind: 'asset', id: 'mask' }, channel: 'g' },
    });
    expect(result.stages?.[0]?.nodes[2]?.compositing?.emission).toEqual({});
    expect(result.stages?.[0]?.nodes[1]?.inputRegions?.[0]).toMatchObject({
      id: 'masked',
      maskMode: 'indexed',
      maskIndex: 2,
      hitTolerance: 4,
      alphaMask: { kind: 'asset', id: 'mask' },
      highlight: { kind: 'material', material: { kind: 'material', id: 'overlay' } },
    });
  });
  nativeIt(
    'lowers a driven custom float Material default without changing unrelated interfaces',
    () => {
      const project = createAuthoringProject();
      project.rooms.classroom = {
        id: 'classroom',
        label: 'Classroom',
        data: defaultRoomData('Classroom'),
      };
      project.entrypoint = { kind: 'room', id: 'classroom' };
      const material = materialRecordSchema.parse(
        decodeSparseRecordYaml(
          'materials',
          `id: driven
label: Driven
data:
  base: {kind: preset, preset: engine-2d}
  displayName: Driven
  shader:
    fragment: {kind: project, path: shaders/driven.fs.sc}
  parameters:
    u_strength: {type: float, value: 0.25}
    u_other: {type: float, value: 0.5}
  textures: {}
`,
        ),
      );
      project.materials.driven = material;
      const stage = stageRecordSchema.parse(
        decodeSparseRecordYaml(
          'stages',
          `id: driven-stage
label: Driven Stage
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d}
    - id: quad
      materialApplication: {material: driven}
      reactiveDrivers:
        - {type: pointer-parallax, property: materialParameter, parameter: u_strength, axisScale: 0.25, maxOffset: 1}
`,
        ),
      );
      project.stages['driven-stage'] = stage;
      const result = compileNativeFixture(project);
      expect(result.stages?.[0]?.nodes[1]?.materialApplication?.parameters).toEqual([
        {
          name: 'u_strength',
          type: 'float',
          source: { kind: 'literal', value: { type: 'float', value: 0.25 } },
        },
      ]);
      const declaration = result.resources.materialInterfaces.find(
        (entry) => entry.id === 'driven',
      );
      expect(declaration?.parameters).toContainEqual({
        name: 'u_strength',
        type: 'float',
        rendererBinding: null,
      });
      expect(declaration?.parameters.some((entry) => entry.name === 'u_other')).toBe(false);
    },
  );
  nativeIt(
    'round-trips standalone motion track source and lowers it into compiled projects',
    () => {
      const source = `id: bob
label: Bob
data:
  durationMs: 1000
  loop: ping-pong
  root:
    type: oscillate
    durationMs: 1000
    target: self
    kind: vertical
    amplitude: 10
    periodMs: 1000
`;
      const record = motionTrackRecordSchema.parse(decodeSparseRecordYaml('motion-tracks', source));
      expect(record.data.kind).toBe('motion-track');
      expect(
        motionTrackRecordSchema.parse(
          decodeSparseRecordYaml('motion-tracks', encodeSparseRecordYaml('motion-tracks', record)),
        ),
      ).toEqual(record);
      const project = createAuthoringProject();
      project.rooms.classroom = {
        id: 'classroom',
        label: 'Classroom',
        data: defaultRoomData('Classroom'),
      };
      project.entrypoint = { kind: 'room', id: 'classroom' };
      project['motion-tracks'].bob = record;
      const compiled = compileNativeFixture(project);
      expect(compiled.motionTracks).toMatchObject([{ id: 'bob', root: { kind: 'vertical' } }]);
    },
  );
  it('validates StageParameter Reactive Drivers across scalar and vector2 descriptors', () => {
    const valid = [
      {
        type: 'pointer-parallax',
        property: 'stageParameter',
        parameter: 'compositing.blurRadius',
        axisScale: 8,
        maxOffset: 64,
      },
      {
        type: 'pointer-parallax',
        property: 'stageParameter',
        parameter: 'compositing.mask.offset',
        axisScale: [4, -2],
        maxOffset: 20,
      },
      {
        type: 'speech-reactive',
        property: 'stageParameter',
        parameter: 'compositing.emission.strength',
        amplitude: 3,
      },
      {
        type: 'speech-reactive',
        property: 'stageParameter',
        parameter: 'deformation.weightedTransform.r.rotation',
        amplitude: 15,
      },
      {
        type: 'noise-drift',
        property: 'stageParameter',
        parameter: 'deformation.interactiveRipple.center',
        frequencyHz: 1.5,
        amplitude: [0.1, 0.2],
      },
    ];
    for (const driver of valid) expect(reactiveDriverSchema.safeParse(driver).success).toBe(true);
    const invalid = [
      // Wrong arity: vector2 on scalar parameter
      {
        type: 'pointer-parallax',
        property: 'stageParameter',
        parameter: 'compositing.blurRadius',
        axisScale: [1, 2],
        maxOffset: 10,
      },
      // Wrong arity: scalar on vector2 parameter
      {
        type: 'pointer-parallax',
        property: 'stageParameter',
        parameter: 'compositing.mask.offset',
        axisScale: 1,
        maxOffset: 10,
      },
      // Colors take no numeric offset
      {
        type: 'pointer-parallax',
        property: 'stageParameter',
        parameter: 'compositing.emission.tint',
        axisScale: 1,
        maxOffset: 10,
      },
      // Structural / disallowed parameter
      {
        type: 'pointer-parallax',
        property: 'stageParameter',
        parameter: 'compositing.blendMode',
        axisScale: 1,
        maxOffset: 10,
      },
    ];
    for (const driver of invalid)
      expect(reactiveDriverSchema.safeParse(driver).success).toBe(false);
  });
  it('round-trips Stage nodes, typed references, and recursive children', () => {
    const stage = stageRecordSchema.parse(decodeSparseRecordYaml('stages', stageSource));
    expect(stage.data.nodes[1]?.mesh?.texture).toEqual({
      $ref: { collection: 'assets', id: 'desk-tex' },
    });
    expect(stage.data.nodes[2]?.composition).toEqual({
      $ref: { collection: 'compositions', id: 'hanging-lantern' },
    });
    expect(stage.data.nodes[2]?.children?.[0]?.visual).toEqual({
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'lantern-sprite' } },
    });
    const encoded = encodeSparseRecordYaml('stages', stage);
    expect(encoded).not.toContain('$ref');
    expect(stageRecordSchema.parse(decodeSparseRecordYaml('stages', encoded))).toEqual(stage);
  });

  it('accepts only an Audio Listener Node owned by its Stage', () => {
    const accepts = (compositionInstances: string[][], terminal: string[]) =>
      stageRecordSchema.safeParse(
        decodeSparseRecordYaml(
          'stages',
          `id: street
label: Street
data:
  space: canvas-2d
  audioListener: ${JSON.stringify({ compositionInstances, terminal })}
  nodes:
    - { id: rig, children: [{ id: ear }] }
    - { id: desk, composition: desk }
`,
        ),
      ).success;
    expect(accepts([], ['rig', 'ear'])).toBe(true);
    expect(accepts([], ['ear'])).toBe(false);
    expect(accepts([], ['gone'])).toBe(false);
    expect(accepts([['desk']], ['lamp'])).toBe(false);
  });
  it('admits Composition records without treating them as Stages', () => {
    const source =
      'id: lantern\nlabel: Lantern\ndata:\n  nodes:\n    - id: body\n      visual: { kind: image, image: lantern-sprite }\n';
    const composition = compositionRecordSchema.parse(
      decodeSparseRecordYaml('compositions', source),
    );
    expect(composition.data.kind).toBe('composition');
    expect(
      compositionRecordSchema.parse(
        decodeSparseRecordYaml('compositions', encodeSparseRecordYaml('compositions', composition)),
      ),
    ).toEqual(composition);
    expect(stageRecordSchema.safeParse(composition).success).toBe(false);
  });

  it('requires an ordered Stage stack and rejects every retired Room source field', () => {
    const room = { id: 'classroom', label: 'Classroom', data: defaultRoomData('Classroom') };
    const source = encodeSparseRecordYaml('rooms', room);
    expect(roomRecordSchema.parse(decodeSparseRecordYaml('rooms', source)).data.stages).toEqual(
      room.data.stages,
    );
    const base = 'id: classroom\nlabel: Classroom\ndata:\n  displayName: Classroom\n';
    expect(() => decodeSparseRecordYaml('rooms', base)).toThrow('/data/stages');
    for (const field of [
      'background',
      'presentationSpace',
      'anchors',
      'overlays',
      'cast',
      'interactables',
      'fallbackInteractablePlacementId',
      'fallbackInteractablePlacement',
      'props',
      'environments',
      'placements',
      'hotspots',
    ]) {
      expect(() => decodeSparseRecordYaml('rooms', base + `  ${field}: null\n`)).toThrow(
        '/data/' + field,
      );
      expect(() => decodeSparseRecordYaml('rooms', source + `  ${field}: null\n`)).toThrow(
        '/data/' + field,
      );
    }
    const mounted = roomRecordSchema.parse(
      decodeSparseRecordYaml(
        'rooms',
        base +
          '  stages:\n    - { slotId: world, stage: classroom-3d }\n    - { slotId: foreground, stage: classroom-fg }\n',
      ),
    );
    expect(mounted.data.stages?.map(roomStageSlotId)).toEqual(['world', 'foreground']);
    expect(
      roomRecordSchema.parse(
        decodeSparseRecordYaml('rooms', encodeSparseRecordYaml('rooms', mounted)),
      ),
    ).toEqual(mounted);
  });

  nativeIt('round-trips inline Room Stage YAML and lowers an ordered mixed mount stack', () => {
    const project = createAuthoringProject();
    const source =
      'id: classroom\nlabel: Classroom\ndata:\n  displayName: Classroom\n' +
      '  stages:\n    - { slotId: world, stage: classroom-3d }\n' +
      '    - inline:\n        id: foreground\n        nodes:\n          - id: note\n';
    const room = roomRecordSchema.parse(decodeSparseRecordYaml('rooms', source));
    expect(room.data.stages?.map(roomStageSlotId)).toEqual(['world', 'foreground']);
    const encoded = encodeSparseRecordYaml('rooms', room);
    expect(roomRecordSchema.parse(decodeSparseRecordYaml('rooms', encoded))).toEqual(room);
    project.rooms.classroom = room;
    room.data.regionBindings = [
      {
        slotId: 'foreground',
        node: { compositionInstances: [], terminal: ['note'] },
        regionId: 'note',
        target: { kind: 'none' },
      },
    ];
    const local = room.data.stages![1]!;
    if (!('inline' in local)) throw new Error('Expected inline Stage.');
    local.inline.nodes[0]!.bounds = { x: 0, y: 0, width: 10, height: 10 };
    local.inline.nodes[0]!.inputRegion = { shape: 'bounds' };
    expect(
      roomRecordSchema.parse(
        decodeSparseRecordYaml('rooms', encodeSparseRecordYaml('rooms', room)),
      ),
    ).toEqual(room);
    project.stages['classroom-3d'] = {
      id: 'classroom-3d',
      label: 'World',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [{ id: 'camera', camera: { projection: 'perspective-3d' } }],
      },
    };
    project.entrypoint = { kind: 'room', id: 'classroom' };
    const result = compileNativeFixture(project);
    expect(result).toMatchObject({
      stages: [
        { id: 'classroom-3d', space: 'world-3d' },
        {
          id: 'room:classroom:foreground',
          continuity: 'room-local',
          space: 'canvas-2d',
          nodes: [{ id: 'camera' }, { id: 'note' }],
        },
      ],
      roomStageMounts: {
        classroom: [
          { slotId: 'world', stage: { kind: 'stage', id: 'classroom-3d' } },
          {
            slotId: 'foreground',
            stage: { kind: 'stage', id: 'room:classroom:foreground' },
            regionBindings: [
              {
                node: { compositionInstances: [], terminal: ['note'] },
                regionId: 'note',
                target: { kind: 'none' },
              },
            ],
          },
        ],
      },
    });
  });

  nativeIt('lowers duplicate inline Stage Text by semantic owner and nested node identity', () => {
    const project = createAuthoringProject();
    const text = {
      bounds: { x: 0, y: 0, width: 100, height: 40 },
      content: {
        markup: 'plain' as const,
        source: { kind: 'inline' as const, text: 'Same text' },
      },
    };
    for (const id of ['one', 'two']) {
      project.rooms[id] = roomRecordSchema.parse({
        id,
        label: id,
        data: {
          ...defaultRoomData(id),
          stages: [
            {
              inline: {
                id: 'local',
                nodes: [{ id: 'parent', text, children: [{ id: 'child', text }] }],
              },
            },
          ],
        },
      });
    }
    project.entrypoint = { kind: 'room', id: 'one' };
    const ids = nativeMessageIds(project);
    const lowered = compileNativeFixture(project);
    const actualIds: number[] = [];
    for (const id of ['one', 'two']) {
      const parent = lowered
        .stages!.find((stage) => stage.id === `room:${id}:local`)!
        .nodes.find((node) => node.id === 'parent')!;
      const base = `/rooms/${id}/data/stages/@local/inline/nodes/@parent`;
      for (const [node, ownerPath] of [
        [parent, base],
        [parent.children![0]!, `${base}/children/@child`],
      ] as const) {
        const expected = ids.get(structuredMessageId(`${ownerPath}/text/content`));
        expect(expected).toBeDefined();
        expect(node.text?.content.source).toEqual({ kind: 'message', id: expected });
        actualIds.push(expected!);
      }
    }
    expect(new Set(actualIds).size).toBe(4);
  });

  it('rejects unknown fields rather than silently stripping them', () => {
    expect(
      stageRecordSchema.safeParse(
        decodeSparseRecordYaml(
          'stages',
          stageSource.replace('primitive: box', 'primitive: sphere'),
        ),
      ).success,
    ).toBe(false);
    expect(
      stageRecordSchema.safeParse(
        decodeSparseRecordYaml(
          'stages',
          stageSource.replace('id: desk-box', 'id: desk-box\n      unknown: true'),
        ),
      ).success,
    ).toBe(false);
  });

  nativeIt('compiles spatial definitions and ordered mounts into the Save Contract', () => {
    const project = createAuthoringProject();
    project.rooms.classroom = {
      id: 'classroom',
      label: 'Classroom',
      data: defaultRoomData('Classroom'),
    };
    project.entrypoint = { kind: 'room', id: 'classroom' };
    const baseline = compileNativeFixture(project);
    project.stages['classroom-3d'] = {
      id: 'classroom-3d',
      label: 'World',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [
          { id: 'camera', camera: { projection: 'perspective-3d', fovDeg: 50 } },
          { id: 'box', mesh: { primitive: 'box', size: [1, 2, 3] } },
        ],
      },
    };
    project.rooms.classroom.data.stages = [
      { slotId: 'world', stage: { $ref: { collection: 'stages', id: 'classroom-3d' } } },
    ];
    const result = compileNativeFixture(project);
    expect(result).toMatchObject({
      stages: [
        {
          id: 'classroom-3d',
          space: 'world-3d',
          nodes: [{ id: 'camera' }, { id: 'box', mesh: { primitive: 'box', size: [1, 2, 3] } }],
        },
      ],
      roomStageMounts: {
        classroom: [{ slotId: 'world', stage: { kind: 'stage', id: 'classroom-3d' } }],
      },
    });
    expect(result.saveContract).not.toEqual(baseline.saveContract);
  });
});

describe('Ambient Motion Entries', () => {
  const track = { kind: 'inline', id: 'bob' };
  const parse = (node: object) =>
    stageDataSchema.safeParse({
      kind: 'stage',
      space: 'canvas-2d',
      nodes: [{ id: 'node', ...node }],
    });
  const entries = (count: number) =>
    Array.from({ length: count }, (_, index) => ({ id: `entry-${index}`, track }));

  it('accepts one to eight entries that name inline or catalog tracks', () => {
    expect(parse({ motion: entries(8) }).success).toBe(true);
    expect(
      parse({
        motion: [
          {
            id: 'sway',
            track: { kind: 'record', track: { $ref: { collection: 'motion-tracks', id: 'sway' } } },
            enabled: false,
            playbackRate: 0.5,
          },
        ],
      }).success,
    ).toBe(true);
    expect(parse({ motion: entries(9) }).success).toBe(false);
  });

  it.each([
    [{ track }, ['nodes', 0, 'motion']],
    [{ track: { $ref: { collection: 'motion-tracks', id: 'bob' } } }, ['nodes', 0, 'motion']],
    [
      [{ id: 'bob', track: { $ref: { collection: 'motion-tracks', id: 'bob' } } }],
      ['nodes', 0, 'motion', 0, 'track'],
    ],
    [[{ track }], ['nodes', 0, 'motion', 0, 'id']],
  ])('rejects %j at its location', (motion, location) => {
    const result = parse({ motion });
    expect(result.success).toBe(false);
    expect(
      result.error?.issues.some((issue) => location.every((part, i) => issue.path[i] === part)),
    ).toBe(true);
  });

  it('drops the bindings of a removed entry and keeps the others', () => {
    const binding = { kind: 'input' as const, input: 'speed' };
    const node = {
      motion: entries(2) as AmbientMotionEntryData[],
      bindings: {
        'motion.entry-0.playbackRate': binding,
        'motion.entry-1.enabled': binding,
        opacity: binding,
      } as unknown as StageNodeData['bindings'],
    };
    expect(removeAmbientEntry(node, 'entry-0')).toEqual({
      motion: [entries(2)[1]],
      bindings: { 'motion.entry-1.enabled': binding, opacity: binding },
    });
    expect(removeAmbientMotion(node)).toEqual({
      motion: undefined,
      bindings: { opacity: binding },
    });
  });
});

it('accepts only Collider shapes that fit their Stage and stay solvable', () => {
  const square = [
    [-1, -1],
    [1, -1],
    [1, 1],
    [-1, 1],
  ];
  const box = { kind: 'box', size: [1, 1, 1] };
  const polygon = { kind: 'polygon', points: square };
  const accepts = (
    space: string,
    colliders: object[],
    rotationDeg = [0, 0, 0],
    parentRotationDeg = [0, 0, 0],
  ) =>
    stageDataSchema.safeParse({
      kind: 'stage',
      space,
      nodes: [
        {
          id: 'parent',
          transform: { rotationDeg: parentRotationDeg },
          children: [{ id: 'node', transform: { rotationDeg }, colliders }],
        },
      ],
    }).success;
  const world = (...colliders: object[]) => accepts('world-3d', colliders);
  const containment = { id: 'a', shape: polygon, role: 'containment' };
  expect(world({ id: 'a', shape: box }, { id: 'b', shape: box, tag: 'door' })).toBe(true);
  expect(world({ id: 'a', shape: box }, { id: 'a', shape: box })).toBe(false);
  expect(world({ id: 'a', shape: box, layers: 0xffffffff, enabled: false })).toBe(true);
  for (const layers of [0, -1, 1.5, 0x100000000])
    expect(world({ id: 'a', shape: box, layers })).toBe(false);
  expect(world({ ...containment, shape: box })).toBe(false);
  expect(world({ ...containment, shape: { ...polygon, yMin: 0, yMax: 3 } })).toBe(true);
  expect(world({ ...containment, shape: { ...polygon, yMin: 0 } })).toBe(false);
  expect(world({ ...containment, shape: { ...polygon, yMin: 3, yMax: 0 } })).toBe(false);
  expect(
    world({
      id: 'a',
      shape: { kind: 'polygon', points: [square[0], square[2], square[1], square[3]] },
    }),
  ).toBe(false);
  expect(accepts('canvas-2d', [{ id: 'a', shape: box }])).toBe(false);
  expect(accepts('canvas-2d', [containment], [0, 0, 30])).toBe(true);
  expect(accepts('canvas-2d', [{ id: 'a', shape: { ...polygon, yMin: 0, yMax: 1 } }])).toBe(false);
  // Only World containment must stay upright, parents included.
  expect(accepts('world-3d', [containment], [0, 90, 0], [0, 30, 0])).toBe(true);
  expect(accepts('world-3d', [containment], [10, 0, 0])).toBe(false);
  expect(accepts('world-3d', [containment], [0, 0, 0], [0, 0, 10])).toBe(false);
  expect(accepts('world-3d', [{ ...containment, role: 'trigger' }], [10, 0, 0])).toBe(true);
});
