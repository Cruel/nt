import { describe, expect, it } from 'vite-plus/test';
import {
  compileNativeFixture,
  invokeNativeCompiler,
  nativeSaveContract,
  nativeIt,
} from './native-compiler-fixture';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultStageData } from '../../shared/project-schema/authoring-spatial';
import { stageRecordSchema } from '../../shared/project-schema/authoring-records';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';
import minimalGolden from './fixtures/compiled-project-golden/minimal.json';
import sceneGolden from './fixtures/compiled-project-golden/scene-program.json';
import dialogueGolden from './fixtures/compiled-project-golden/dialogue-program.json';
import vocabularyGolden from './fixtures/compiled-project-golden/canonical-vocabulary.json';
import {
  compiledDiagnosticSchema,
  compiledMaterialApplicationParameterOverrideSchema,
  compiledProjectWireSchema,
  parseCompiledProjectWire,
  serializeCompiledProjectWire,
} from '../../shared/project-schema/compiled-project';
import {
  preparedMediaManifestSchema,
  preparedVideoAudioPackagePath,
} from '../../shared/prepared-media';

it('round-trips sparse Canvas tone mapping and rejects non-neutral curves', () => {
  const canvas = minimalGolden.stages[0]!;
  for (const toneMapping of [undefined, 'none']) {
    const wire = { ...minimalGolden, stages: [{ ...canvas, toneMapping }] };
    const roundTrip = parseCompiledProjectWire(JSON.parse(serializeCompiledProjectWire(wire)));
    expect(roundTrip.stages?.[0]?.toneMapping).toBe(toneMapping);
  }
  for (const toneMapping of ['aces', 'reinhard']) {
    const invalid = compiledProjectWireSchema.safeParse({
      ...minimalGolden,
      stages: [{ ...canvas, toneMapping }],
    });
    expect(invalid.error?.issues[0]?.path).toEqual(['stages', 0, 'toneMapping']);
  }
});

const outputPass = (red: number) => ({
  material: { kind: 'material', id: 'tint' },
  parameters: [
    {
      name: 'u_tint',
      type: 'color',
      source: { kind: 'literal', value: { type: 'color', value: { r: red, g: 1, b: 1, a: 1 } } },
    },
  ],
  textures: [],
});
const outputWire = (postprocess: unknown) => {
  const canvas = minimalGolden.stages[0]!;
  return {
    ...minimalGolden,
    stages: [
      {
        ...canvas,
        outputs: [
          {
            camera: canvas.outputs[0]!.camera,
            target: { kind: 'viewport' },
            postprocess,
          },
        ],
      },
    ],
  };
};

it('round-trips ordered sparse Stage output passes and rejects malformed passes', () => {
  const chain = [
    outputPass(0.25),
    { ...outputPass(0.75), parameters: [] },
    {
      ...outputPass(0.5),
      clock: 'unscaled',
      parameters: [
        { name: 'u_heat', type: 'float', source: { kind: 'property', property: 'heat' } },
        {
          name: 'u_time',
          type: 'float',
          source: { kind: 'standard-facet', facet: 'occurrence-time' },
        },
      ],
    },
  ];
  const wire = parseCompiledProjectWire(outputWire(chain));
  const roundTrip = JSON.parse(serializeCompiledProjectWire(wire));
  expect(roundTrip.stages[0].outputs[0].postprocess).toEqual(chain);
  for (const invalid of [
    [...chain, ...chain],
    [{ ...chain[0], id: 'durable-pass' }],
    [{ ...chain[0], clock: 'wall' }],
  ])
    expect(compiledProjectWireSchema.safeParse(outputWire(invalid)).success).toBe(false);
});

nativeIt(
  'lowers repeated inherited Materials on Canvas and World outputs from sparse Stage YAML',
  () => {
    const project = createAuthoringProject();
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    project.entrypoint = { kind: 'room', id: 'hall' };
    const base = defaultMaterialData('Base Tint', 'postprocess-tint');
    project.materials.base = { id: 'base', label: 'Base Tint', data: base };
    const material = { $ref: { collection: 'materials' as const, id: 'tint' } };
    project.materials.tint = {
      id: 'tint',
      label: 'Tint',
      data: {
        ...base,
        base: { kind: 'material', material: { $ref: { collection: 'materials', id: 'base' } } },
      },
    };
    for (const space of ['canvas-2d', 'world-3d'] as const) {
      const data = defaultStageData(space);
      const viewport = data.outputs![0]!;
      data.outputs = [
        { ...viewport, postprocess: [{ material, parameters: {}, textures: {} }] },
        {
          ...viewport,
          target: { kind: 'surface', surface: 'feed' },
          postprocess: [
            {
              material,
              parameters: {
                u_tint: {
                  type: 'color',
                  source: {
                    kind: 'literal',
                    value: { r: 0.25, g: 1, b: 1, a: 1 },
                  },
                },
              },
              textures: {},
            },
            { material, parameters: {}, textures: {} },
          ],
        },
      ];
      const stage = { id: space, label: space, data };
      const source = encodeSparseRecordYaml('stages', stage);
      project.stages[space] = stageRecordSchema.parse(decodeSparseRecordYaml('stages', source));
    }
    const wire = compileNativeFixture(project);
    const stages = wire.stages!.filter((candidate) => candidate.id in project.stages);
    expect(stages).toHaveLength(2);
    for (const stage of stages) {
      expect(stage.outputs?.map((output) => output.postprocess)).toEqual([
        [{ ...outputPass(1), parameters: [] }],
        [outputPass(0.25), { ...outputPass(1), parameters: [] }],
      ]);
    }
  },
);

nativeIt('hashes output pass order, literals and clocks and omits their defaults', () => {
  const hash = (chain: unknown) => nativeSaveContract(parseCompiledProjectWire(outputWire(chain)));
  expect(hash([])).toBe(hash(undefined));
  const first = outputPass(0.25);
  const second = outputPass(0.75);
  expect(hash([first, second])).not.toBe(hash([second, first]));
  expect(hash([first, second])).not.toBe(hash([first, outputPass(0.5)]));
  expect(hash([{ ...first, clock: 'gameplay' }])).toBe(hash([first]));
  expect(hash([{ ...first, clock: 'unscaled' }])).not.toBe(hash([first]));
});

nativeIt('preserves the pre-Controller Save Contract with Canvas tone mapping', () => {
  const expected = 'sc2:d10b8a2c1704d33e625412fc2e6cb69a';
  expect(nativeSaveContract(parseCompiledProjectWire(minimalGolden))).toBe(expected);
  const canvas = minimalGolden.stages[0]!;
  const neutral = parseCompiledProjectWire({
    ...minimalGolden,
    stages: [{ ...canvas, toneMapping: 'none' }],
  });
  expect(nativeSaveContract(neutral)).toBe(expected);
  // The projection also preserves the hash of the old internal Canvas value.
  const oldInternal = { ...minimalGolden, stages: [{ ...canvas, toneMapping: 'aces' }] };
  expect(
    invokeNativeCompiler<string>('--save-contract-stdin', { compiledProject: oldInternal }),
  ).toBe(expected);

  // Canvas HDR outputs accept none/aces/reinhard, hash HDR and strip explicit SDR.
  const camera = { compositionInstances: [], terminal: ['cam'] };
  const baseCanvas = {
    ...canvas,
    nodes: [{ id: 'cam', camera: { projection: 'canvas-2d' as const } }],
  };
  const sdrImplicit = parseCompiledProjectWire({
    ...minimalGolden,
    stages: [{ ...baseCanvas, outputs: [{ camera, target: { kind: 'viewport' } }] }],
  });
  const sdrExplicit = parseCompiledProjectWire({
    ...minimalGolden,
    stages: [
      { ...baseCanvas, outputs: [{ camera, colorPipeline: 'sdr', target: { kind: 'viewport' } }] },
    ],
  });
  expect(nativeSaveContract(sdrExplicit)).toBe(nativeSaveContract(sdrImplicit));

  const hdrDefault = parseCompiledProjectWire({
    ...minimalGolden,
    stages: [
      { ...baseCanvas, outputs: [{ camera, colorPipeline: 'hdr', target: { kind: 'viewport' } }] },
    ],
  });
  const hdrNone = parseCompiledProjectWire({
    ...minimalGolden,
    stages: [
      {
        ...baseCanvas,
        toneMapping: 'none',
        outputs: [{ camera, colorPipeline: 'hdr', target: { kind: 'viewport' } }],
      },
    ],
  });
  const hdrAces = parseCompiledProjectWire({
    ...minimalGolden,
    stages: [
      {
        ...baseCanvas,
        toneMapping: 'aces',
        outputs: [{ camera, colorPipeline: 'hdr', target: { kind: 'viewport' } }],
      },
    ],
  });
  const hdrReinhard = parseCompiledProjectWire({
    ...minimalGolden,
    stages: [
      {
        ...baseCanvas,
        toneMapping: 'reinhard',
        outputs: [{ camera, colorPipeline: 'hdr', target: { kind: 'viewport' } }],
      },
    ],
  });
  expect(nativeSaveContract(hdrDefault)).not.toBe(nativeSaveContract(sdrImplicit));
  expect(nativeSaveContract(hdrNone)).toBe(nativeSaveContract(hdrDefault));
  expect(
    new Set([
      nativeSaveContract(hdrDefault),
      nativeSaveContract(hdrAces),
      nativeSaveContract(hdrReinhard),
    ]).size,
  ).toBe(3);

  // An empty bloom block hashes. Explicit defaults hash like the empty block.
  const withBloom = (bloom: object, colorPipeline: 'sdr' | 'hdr' = 'hdr') =>
    parseCompiledProjectWire({
      ...minimalGolden,
      stages: [
        {
          ...baseCanvas,
          outputs: [{ camera, colorPipeline, bloom, target: { kind: 'viewport' } }],
        },
      ],
    });
  const bloomEmpty = nativeSaveContract(withBloom({}));
  expect(bloomEmpty).not.toBe(nativeSaveContract(hdrDefault));
  expect(
    nativeSaveContract(withBloom({ threshold: 1, softKnee: 0.5, intensity: 0.8, scatter: 0.7 })),
  ).toBe(bloomEmpty);
  expect(nativeSaveContract(withBloom({ intensity: 1 }))).not.toBe(bloomEmpty);
  for (const invalid of [{ threshold: 65 }, { scatter: -1 }, { intensity: NaN }, { radius: 1 }])
    expect(() => withBloom(invalid)).toThrow();
  expect(() => withBloom({}, 'sdr')).toThrow();
});

nativeIt(
  'does not change the Save Contract when an unused Model gains VRM capability metadata',
  () => {
    const model = {
      id: 'unused-avatar',
      kind: 'model',
      aliases: [],
      path: 'assets/.prepared-models/unused-avatar/model.ntpm',
    };
    const baseline = parseCompiledProjectWire({
      ...minimalGolden,
      resources: {
        ...minimalGolden.resources,
        assets: [...minimalGolden.resources.assets, model],
      },
    });
    const withVrm = parseCompiledProjectWire({
      ...baseline,
      resources: {
        ...baseline.resources,
        assets: [
          ...minimalGolden.resources.assets,
          { ...model, modelVrm: { animationOnly: false, hasBoneTracks: true } },
        ],
      },
    });
    expect(nativeSaveContract(withVrm)).toBe(nativeSaveContract(baseline));
  },
);

nativeIt('strips default lighting fields from Save Contract but retains nondefaults', () => {
  const baseline = parseCompiledProjectWire({
    ...minimalGolden,
    stages: [
      ...minimalGolden.stages,
      { id: 'world', space: 'world-3d', nodes: [{ id: 'box', mesh: { primitive: 'box' } }] },
    ],
  });
  const hash = nativeSaveContract(baseline);
  // Shared oracle with native_disk_project_validation_tests.cpp.
  expect(hash).toBe('sc2:ff73a271a0b4153fe14e8c2186332293');
  const stage = baseline.stages!.at(-1)!;
  const existing = baseline.stages!.slice(0, -1);
  const withFlags = parseCompiledProjectWire({
    ...baseline,
    stages: [
      ...existing,
      {
        ...stage,
        toneMapping: 'aces',
        springWind: [0, 0, 0],
        nodes: [{ id: 'box', mesh: { primitive: 'box', castShadows: true, receiveShadows: true } }],
      },
    ],
  });
  expect(nativeSaveContract(withFlags)).toBe(hash);
  const worldCurves = ['none', 'reinhard'].map((toneMapping) =>
    nativeSaveContract(
      parseCompiledProjectWire({
        ...baseline,
        stages: [...existing, { ...stage, toneMapping }],
      }),
    ),
  );
  expect(new Set([hash, ...worldCurves]).size).toBe(3);
  const noCast = parseCompiledProjectWire({
    ...baseline,
    stages: [
      ...existing,
      { ...stage, nodes: [{ id: 'box', mesh: { primitive: 'box', castShadows: false } }] },
    ],
  });
  expect(nativeSaveContract(noCast)).not.toBe(hash);
  const lit = parseCompiledProjectWire({
    ...baseline,
    stages: [
      ...existing,
      { ...stage, nodes: [...stage.nodes, { id: 'lamp', light: { kind: 'point' } }] },
    ],
  });
  expect(nativeSaveContract(lit)).not.toBe(hash);
});

nativeIt('round-trips sparse Compositing and omits its default from the Save Contract', () => {
  const contract = (compositing?: object, transparent?: boolean) => {
    const wire = parseCompiledProjectWire({
      ...minimalGolden,
      stages: [
        ...minimalGolden.stages,
        {
          id: 'world',
          space: 'world-3d',
          nodes: [
            {
              id: 'box',
              mesh: { primitive: 'box', ...(transparent && { transparent }) },
              ...(compositing && { compositing }),
            },
          ],
        },
      ],
    });
    const reparsed = parseCompiledProjectWire(JSON.parse(serializeCompiledProjectWire(wire)));
    expect(reparsed.stages!.at(-1)!.nodes[0]!.compositing).toEqual(compositing);
    return nativeSaveContract(wire);
  };
  // Shared oracle with native_disk_project_validation_tests.cpp.
  const baseline = 'sc2:ff73a271a0b4153fe14e8c2186332293';
  expect(contract()).toBe(baseline);
  expect(contract({})).toBe(baseline);
  expect(contract({ blendMode: 'normal' })).toBe(baseline);
  const hashes = ['add', 'screen', 'multiply'].map((blendMode) => contract({ blendMode }, true));
  expect(new Set([contract(undefined, true), ...hashes]).size).toBe(4);
});

it('rejects Canvas mounts of transitively light-bearing Compositions', () => {
  const wire = {
    ...minimalGolden,
    stages: [
      ...minimalGolden.stages,
      {
        id: 'nested',
        space: 'canvas-2d',
        nodes: [{ id: 'instance', composition: { kind: 'composition', id: 'outer' } }],
      },
    ],
    compositions: [
      { id: 'outer', nodes: [{ id: 'child', composition: { kind: 'composition', id: 'inner' } }] },
      { id: 'inner', nodes: [{ id: 'lamp', light: { kind: 'hemisphere' } }] },
    ],
  };
  expect(compiledProjectWireSchema.safeParse(wire).success).toBe(false);
  wire.stages.at(-1)!.space = 'world-3d';
  expect(compiledProjectWireSchema.safeParse(wire).success).toBe(true);
});

it('requires consistent Asset-wide Model metadata in every compiled placement', () => {
  const model = {
    asset: { kind: 'asset', id: 'prop' },
    scene: 0,
    structureHash: 'a'.repeat(64),
    ozzClipCount: 1,
  };
  const wire = (second: unknown) => ({
    ...minimalGolden,
    resources: {
      ...minimalGolden.resources,
      assets: [
        { id: 'prop', kind: 'model', aliases: [], path: 'assets/.prepared-models/prop/model.ntpm' },
      ],
    },
    stages: [
      {
        id: 'world',
        space: 'world-3d',
        nodes: [
          { id: 'door', model },
          { id: 'other', model: second },
          { id: 'camera', camera: { projection: 'perspective-3d' } },
        ],
      },
    ],
    roomStageMounts: { start: [] },
  });
  expect(() => parseCompiledProjectWire(wire({ ...model, excludedClips: [0] }))).not.toThrow();
  expect(() => parseCompiledProjectWire(wire({ ...model, excludedClips: [1] }))).toThrow();
  expect(() => parseCompiledProjectWire(wire({ ...model, ozzClipCount: 0 }))).toThrow();
  expect(() => parseCompiledProjectWire(wire({ ...model, structureHash: undefined }))).toThrow();
});

it('validates tracked Model region selectors, explicit geometry and ambient ancestry', () => {
  const wire = (
    modelNode: string,
    clock: string,
    nodeParents: (number | null)[],
    shape = 'box',
  ) => ({
    ...minimalGolden,
    resources: {
      ...minimalGolden.resources,
      assets: [
        { id: 'prop', kind: 'model', aliases: [], path: 'assets/.prepared-models/prop/model.ntpm' },
      ],
    },
    stages: [
      {
        id: 'world',
        space: 'world-3d',
        nodes: [
          {
            id: 'door',
            model: {
              asset: { kind: 'asset', id: 'prop' },
              scene: 0,
              structureHash: 'a'.repeat(64),
              ozzClipCount: 1,
              nodeKeys: { Handle: 1 },
              playbackCatalog: {
                nodeCount: 2,
                writableNodes: [0, 1],
                nodeParents,
                clips: [{ duration: 2, channels: [{ node: 0, property: 'translation' }] }],
              },
              clips: [{ clip: 0, clock }],
            },
            inputRegion: { modelNode, shape, minimum: [0, 0, 0], maximum: [1, 1, 1] },
          },
          { id: 'camera', camera: { projection: 'perspective-3d' } },
        ],
      },
    ],
    roomStageMounts: { start: [] },
  });
  expect(() => parseCompiledProjectWire(wire('Handle', 'gameplay', [null, 0]))).not.toThrow();
  expect(() => parseCompiledProjectWire(wire('Missing', 'gameplay', [null, 0]))).toThrow();
  expect(() => parseCompiledProjectWire(wire('Handle', 'ambient', [null, 0]))).toThrow();
  expect(() => parseCompiledProjectWire(wire('Handle', 'gameplay', [1, 0]))).toThrow();
  expect(() => parseCompiledProjectWire(wire('Handle', 'gameplay', [null, 0], 'bounds'))).toThrow();
});

it('validates Model Sockets against the parent Model and its ambient clips', () => {
  const wire = (modelSocket: unknown, clock = 'gameplay', blockedTrackingNodes?: number[]) => ({
    ...minimalGolden,
    resources: {
      ...minimalGolden.resources,
      assets: [
        { id: 'prop', kind: 'model', aliases: [], path: 'assets/.prepared-models/prop/model.ntpm' },
      ],
    },
    stages: [
      {
        id: 'world',
        space: 'world-3d',
        nodes: [
          {
            id: 'holder',
            model: {
              asset: { kind: 'asset', id: 'prop' },
              scene: 0,
              structureHash: 'a'.repeat(64),
              ozzClipCount: 1,
              nodeKeys: { hand: 1 },
              humanoidBoneKeys: { rightHand: 1 },
              playbackCatalog: {
                nodeCount: 2,
                writableNodes: [0, 1],
                nodeParents: [null, 0],
                clips: [{ duration: 2, channels: [{ node: 0, property: 'translation' }] }],
                ...(blockedTrackingNodes ? { blockedTrackingNodes } : {}),
              },
              clips: [{ clip: 0, clock }],
            },
            children: [{ id: 'lantern', modelSocket }],
          },
          { id: 'camera', camera: { projection: 'perspective-3d' } },
        ],
      },
    ],
    roomStageMounts: { start: [] },
  });
  expect(() => parseCompiledProjectWire(wire({ binding: 'hand' }))).not.toThrow();
  expect(() => parseCompiledProjectWire(wire({ bone: 'rightHand' }))).not.toThrow();
  for (const invalid of [{ binding: 'foot' }, { bone: 'leftHand' }, { binding: 1 }, {}])
    expect(() => parseCompiledProjectWire(wire(invalid))).toThrow();
  expect(() => parseCompiledProjectWire(wire({ binding: 'hand' }, 'ambient'))).toThrow();
  expect(() => parseCompiledProjectWire(wire({ binding: 'hand' }, 'gameplay', [1]))).toThrow();
});

it('validates cast Model Sockets against the exact Stage Cast entry and immediate parent anchor', () => {
  const makeWire = (
    modelSocket: unknown,
    options?: {
      space?: 'world-3d' | 'canvas-2d';
      cast?: unknown[];
      parentId?: string;
      inComposition?: boolean;
    },
  ) => {
    const space = options?.space ?? 'world-3d';
    const cast = options?.cast ?? [
      {
        id: 'alice',
        node: ['anchor'],
        character: { kind: 'character', id: 'hero' },
        condition: { kind: 'always' },
      },
    ];
    const node = {
      id: options?.parentId ?? 'anchor',
      children: [{ id: 'note', modelSocket }],
    };
    return {
      ...minimalGolden,
      definitions: {
        ...minimalGolden.definitions,
        characters: sceneGolden.definitions.characters,
      },
      stages: [
        {
          id: 'world',
          space,
          cast,
          nodes: [
            ...(options?.inComposition ? [] : [node]),
            { id: 'camera', camera: { projection: space === 'world-3d' ? 'perspective-3d' : 'canvas-2d' } },
          ],
        },
      ],
      ...(options?.inComposition ? { compositions: [{ id: 'comp', nodes: [node] }] } : {}),
      roomStageMounts: { start: [] },
    };
  };
  expect(() => parseCompiledProjectWire(makeWire({ binding: 'hand', cast: 'alice' }))).not.toThrow();
  expect(() => parseCompiledProjectWire(makeWire({ bone: 'rightHand', cast: 'alice' }))).not.toThrow();
  expect(() => parseCompiledProjectWire(makeWire({ binding: 'hand', cast: 'bob' }))).toThrow();
  expect(() =>
    parseCompiledProjectWire(makeWire({ binding: 'hand', cast: 'alice' }, { parentId: 'other' })),
  ).toThrow();
  expect(() =>
    parseCompiledProjectWire(makeWire({ binding: 'hand', cast: 'alice' }, { space: 'canvas-2d' })),
  ).toThrow();
  expect(() =>
    parseCompiledProjectWire(makeWire({ binding: 'hand', cast: 'alice' }, { inComposition: true })),
  ).toThrow();
  // Never infers cast ownership when `cast` is omitted on a shared anchor without a Model.
  expect(() => parseCompiledProjectWire(makeWire({ binding: 'hand' }))).toThrow();
});

nativeIt('invalidates the Save Contract when a Model structural fingerprint changes', () => {
  const wire = (structureHash: string) =>
    parseCompiledProjectWire({
      ...minimalGolden,
      resources: {
        ...minimalGolden.resources,
        assets: [
          {
            id: 'prop',
            kind: 'model',
            aliases: [],
            path: 'assets/.prepared-models/prop/model.ntpm',
          },
        ],
      },
      stages: [
        {
          id: 'world',
          space: 'world-3d',
          nodes: [
            {
              id: 'door',
              model: {
                asset: { kind: 'asset', id: 'prop' },
                scene: 0,
                structureHash,
                ozzClipCount: 1,
              },
            },
            { id: 'camera', camera: { projection: 'perspective-3d' } },
          ],
        },
      ],
      roomStageMounts: { start: [] },
    });
  // Paired native wire assertions live in compiled_project_certification.py.
  expect(nativeSaveContract(wire('a'.repeat(64)))).toBe('sc2:1812777a8439b9a87e2f974adf69cae4');
  expect(nativeSaveContract(wire('b'.repeat(64)))).toBe('sc2:69b596baece395e8390d078a5a301224');
});

nativeIt(
  'keeps default Model layer fields sparse in the Save Contract and validates writers',
  () => {
    const model = {
      asset: { kind: 'asset', id: 'prop' },
      scene: 0,
      structureHash: 'a'.repeat(64),
      ozzClipCount: 1,
      playbackCatalog: {
        nodeCount: 1,
        writableNodes: [0],
        clips: [{ duration: 1, channels: [{ node: 0, property: 'translation' }] }],
      },
      clips: [{ clip: 0 }],
    };
    const wire = (override: Record<string, unknown>) =>
      parseCompiledProjectWire({
        ...minimalGolden,
        resources: {
          ...minimalGolden.resources,
          assets: [
            {
              id: 'prop',
              kind: 'model',
              aliases: [],
              path: 'assets/.prepared-models/prop/model.ntpm',
            },
          ],
        },
        stages: [
          {
            id: 'world',
            space: 'world-3d',
            nodes: [
              { id: 'door', model: { ...model, ...override } },
              { id: 'camera', camera: { projection: 'perspective-3d' } },
            ],
          },
        ],
        roomStageMounts: { start: [] },
      });
    const baseline = nativeSaveContract(wire({}));
    // Paired native verifier assertions in tests/native_cli/compiled_project_certification.py.
    expect(baseline).toBe('sc2:1e55bd84c01f283a732a24d4a47cf97e');
    expect(
      nativeSaveContract(
        wire({
          clips: [{ clip: 0, layer: 0, mode: 'override', weight: 1, mask: [] }],
          nodeVisibility: [],
          morphWeights: {},
        }),
      ),
    ).toBe(baseline);
    expect(nativeSaveContract(wire({ clips: [{ clip: 0, layer: 2 }] }))).toBe(
      'sc2:7b7fb6dbc6cbaabde04c14eb60d22209',
    );
    expect(
      nativeSaveContract(
        wire({ clips: [{ clip: 0, layer: 2 }], nodeVisibility: [{ node: 0, visible: false }] }),
      ),
    ).toBe('sc2:e30337e0898906f6f2ba94504856b75a');
    expect(nativeSaveContract(wire({ nodeVisibility: [{ node: 0, visible: false }] }))).not.toBe(
      baseline,
    );
    expect(() =>
      wire({
        clips: [
          { clip: 0, layer: 2 },
          { clip: 0, layer: 2 },
        ],
      }),
    ).toThrow();
    expect(() => wire({ clips: [{ clip: 0, mask: [1] }] })).toThrow();
    expect(() => wire({ morphWeights: { smile: 1 } })).toThrow();
    expect(() => wire({ clips: [{ clip: 0 }, { clip: 0, layer: 2 }] })).not.toThrow();
  },
);

nativeIt('keeps humanoid defaults sparse while hashing reachable intent', () => {
  const catalog = {
    nodeCount: 3,
    writableNodes: [0, 1, 2],
    nodeParents: [null, 0, 1],
    clips: [],
    vrmExpressionKeys: ['happy'],
    externalClips: { motion: [{ duration: 1, channels: [{ node: 0, property: 'rotation' }] }] },
  };
  const hash = (fields: Record<string, unknown>) =>
    nativeSaveContract(
      parseCompiledProjectWire({
        ...minimalGolden,
        resources: {
          ...minimalGolden.resources,
          assets: ['prop', 'motion'].map((id) => ({
            id,
            kind: 'model',
            aliases: [],
            path: `assets/.prepared-models/${id}/model.ntpm`,
          })),
        },
        stages: [
          {
            id: 'world',
            space: 'world-3d',
            nodes: [
              {
                id: 'prop',
                model: {
                  asset: { kind: 'asset', id: 'prop' },
                  scene: 0,
                  structureHash: 'a'.repeat(64),
                  ozzClipCount: 0,
                  playbackCatalog: catalog,
                  ...fields,
                },
              },
            ],
          },
        ],
        roomStageMounts: { start: [] },
      }),
    );
  const baseline = hash({});
  expect(hash({ expressionWeights: {}, ik: [] })).toBe(baseline);
  const gaze = { kind: 'activeCamera' };
  expect(hash({ gaze })).not.toBe(baseline);
  const chain = {
    binding: { start: 0, mid: 1, end: 2 },
    target: { kind: 'worldPoint', position: [1, 2, 3] },
  };
  const ik = hash({ gaze, ik: [chain] });
  expect(ik).not.toBe(hash({ gaze }));
  expect(
    hash({ gaze, ik: [{ ...chain, weight: 1, soften: 1, twistAngleDeg: 0, smoothMs: 100 }] }),
  ).toBe(ik);
  expect(hash({ gaze, ik: [{ ...chain, weight: 0.5 }] })).not.toBe(ik);
  expect(hash({ gaze, ik: [chain], expressionWeights: { happy: 0.5 } })).not.toBe(ik);
  expect(hash({ clips: [{ clip: 0, clipAsset: { kind: 'asset', id: 'motion' } }] })).not.toBe(
    baseline,
  );
});

it('admits typed humanoid Model wire intents without admitting disposable pointer gaze', () => {
  const asset = { kind: 'asset', id: 'prop' };
  const external = { kind: 'asset', id: 'motion' };
  const chain = {
    binding: { start: 0, mid: 1, end: 2 },
    target: { kind: 'worldPoint', position: [1, 2, 3] },
    poleVector: [0, 1, 0],
    smoothMs: 100,
  };
  const model = {
    asset,
    scene: 0,
    structureHash: 'a'.repeat(64),
    ozzClipCount: 0,
    playbackCatalog: {
      nodeCount: 3,
      writableNodes: [0, 1, 2],
      nodeParents: [null, 0, 1],
      clips: [],
      vrmExpressionKeys: ['happy'],
      externalClips: { motion: [{ duration: 1, channels: [{ node: 0, property: 'rotation' }] }] },
    },
    clips: [{ clip: 0, clipAsset: external }],
    expressionWeights: { happy: 0.5 },
    gaze: { kind: 'activeCamera', smoothMs: 60 },
    ik: [chain],
  };
  const wire = (override: Record<string, unknown>) => ({
    ...minimalGolden,
    resources: {
      ...minimalGolden.resources,
      assets: [asset, external].map(({ id }) => ({
        id,
        kind: 'model',
        aliases: [],
        path: `assets/.prepared-models/${id}/model.ntpm`,
      })),
    },
    stages: [
      {
        id: 'world',
        space: 'world-3d',
        nodes: [{ id: 'prop', model: { ...model, ...override } }],
      },
    ],
    roomStageMounts: { start: [] },
  });
  expect(compiledProjectWireSchema.safeParse(wire({})).success).toBe(true);
  const { vrmExpressionKeys: _, ...plainCatalog } = model.playbackCatalog;
  const plain = { playbackCatalog: plainCatalog, expressionWeights: {}, clips: [], ik: [] };
  expect(compiledProjectWireSchema.safeParse(wire(plain)).success).toBe(false);
  expect(
    compiledProjectWireSchema.safeParse(
      wire({ ...plain, gazeBinding: { head: 2, neck: 1, chest: 0 } }),
    ).success,
  ).toBe(true);
  expect(
    compiledProjectWireSchema.safeParse(wire({ ...plain, gazeBinding: { head: 1, neck: 2 } }))
      .success,
  ).toBe(false);
  expect(
    compiledProjectWireSchema.safeParse(wire({ expressionWeights: { missing: 0.5 } })).success,
  ).toBe(false);

  for (const [externalClipKeys, valid] of [
    [{ motion: { Mixed: 0 } }, true],
    [{ motion: { Mixed: 1 } }, false],
    [{ unknown: { Mixed: 0 } }, false],
  ] as const) {
    expect(
      compiledProjectWireSchema.safeParse(
        wire({ playbackCatalog: { ...model.playbackCatalog, externalClipKeys } }),
      ).success,
    ).toBe(valid);
  }
  for (const [externalClipDependencies, valid] of [
    [['motion'], true],
    [['unknown'], false],
    [['motion', 'motion'], false],
  ] as const) {
    expect(
      compiledProjectWireSchema.safeParse(
        wire({ playbackCatalog: { ...model.playbackCatalog, externalClipDependencies } }),
      ).success,
    ).toBe(valid);
  }
  expect(
    compiledProjectWireSchema.safeParse(
      wire({
        playbackCatalog: {
          ...model.playbackCatalog,
          externalClips: {
            motion: [{ duration: 1, channels: [], expressionChannels: ['happy'], lookAt: true }],
          },
        },
      }),
    ).success,
  ).toBe(true);
  expect(
    compiledProjectWireSchema.safeParse(
      wire({
        playbackCatalog: {
          ...model.playbackCatalog,
          externalClips: {
            motion: [{ duration: 1, channels: [], expressionChannels: ['happy', 'happy'] }],
          },
        },
      }),
    ).success,
  ).toBe(false);
  for (const [blockedTrackingNodes, expected] of [
    [[1, 2], true],
    [[1, 1], false],
    [[3], false],
    [[], false],
  ] as const) {
    expect(
      compiledProjectWireSchema.safeParse(
        wire({ playbackCatalog: { ...model.playbackCatalog, blockedTrackingNodes } }),
      ).success,
    ).toBe(expected);
  }
  expect(compiledProjectWireSchema.safeParse(wire({ gaze: { kind: 'pointer' } })).success).toBe(
    false,
  );
  expect(
    compiledProjectWireSchema.safeParse(wire({ expressionWeights: { happy: 1.1 } })).success,
  ).toBe(false);
  expect(compiledProjectWireSchema.safeParse(wire({ ik: [chain, chain] })).success).toBe(false);
  expect(
    compiledProjectWireSchema.safeParse(wire({ ik: [{ ...chain, poleVector: [0, 2, 0] }] }))
      .success,
  ).toBe(false);
  expect(
    compiledProjectWireSchema.safeParse(
      wire({ ik: [{ ...chain, binding: { start: 2, mid: 1, end: 0 } }] }),
    ).success,
  ).toBe(false);
  expect(compiledProjectWireSchema.safeParse(wire({ clips: [{ clip: 0 }] })).success).toBe(false);
  expect(
    compiledProjectWireSchema.safeParse(wire({ playbackCatalog: undefined, clips: [] })).success,
  ).toBe(false);
  expect(
    compiledProjectWireSchema.safeParse(
      wire({
        clips: [],
        playbackCatalog: { ...model.playbackCatalog, externalClips: { motion: [] } },
      }),
    ).success,
  ).toBe(false);
});

const modelCommandWires = () => {
  const command = {
    kind: 'model-playback',
    owner: 'invocation',
    action: 'play',
    clip: 0,
    target: { slotId: 'main', address: { compositionInstances: [], terminal: ['prop'] } },
  };
  const sceneWire = (fields: Record<string, unknown>) => {
    const project = structuredClone(sceneGolden);
    const event = project.definitions.scenes[0]!.program.events[0]!;
    return parseCompiledProjectWire({
      ...project,
      definitions: {
        ...project.definitions,
        scenes: [
          {
            ...project.definitions.scenes[0]!,
            program: {
              events: [{ ...event, instruction: { id: event.id, ...command, ...fields } }],
            },
          },
          ...project.definitions.scenes.slice(1),
        ],
      },
    });
  };
  const dialogueWire = (fields: Record<string, unknown>) => {
    const project = structuredClone(dialogueGolden);
    const dialogue = project.definitions.dialogues[0]!;
    const block = dialogue.program.blocks[0]!;
    if (block.kind !== 'sequence' || !('segments' in block)) throw new Error('Expected sequence');
    return parseCompiledProjectWire({
      ...project,
      definitions: {
        ...project.definitions,
        dialogues: [
          {
            ...dialogue,
            program: {
              ...dialogue.program,
              blocks: [
                {
                  ...block,
                  segments: [
                    {
                      ...block.segments![0],
                      cues: [
                        { id: 'fade', position: { start: 0, order: 0 }, ...command, ...fields },
                      ],
                    },
                    ...block.segments!.slice(1),
                  ],
                },
                ...dialogue.program.blocks.slice(1),
              ],
            },
          },
          ...project.definitions.dialogues.slice(1),
        ],
      },
    });
  };
  return [sceneWire, dialogueWire];
};

it('validates external Model clip commands in Scene and Dialogue wire', () => {
  for (const wire of modelCommandWires()) {
    const clipAsset = { kind: 'asset', id: 'motion' };
    expect(() => wire({ clipAsset, clip: 'Mixed', layer: 7 })).not.toThrow();
    expect(() => wire({ clipAsset, action: 'pause' })).not.toThrow();
    expect(() => wire({ clipAsset, action: 'stop' })).not.toThrow();
    expect(() => wire({ clipAsset, clip: undefined })).toThrow();
    expect(() => wire({ clipAsset, action: 'set-layer', layer: 1 })).toThrow();
    expect(() => wire({ clipAsset: { kind: 'room', id: 'motion' } })).toThrow();
  }
});

it('strictly validates humanoid command fields on Scene and Dialogue', () => {
  const gaze = { kind: 'worldPoint', position: [1, 2, 3], smoothMs: 100 };
  const ik = [{ binding: { limb: 'leftArm' }, target: { kind: 'anchor', anchor: 'target' } }];
  for (const wire of modelCommandWires()) {
    const common = { clip: undefined };
    expect(() => wire({ ...common, action: 'set-gaze', gaze })).not.toThrow();
    expect(() => wire({ ...common, action: 'set-gaze', gaze: { kind: 'pointer' } })).toThrow();
    expect(() => wire({ ...common, action: 'set-ik', ik })).not.toThrow();
    expect(() => wire({ ...common, action: 'set-ik', ik: [] })).toThrow();
    expect(() => wire({ ...common, action: 'clear-ik', ik })).toThrow();
    expect(() =>
      wire({ ...common, action: 'set-expression', expression: 'happy', expressionWeight: 0 }),
    ).not.toThrow();
    expect(() =>
      wire({ ...common, action: 'set-expression', expression: 'happy', expressionWeight: 1.1 }),
    ).toThrow();
    expect(() => wire({ ...common, action: 'clear-gaze' })).not.toThrow();
  }
});

nativeIt('normalizes default Model command timing without dropping layer policy resets', () => {
  for (const wire of modelCommandWires()) {
    const hash = (fields: Record<string, unknown>) => nativeSaveContract(wire(fields));
    expect(hash({ fadeMs: 0, layer: 0 })).toBe(hash({}));
    expect(hash({ fadeMs: 500 })).not.toBe(hash({}));
    expect(hash({ layer: 2 })).not.toBe(hash({}));
    expect(hash({ mode: 'override' })).not.toBe(hash({}));
    expect(hash({ action: 'stop', layer: 0 })).not.toBe(hash({ action: 'stop' }));
    expect(() => wire({ action: 'stop', fadeMs: 1 })).toThrow();
    expect(() => wire({ action: 'set-layer' })).toThrow();
    expect(() => wire({ action: 'set-morph-weight', morphTarget: 'smile' })).toThrow();
    expect(() =>
      wire({ action: 'clear-morph-weight', morphTarget: 'smile', morphWeight: 0 }),
    ).toThrow();
    expect(() => wire({ action: 'set-node-visibility', node: 0, visible: false })).not.toThrow();
    expect(() =>
      wire({ action: 'set-morph-weight', morphTarget: 'smile', morphWeight: 0 }),
    ).not.toThrow();
  }
});

nativeIt('preserves absent Audio Asset loop metadata and hashes explicit markers', () => {
  const baseline = parseCompiledProjectWire(minimalGolden);
  const audio = { id: 'theme', kind: 'audio', path: 'assets/audio/theme.ogg', aliases: [] };
  const projectWith = (asset: unknown) =>
    parseCompiledProjectWire({
      ...baseline,
      resources: { ...baseline.resources, assets: [asset] },
    });
  const plain = projectWith(audio);
  expect(plain.resources.assets[0]).toEqual(audio);
  const marked = projectWith({ ...audio, audioLoop: { startMs: 125, endMs: 1500 } });
  expect(marked.resources.assets[0]).toEqual({
    ...audio,
    audioLoop: { startMs: 125, endMs: 1500 },
  });
  // The native compiler projects these exact normalized wires to the same hashes.
  expect(nativeSaveContract(plain)).toBe('sc2:6b1ba5dd4481208b48e97dededc444ef');
  expect(nativeSaveContract(marked)).toBe('sc2:5bb32acbd5c6f9b5092de37be97d98c9');
  expect(() =>
    projectWith({ ...audio, kind: 'video', audioLoop: { startMs: 125, endMs: 1500 } }),
  ).toThrow();
  expect(() => projectWith({ ...audio, audioLoop: { startMs: 1500, endMs: 1500 } })).toThrow();
});

const spatialBindings = {
  // Captured before the field rename. Same fixture and oracle in
  // native_disk_project_validation_tests.cpp.
  'sc2:f298de3ea861a0702d71186ef23d1b54': null,
  'sc2:9fe09321ebd02f0ffaa684912a7ed3ab': { kind: 'scene-actor', slotId: 'hero-slot' },
  'sc2:ea3c1137247717f9703af4e758f61a6d': {
    kind: 'room-anchor',
    room: { kind: 'room', id: 'start' },
    anchorId: 'door',
  },
};

function spatialBindingWire(fields: Record<string, unknown>) {
  const wire = structuredClone(sceneGolden);
  Object.assign(wire.definitions.scenes[1]!.program.events[6]!.instruction, fields);
  return wire;
}

it('accepts only the current Audio Spatial Binding shape', () => {
  for (const spatialBinding of Object.values(spatialBindings))
    expect(
      parseCompiledProjectWire(spatialBindingWire({ spatialBinding })).definitions.scenes[1]!
        .program.events[6]!.instruction,
    ).toMatchObject({ kind: 'audio-cue', spatialBinding });
  const { 'sc2:9fe09321ebd02f0ffaa684912a7ed3ab': actor } = spatialBindings;
  for (const fields of [
    { panSource: null },
    { panSource: actor, spatialBinding: undefined },
    { spatialBinding: { ...actor, anchorId: 'door' } },
    { spatialBinding: { ...actor, kind: 'stage-node' } },
    { spatialBinding: { ...actor, sampling: 'follow' } },
  ])
    expect(compiledProjectWireSchema.safeParse(spatialBindingWire(fields)).success).toBe(false);
});

it('checks spatial settings against the cue mode, pan and purpose', () => {
  const node = {
    kind: 'stage-node',
    slotId: 'main',
    address: { compositionInstances: [], terminal: ['shelf', 'radio'] },
  };
  const attenuation = { model: 'linear', maxDistance: 40 };
  const cone = { innerDegrees: 60, outerDegrees: 120 };
  const cases: [boolean, Record<string, unknown>][] = [
    [true, { spatialBinding: { ...node, attenuation, cone } }],
    [
      true,
      {
        spatialBinding: {
          kind: 'character-presentation',
          actor: { kind: 'character', character: { kind: 'character', id: 'hero' } },
          mode: 'pan',
        },
      },
    ],
    [false, { spatialBinding: { ...node, mode: 'pan', cone } }],
    [false, { spatialBinding: { ...node, mode: 'spatial' }, pan: 0.5 }],
    [false, { spatialBinding: { ...node, attenuation: { ...attenuation, minDistance: 50 } } }],
    [false, { spatialBinding: { ...node, cone: { ...cone, innerDegrees: 200 } } }],
    [false, { spatialBinding: { ...node, owner: 'room' } }],
    [
      false,
      { spatialBinding: { ...node, address: { ...node.address, compositionInstances: [['a']] } } },
    ],
    [false, { spatialBinding: node, purpose: 'ui-sound' }],
  ];
  for (const [valid, fields] of cases) {
    const wire = spatialBindingWire({ purpose: 'sound-effect', pan: 0, ...fields });
    expect(compiledProjectWireSchema.safeParse(wire).success, JSON.stringify(fields)).toBe(valid);
  }
});

nativeIt('preserves pre-cutover identities for Audio Spatial Bindings', () => {
  for (const [expected, spatialBinding] of Object.entries(spatialBindings))
    expect(
      nativeSaveContract(parseCompiledProjectWire(spatialBindingWire({ spatialBinding }))),
    ).toBe(expected);
});

it('round-trips optional Scene audio timing and rejects mismatched policies', () => {
  const wire = structuredClone(sceneGolden);
  const event = wire.definitions.scenes[1]!.program.events[6]!.instruction;
  expect(event.kind).toBe('audio-cue');
  Object.assign(event, {
    startMs: 125,
    speaker: { kind: 'character', id: 'hero' },
    speechSync: false,
    duck: false,
  });
  expect(compiledProjectWireSchema.safeParse(wire).success).toBe(true);
  expect(
    JSON.parse(serializeCompiledProjectWire(parseCompiledProjectWire(wire))).definitions.scenes[1]
      .program.events[6].instruction,
  ).toMatchObject({
    startMs: 125,
    speaker: { kind: 'character', id: 'hero' },
    speechSync: false,
    duck: false,
  });
  Object.assign(event, { loopRange: 'full' });
  expect(compiledProjectWireSchema.safeParse(wire).success).toBe(false);
  Object.assign(event, { purpose: 'music' });
  expect(compiledProjectWireSchema.safeParse(wire).success).toBe(false);
  Reflect.deleteProperty(event, 'speaker');
  Reflect.deleteProperty(event, 'speechSync');
  Reflect.deleteProperty(event, 'duck');
  Object.assign(event, {
    lifetime: 'desired-loop',
    purpose: 'music',
    instanceId: 'theme',
    waitForCompletion: false,
    loopRange: { startMs: 500, endMs: 1500 },
  });
  const parsed = parseCompiledProjectWire(wire);
  expect(
    JSON.parse(serializeCompiledProjectWire(parsed)).definitions.scenes[1].program.events[6]
      .instruction,
  ).toMatchObject({ startMs: 125, loopRange: { startMs: 500, endMs: 1500 } });
  Object.assign(event, { loopRange: { startMs: 500, endMs: 500 } });
  expect(compiledProjectWireSchema.safeParse(wire).success).toBe(false);
});

it('round-trips optional Dialogue Voice startMs without permitting it on Sound Effects', () => {
  const wire = structuredClone(vocabularyGolden);
  const cues = wire.definitions.dialogues.flatMap((dialogue) =>
    dialogue.program.blocks.flatMap((block) =>
      'segments' in block
        ? (block.segments ?? []).flatMap((segment) =>
            'cues' in segment ? (segment.cues ?? []) : [],
          )
        : [],
    ),
  );
  const voice = cues.find((cue) => cue.kind === 'voice');
  const sfx = cues.find((cue) => cue.kind === 'sound-effect');
  expect(voice).toBeDefined();
  expect(sfx).toBeDefined();
  Object.assign(voice!, { startMs: 125, speechSync: false, duck: false });
  expect(compiledProjectWireSchema.safeParse(wire).success).toBe(true);
  const serialized = JSON.parse(serializeCompiledProjectWire(parseCompiledProjectWire(wire)));
  const serializedVoice =
    serialized.definitions.dialogues[0].program.blocks[0].segments[0].cues.find(
      (cue: { kind: string }) => cue.kind === 'voice',
    );
  expect(serializedVoice).toMatchObject({ startMs: 125, speechSync: false, duck: false });
  Object.assign(sfx!, { duck: false });
  expect(compiledProjectWireSchema.safeParse(wire).success).toBe(false);
  Reflect.deleteProperty(sfx!, 'duck');
  Object.assign(sfx!, { startMs: 125 });
  expect(compiledProjectWireSchema.safeParse(wire).success).toBe(false);
});

nativeIt(
  'preserves default voice ducking timing identity and validates authored timing bounds',
  () => {
    const baseline = parseCompiledProjectWire(minimalGolden);
    const withTiming = (timing: Partial<Record<'attackMs' | 'releaseMs' | 'holdMs', number>>) => ({
      ...baseline,
      settings: {
        ...baseline.settings,
        audio: {
          ...baseline.settings.audio,
          voiceDucking: { ...baseline.settings.audio.voiceDucking, ...timing },
        },
      },
    });
    expect(
      nativeSaveContract(
        parseCompiledProjectWire(
          withTiming({
            attackMs: 80,
            holdMs: 100,
            releaseMs: 350,
          }),
        ),
      ),
    ).toBe(nativeSaveContract(baseline));
    expect(
      nativeSaveContract(
        parseCompiledProjectWire(
          withTiming({
            attackMs: 0,
            holdMs: 0,
            releaseMs: 10000,
          }),
        ),
      ),
    ).not.toBe(nativeSaveContract(baseline));
    for (const timing of [
      { attackMs: -1 },
      { holdMs: 5001 },
      { releaseMs: 10001 },
      { attackMs: 1.5 },
    ]) {
      expect(compiledProjectWireSchema.safeParse(withTiming(timing)).success).toBe(false);
    }
  },
);

nativeIt('preserves the Save Contract when only rollback policy changes', () => {
  const baseline = parseCompiledProjectWire(minimalGolden);
  const rollback = { enabled: false, maxSteps: 20, allowAcrossChoices: false };
  const project = parseCompiledProjectWire({
    ...baseline,
    settings: { ...baseline.settings, rollback },
  });
  expect(project.settings.rollback).toEqual(rollback);
  expect(nativeSaveContract(project)).toBe(nativeSaveContract(baseline));
  expect(
    compiledProjectWireSchema.safeParse({
      ...project,
      settings: { ...project.settings, rollback: { maxSteps: 1001 } },
    }).success,
  ).toBe(false);
});

nativeIt(
  'normalizes layered Character kind and blink defaults but retains random ranges in sc2',
  () => {
    const fixture = sceneGolden;
    const character = fixture.definitions.characters[0]!;
    const profile = character.profiles[0]!;
    const withBlink = (options: Record<string, unknown>, kind?: string) =>
      parseCompiledProjectWire({
        ...fixture,
        definitions: {
          ...fixture.definitions,
          characters: [
            {
              ...character,
              profiles: [
                {
                  ...profile,
                  ...(kind ? { kind } : {}),
                  animationClips: [
                    {
                      id: 'blink',
                      clock: 'gameplay',
                      frames: [{ durationMs: 100, layers: [{ layerId: 'body', visible: true }] }],
                    },
                  ],
                  automaticAnimations: {
                    blink: { clipId: 'blink', role: 'body', ...options },
                    speaking: null,
                  },
                },
              ],
            },
          ],
        },
      });
    const baseline = nativeSaveContract(withBlink({ intervalMs: 3000 }));
    expect(
      nativeSaveContract(withBlink({ mode: 'interval', intervalMs: 3000 }, 'layered-2d')),
    ).toBe(baseline);
    const random = { mode: 'random-range', minIntervalMs: 1000, maxIntervalMs: 3000 };
    const randomHash = nativeSaveContract(withBlink(random));
    expect(randomHash).not.toBe(baseline);
    expect(nativeSaveContract(withBlink({ ...random, doubleBlinkChance: 0 }))).toBe(randomHash);
    expect(nativeSaveContract(withBlink({ ...random, doubleBlinkChance: 0.25 }))).not.toBe(
      randomHash,
    );
    expect(() => withBlink({ ...random, maxIntervalMs: 500 })).toThrow();
  },
);

nativeIt('retains model Character profile targets and normalizes sparse automatic defaults', () => {
  const character = sceneGolden.definitions.characters[0]!;
  const model = {
    kind: 'model-3d',
    id: 'world',
    asset: { kind: 'asset', id: 'hero-model' },
    defaultPoseId: 'idle',
    poses: [{ id: 'idle', clip: 'Idle', morphWeights: { smile: 0.4 } }],
    layerMasks: { face: ['Head'] },
  };
  const wire = (blink: Record<string, unknown>, speaking: Record<string, unknown>) =>
    parseCompiledProjectWire({
      ...sceneGolden,
      definitions: {
        ...sceneGolden.definitions,
        characters: [
          {
            ...character,
            profiles: [
              ...character.profiles,
              { ...model, automaticAnimations: { blink, speaking } },
            ],
          },
        ],
      },
    });
  const blink = { intervalMs: 3000, morphWeights: { eye: 1 } };
  const speaking = { morphWeights: { jaw: 1 } };
  const baseline = wire(blink, speaking);
  expect(baseline.definitions.characters[0]!.profiles.at(-1)).toMatchObject(model);
  const hash = nativeSaveContract(baseline);
  expect(
    nativeSaveContract(
      wire({ ...blink, mode: 'interval' }, { ...speaking, syncMode: 'auto', voiceThreshold: 0.04 }),
    ),
  ).toBe(hash);
  expect(
    nativeSaveContract(
      wire(
        {
          ...blink,
          blinkOnGazeShift: false,
          gazeShiftThresholdDeg: 20,
          gazeShiftCooldownMs: 400,
        },
        speaking,
      ),
    ),
  ).toBe(hash);
  expect(nativeSaveContract(wire({ ...blink, blinkOnGazeShift: true }, speaking))).not.toBe(hash);
  expect(nativeSaveContract(wire(blink, { ...speaking, syncMode: 'voice' }))).not.toBe(hash);
  expect(() => wire({ ...blink, clip: 'Blink' }, speaking)).toThrow();
  expect(() => wire({ ...blink, gazeShiftThresholdDeg: 0 }, speaking)).toThrow();
  expect(() => wire({ ...blink, gazeShiftThresholdDeg: 181 }, speaking)).toThrow();
});

nativeIt('normalizes default Model Character semantic-axis policies in sc2', () => {
  const document = structuredClone(sceneGolden);
  const character = document.definitions.characters[0]!;
  const makeWire = (explicit: boolean, nondefault = false) =>
    parseCompiledProjectWire({
      ...document,
      definitions: {
        ...document.definitions,
        characters: [
          {
            ...character,
            profiles: [
              ...character.profiles,
              {
                id: 'world',
                kind: 'model-3d',
                asset: { kind: 'asset', id: 'hero-model' },
                defaultPoseId: 'idle',
                ...(explicit
                  ? {
                      ik: [],
                      springWind: [0, 0, 0],
                      expressionSmoothing: { mode: 'smooth-damp', smoothTimeMs: 120 },
                      autoMouthMask: nondefault ? false : true,
                    }
                  : {}),
                ...(nondefault ? { mouthMorphs: [] } : {}),
                poses: [
                  {
                    id: 'idle',
                    nodeOverrides: {
                      Head: { position: [0, 1, 0], ...(explicit ? { mode: 'replace' } : {}) },
                    },
                  },
                ],
              },
            ],
            expressions: [
              {
                ...character.expressions[0]!,
                profiles: [
                  ...character.expressions[0]!.profiles,
                  {
                    profileId: 'world',
                    clip: 'Smile',
                    ...(explicit ? { expressionWeights: {} } : {}),
                    ...(nondefault ? { fadeMs: 0 } : {}),
                    ...(explicit ? { blinkPolicy: nondefault ? 'block' : 'inherit' } : {}),
                    ...(explicit ? { mouthPolicy: nondefault ? 'blend' : 'override' } : {}),
                  },
                ],
              },
            ],
            gestures: [
              {
                id: 'wave',
                profiles: [
                  {
                    profileId: 'world',
                    clip: 'Wave',
                    cues: [],
                    ...(explicit ? { fadeInMs: 0, fadeOutMs: 0 } : {}),
                  },
                ],
              },
            ],
            idles: [
              {
                id: 'idle',
                kind: 'bob',
                amplitude: 0,
                periodMs: 1000,
                clock: 'gameplay',
                profiles: [
                  {
                    profileId: 'world',
                    clip: 'Idle',
                    ...(explicit ? { mode: 'override', weight: 1 } : {}),
                  },
                ],
              },
            ],
          },
        ],
      },
    });
  const hash = nativeSaveContract(makeWire(false));
  expect(nativeSaveContract(makeWire(true))).toBe(hash);
  expect(nativeSaveContract(makeWire(true, true))).not.toBe(hash);
});

nativeIt('normalizes automatic speaking defaults but retains authored nondefaults in sc2', () => {
  const fixture = sceneGolden;
  const profile = fixture.definitions.characters[0]!.profiles[0]!;
  const withSpeaking = (options: Record<string, unknown>) =>
    parseCompiledProjectWire({
      ...fixture,
      definitions: {
        ...fixture.definitions,
        characters: [
          {
            ...fixture.definitions.characters[0],
            profiles: [
              {
                ...profile,
                animationClips: [
                  {
                    id: 'talk',
                    clock: 'gameplay',
                    frames: [{ durationMs: 100, layers: [{ layerId: 'body', visible: true }] }],
                  },
                ],
                automaticAnimations: {
                  blink: null,
                  speaking: { clipId: 'talk', role: 'body', ...options },
                },
              },
            ],
          },
        ],
      },
    });
  const baseline = nativeSaveContract(withSpeaking({}));
  expect(baseline).toBe('sc2:45125e134c371ed112734043fdb402a5');
  expect(nativeSaveContract(withSpeaking({ syncMode: 'auto', voiceThreshold: 0.04 }))).toBe(
    baseline,
  );
  expect(nativeSaveContract(withSpeaking({ syncMode: 'voice' }))).not.toBe(baseline);
  expect(nativeSaveContract(withSpeaking({ voiceThreshold: 0.1 }))).not.toBe(baseline);
  expect(() => withSpeaking({ voiceThreshold: 0.004 })).toThrow();
  const withTiming = (options: Record<string, unknown>) => {
    const wire = withSpeaking(options);
    const cue = wire.definitions.scenes[1]!.program.events[6]!.instruction;
    Object.assign(cue, {
      startMs: 125,
      speaker: { kind: 'character', id: 'hero' },
      speechSync: false,
    });
    return nativeSaveContract(parseCompiledProjectWire(wire));
  };
  expect(withTiming({})).toBe('sc2:5924c560d1625df611312b70a7c329aa');
  expect(withTiming({ syncMode: 'auto', voiceThreshold: 0.04 })).toBe(withTiming({}));
  expect(withTiming({ syncMode: 'voice' })).toBe('sc2:6df3a394f2f00d6e8e5ae6c4ad2762c2');
});

nativeIt('keeps compiled profile declarations independent of the Save Contract', () => {
  const baseline = parseCompiledProjectWire(minimalGolden);
  const project = parseCompiledProjectWire({
    ...baseline,
    profiles: { allowMultiple: false },
    unlocks: { ending: { kind: 'ending' } },
    profileProperties: {
      count: { type: 'integer', nullable: false, hasDefault: true, defaultValue: 0 },
    },
  });
  expect(project.profiles?.allowMultiple).toBe(false);
  expect(project.unlocks?.ending?.kind).toBe('ending');
  expect(nativeSaveContract(project)).toBe(nativeSaveContract(baseline));
  expect(
    compiledProjectWireSchema.safeParse({
      ...project,
      unlocks: { ending: { kind: 'invalid' } },
    }).success,
  ).toBe(false);
  expect(
    compiledProjectWireSchema.safeParse({
      ...project,
      profileProperties: {
        count: { type: 'integer', nullable: false, hasDefault: false, defaultValue: null },
      },
    }).success,
  ).toBe(false);
});

it('admits compiled inline Stages only through their exact Room-owned slot', () => {
  const baseline = representativeWireFixture();
  const room = baseline.definitions.rooms[0]!.id;
  const stageId = `room:${room}:foreground`;
  const stage = { id: stageId, space: 'canvas-2d' as const, nodes: [] };
  const mount = { slotId: 'foreground', stage: { kind: 'stage' as const, id: stageId } };
  const project = { ...baseline, stages: [stage], roomStageMounts: { [room]: [mount] } };
  expect(compiledProjectWireSchema.safeParse(project).success).toBe(true);
  for (const invalid of [
    { ...project, roomStageMounts: {} },
    { ...project, roomStageMounts: { [room]: [{ ...mount, slotId: 'other' }] } },
    { ...project, roomStageMounts: { other: [mount] } },
    { ...project, roomStageMounts: { [room]: [mount, mount] } },
    { ...project, stages: [] },
    { ...project, stages: [{ ...stage, continuity: 'continuous' }] },
    { ...project, stages: [{ ...stage, id: `${stageId}:extra` }] },
  ]) {
    expect(compiledProjectWireSchema.safeParse(invalid).success).toBe(false);
  }
});

nativeIt(
  'admits and hashes a compiled Stage Controller without changing the neutral baseline',
  () => {
    const baseline = parseCompiledProjectWire(representativeWireFixture());
    const stage = { id: 'controller-stage', space: 'canvas-2d' as const, nodes: [{ id: 'root' }] };
    const neutral = parseCompiledProjectWire({ ...baseline, stages: [stage] });
    const controller = {
      script: baseline.bootstrapModule,
      fixedStepMs: 16,
      inferredDependencies: { assets: [{ kind: 'asset' as const, id: 'sprite' }] },
      requiresSpatial3D: true,
      activityContract: { outcomes: { done: { payload: { type: 'integer' as const } } } },
    };
    const wire = { ...baseline, stages: [{ ...stage, nodes: [{ id: 'root', controller }] }] };
    const admitted = parseCompiledProjectWire(wire);
    expect(nativeSaveContract(admitted)).not.toBe(nativeSaveContract(neutral));
    expect(nativeSaveContract(parseCompiledProjectWire({ ...baseline, stages: [stage] }))).toBe(
      nativeSaveContract(neutral),
    );
    expect(
      compiledProjectWireSchema.safeParse({
        ...wire,
        compositions: [{ id: 'bad', nodes: [{ id: 'root', controller }] }],
      }).success,
    ).toBe(false);
  },
);

nativeIt('isolates Room Archetype Stage ownership and hashes its mount configuration', () => {
  const baseline = representativeWireFixture();
  const { id: _roomId, ...configuration } = baseline.definitions.rooms[0]!;
  const stageId = 'archetype:foyer:default';
  const mount = { slotId: 'default', stage: { kind: 'stage', id: stageId } };
  const project = {
    ...baseline,
    archetypes: [{ id: 'foyer', instanceKind: 'room', configuration }],
    stages: [{ id: stageId, space: 'canvas-2d', nodes: [] }],
    roomArchetypeStageMounts: { foyer: [mount] },
  };
  const admitted = parseCompiledProjectWire(project);
  expect(compiledProjectWireSchema.safeParse(project).success).toBe(true);
  expect(nativeSaveContract(admitted)).not.toBe(
    nativeSaveContract(
      parseCompiledProjectWire({
        ...project,
        stages: [],
        roomArchetypeStageMounts: { foyer: [] },
      }),
    ),
  );
  for (const invalid of [
    { ...project, roomArchetypeStageMounts: {} },
    { ...project, roomArchetypeStageMounts: { other: [mount] } },
    { ...project, roomStageMounts: { foyer: [mount] } },
    { ...project, roomArchetypeStageMounts: { foyer: [mount, mount] } },
    { ...project, stages: [{ ...project.stages[0], continuity: 'continuous' }] },
  ])
    expect(compiledProjectWireSchema.safeParse(invalid).success).toBe(false);
});

nativeIt(
  'hashes Session Stage mounts without changing the contract of projects without them',
  () => {
    const baseline = parseCompiledProjectWire({
      ...representativeWireFixture(),
      stages: [{ id: 'compass', space: 'canvas-2d', nodes: [] }],
    });
    const hash = nativeSaveContract(baseline);
    expect(nativeSaveContract({ ...baseline, sessionStages: [] })).toBe(hash);
    const mount = {
      slotId: 'compass',
      stage: { kind: 'stage' as const, id: 'compass' },
      bounds: { x: 0.75, y: 0, width: 0.25, height: 0.25 },
      order: 2,
      admitsInput: false,
    };
    const mounted = parseCompiledProjectWire({ ...baseline, sessionStages: [mount] });
    expect(nativeSaveContract(mounted)).not.toBe(hash);
    for (const sessionStages of [
      [mount, mount],
      [{ ...mount, stage: { kind: 'stage', id: 'missing' } }],
      [{ ...mount, bounds: { ...mount.bounds, width: 0.5 } }],
      [{ ...mount, duringModalActivity: 'invalid' }],
    ])
      expect(compiledProjectWireSchema.safeParse({ ...baseline, sessionStages }).success).toBe(
        false,
      );
  },
);

nativeIt('hashes authored motion tracks and omits empty motion collections', () => {
  const baseline = parseCompiledProjectWire(representativeWireFixture());
  const hash = nativeSaveContract(baseline);
  expect(nativeSaveContract({ ...baseline, motionTracks: [] })).toBe(hash);
  const track = {
    id: 'bob',
    durationMs: 1000,
    loop: 'ping-pong',
    root: {
      type: 'keyframes',
      durationMs: 1000,
      target: 'self',
      property: 'position',
      frames: [
        { timeMs: 0, value: [0, 0, 0] },
        { timeMs: 1000, value: [0, 4, 0] },
      ],
    },
  };
  const project = parseCompiledProjectWire({ ...baseline, motionTracks: [track] });
  expect(nativeSaveContract(project)).not.toBe(hash);
  expect(
    compiledProjectWireSchema.safeParse({
      ...baseline,
      motionTracks: [{ ...track, playbackRate: 0 }],
    }).success,
  ).toBe(false);
  const stage = { id: 'stage', space: 'canvas-2d' as const, nodes: [{ id: 'body' }] };
  expect(nativeSaveContract({ ...baseline, stages: [{ ...stage, motionTracks: [] }] })).toBe(
    nativeSaveContract({ ...baseline, stages: [stage] }),
  );
});

nativeIt('hashes pinned Drop Surface coverage and depth bytes, but not unrelated images', () => {
  const fixture = representativeWireFixture();
  const image = fixture.resources.assets[0]!;
  const project = parseCompiledProjectWire({
    ...fixture,
    resources: {
      ...fixture.resources,
      assets: [
        image,
        { ...image, id: 'coverage', path: 'images/coverage.png', aliases: [] },
        { ...image, id: 'depth', path: 'images/depth.png', aliases: [] },
      ],
    },
    stages: [
      {
        id: 'stage',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'parent',
            children: [
              {
                id: 'surface',
                dropSurface: {
                  kind: 'canvas-region',
                  bounds: { x: 0, y: 0, width: 10, height: 10 },
                  mask: { kind: 'asset', id: 'coverage' },
                  depthMask: { image: { kind: 'asset', id: 'depth' }, minScale: 1, maxScale: 2 },
                },
              },
            ],
          },
        ],
      },
    ],
  });
  const revision = (digit: string) => `xxh3-128:${digit.repeat(32)}`;
  const revisions = {
    'images/coverage.png': revision('1'),
    'images/depth.png': revision('2'),
    'images/foyer.png': revision('3'),
  };
  const contract = nativeSaveContract(project, revisions);
  expect(
    nativeSaveContract(project, {
      ...revisions,
      'images/coverage.png': revision('4'),
    }),
  ).not.toBe(contract);
  expect(
    nativeSaveContract(project, {
      ...revisions,
      'images/depth.png': revision('4'),
    }),
  ).not.toBe(contract);
  expect(
    nativeSaveContract(project, {
      ...revisions,
      'images/foyer.png': revision('4'),
    }),
  ).toBe(contract);
  expect(() => nativeSaveContract(project, {})).toThrow(/pinned source revision/);
});

it('accepts Stage Text in both spaces and rejects dynamic script sources and invalid reveal', () => {
  const baseline = parseCompiledProjectWire(representativeWireFixture());
  const text = {
    content: { markup: 'active-text', source: { kind: 'inline', text: '[b]Title[/b]' } },
    bounds: { x: 0, y: 0, width: 320, height: 80 },
    reveal: 0.5,
    revealFeatherGlyphs: 2,
    pixelsPerMeter: 100,
  };
  const withText = (space: string, attachment: unknown) => ({
    ...baseline,
    stages: [{ id: 'stage', space, nodes: [{ id: 'title', text: attachment }] }],
  });
  for (const space of ['canvas-2d', 'world-3d']) {
    expect(compiledProjectWireSchema.safeParse(withText(space, text)).success).toBe(true);
  }
  expect(
    compiledProjectWireSchema.safeParse(withText('canvas-2d', { ...text, reveal: 1.1 })).success,
  ).toBe(false);
  expect(
    compiledProjectWireSchema.safeParse(withText('world-3d', { ...text, pixelsPerMeter: 0 }))
      .success,
  ).toBe(false);
  expect(
    compiledProjectWireSchema.safeParse(
      withText('canvas-2d', {
        ...text,
        content: { markup: 'plain', source: { kind: 'lua-expression', expression: 'return 1' } },
      }),
    ).success,
  ).toBe(false);
});

nativeIt('hashes non-empty Composition contracts and omits empty contracts', () => {
  const baseline = parseCompiledProjectWire({
    ...representativeWireFixture(),
    compositions: [{ id: 'component', nodes: [{ id: 'body' }] }],
  });
  const hash = nativeSaveContract(baseline);
  expect(
    nativeSaveContract(
      parseCompiledProjectWire({
        ...baseline,
        compositions: [{ ...baseline.compositions![0], inputs: {}, signals: {} }],
      }),
    ),
  ).toBe(hash);
  expect(
    nativeSaveContract(
      parseCompiledProjectWire({
        ...baseline,
        compositions: [
          {
            ...baseline.compositions![0],
            inputs: { shown: { type: 'boolean', default: true } },
            signals: { clicked: { shown: { type: 'boolean' } } },
          },
        ],
      }),
    ),
  ).not.toBe(hash);
});

it('limits compiled Material integers to the exactly representable Shader range', () => {
  const parameter = (value: number) => ({
    name: 'u_index',
    type: 'int' as const,
    source: { kind: 'literal' as const, value: { type: 'int' as const, value } },
  });

  expect(
    compiledMaterialApplicationParameterOverrideSchema.safeParse(parameter(-16_777_216)).success,
  ).toBe(true);
  expect(
    compiledMaterialApplicationParameterOverrideSchema.safeParse(parameter(16_777_216)).success,
  ).toBe(true);
  expect(
    compiledMaterialApplicationParameterOverrideSchema.safeParse(parameter(-16_777_217)).success,
  ).toBe(false);
  expect(
    compiledMaterialApplicationParameterOverrideSchema.safeParse(parameter(16_777_217)).success,
  ).toBe(false);
});

nativeIt('hashes Text Style domain membership but not ordering', () => {
  const withDomain = (allowedStyles: string[]) =>
    parseCompiledProjectWire({
      ...representativeWireFixture(),
      compositions: [
        {
          id: 'caption',
          nodes: [],
          inputs: {
            style: {
              type: 'text-style',
              allowedStyles,
              default: { kind: 'text-style', id: 'normal' },
            },
          },
        },
      ],
    });
  const baseline = withDomain(['normal', 'accent']);
  const hash = nativeSaveContract(baseline);
  expect(nativeSaveContract(withDomain(['accent', 'normal']))).toBe(hash);
  expect(nativeSaveContract(withDomain(['normal']))).not.toBe(hash);
});

function representativeWireFixture() {
  return {
    schema: 'noveltea.compiled.project',
    schemaVersion: 1,
    saveContract: 'sc2:0123456789abcdef0123456789abcdef',
    project: {
      id: 'wire-demo',
      name: 'Wire Demo',
      version: '1.0.0',
      author: 'NovelTea',
      description: 'A decoder fixture.',
    },
    settings: {
      display: {
        referenceResolution: { width: 1920, height: 1080 },
        worldRasterPolicy: 'capped',
        barColor: '#000000',
      },
      accessibility: {
        uiScale: { enabled: true, minimum: 1, maximum: 2 },
        textScale: { enabled: true, minimum: 1, maximum: 2 },
      },
      cursors: {
        defaults: {
          default: { kind: 'system', cursor: 'default' },
          pointer: { kind: 'system', cursor: 'pointer' },
          hotspot: { kind: 'inherit', semantic: 'pointer' },
        },
        named: [],
      },
      audio: {
        purposes: {
          music: { volume: 1, muted: false },
          ambience: { volume: 1, muted: false },
          voice: { volume: 1, muted: false },
          'sound-effect': { volume: 1, muted: false },
          'ui-sound': { volume: 1, muted: false },
        },
        voiceDucking: { enabled: false, musicGain: 0.5, ambienceGain: 0.5 },
      },
      inventory: { playerInventory: 'player', defaultLayout: null },
      interaction: { defaultVerbMenuLayout: null },
      titleScreen: {
        titleImage: null,
        showProjectTitle: true,
        showAuthor: false,
        subtitle: { markup: 'plain', source: { kind: 'message', id: 2 } },
        startLabel: { markup: 'plain', source: { kind: 'message', id: 1 } },
      },
      systemLayouts: [{ role: 'game-hud', layout: { kind: 'layout', id: 'hud' } }],
      roomNavigationTransition: { kind: 'cut', durationMs: 0, color: null, skippable: true },
    },
    bootstrapModule: { kind: 'script', id: 'bootstrap' },
    entrypoint: { kind: 'room', room: { kind: 'room', id: 'foyer' } },
    roomStageMounts: { foyer: [] },
    properties: [
      {
        id: 'mood',
        label: 'Mood',
        description: 'The current mood.',
        type: 'enum',
        nullable: false,
        enumValues: ['calm', 'tense'],
        owner: { kind: 'room', room: { kind: 'room', id: 'foyer' } },
        scope: 'identity',
      },
      {
        id: 'visited',
        label: 'Visited',
        description: '',
        type: 'boolean',
        nullable: false,
        defaultValue: false,
        enumValues: [],
        scope: 'global',
      },
    ],
    traits: [],
    archetypes: [],
    inventories: [{ id: 'player', label: 'Player Inventory' }],
    localization: {
      sourceLocale: 'en',
      defaultLocale: 'en',
      locales: [
        {
          locale: 'en',
          parentLocale: null,
          supported: true,
          nativeName: 'English',
          displayName: 'English',
          rightToLeft: false,
          fontStack: [],
          pluralCategories: ['one', 'other'],
          pluralRules: [
            {
              category: 'one',
              alternatives: [
                [
                  {
                    operand: 'i',
                    modulo: null,
                    negated: false,
                    ranges: [{ minimum: 1, maximum: 1 }],
                  },
                  {
                    operand: 'v',
                    modulo: null,
                    negated: false,
                    ranges: [{ minimum: 0, maximum: 0 }],
                  },
                ],
              ],
            },
          ],
          numberFormat: {
            decimalSeparator: '.',
            groupSeparator: ',',
            primaryGroupSize: 3,
            secondaryGroupSize: 3,
            digits: ['0', '1', '2', '3', '4', '5', '6', '7', '8', '9'],
          },
        },
      ],
      catalogs: [
        {
          locale: 'en',
          entries: [
            { messageId: 0, value: 'Foyer' },
            { messageId: 1, value: 'Start' },
            { messageId: 2, value: '' },
          ],
        },
      ],
    },
    resources: {
      assets: [
        {
          id: 'foyer-image',
          kind: 'image',
          path: 'images/foyer.png',
          aliases: ['foyer.background'],
          sampling: 'linear',
          width: 1920,
          height: 1080,
        },
      ],
      layouts: [
        {
          id: 'hud',
          kind: 'document',
          target: 'default-ui',
          rml: { kind: 'inline', text: '<rml><body/></rml>' },
          rcss: { kind: 'inline', text: '' },
          lua: { kind: 'inline', text: '' },
          script: { enabled: false, namespace: null },
          scalePolicy: { ui: 'inherit', text: 'inherit' },
          mount: { defaultParent: null, scopedStyles: true },
          dependencies: {
            images: [],
            fonts: [],
            stylesheets: [],
            materials: [],
            scripts: [],
            data: [],
          },
        },
      ],
      materialInterfaces: [],
      scripts: [{ id: 'bootstrap', source: { kind: 'inline-lua', source: 'return {}' } }],
    },
    definitions: {
      characters: [
        {
          id: 'hero',
          traits: [],
          propertyAssignments: [],
          properties: [],
          displayName: { markup: 'plain', source: { kind: 'message', id: 0 } },
          dialogue: { name: 'Hero', nameColor: null, textColor: null, styleClass: '' },
          defaults: {
            profileId: 'stage',
            expressionId: 'neutral',
            appearanceId: null,
          },
          profiles: [
            {
              id: 'stage',
              layers: [{ id: 'body', role: 'body' }],
              defaultPoseId: 'default',
              animationClips: [],
              automaticAnimations: { blink: null, speaking: null },
              poses: [
                {
                  id: 'default',
                  layers: [
                    {
                      layerId: 'body',
                      visual: null,
                      material: null,
                      offset: { x: 0, y: 0 },
                      scale: 1,
                      anchor: { x: 0.5, y: 1 },
                      visible: true,
                    },
                  ],
                },
              ],
            },
          ],
          expressions: [{ id: 'neutral', profiles: [] }],
          appearances: [],
          gestures: [],
          inventories: [{ id: 'pockets', label: 'Pockets' }],
          initialWorldState: {
            location: { kind: 'room', room: { kind: 'room', id: 'foyer' } },
            enabled: true,
            visible: true,
          },
        },
      ],
      rooms: [
        {
          id: 'foyer',
          traits: [],
          propertyAssignments: [{ propertyId: 'mood', value: 'calm' }],
          properties: [],
          displayName: { markup: 'plain', source: { kind: 'message', id: 0 } },
          description: { markup: 'plain', source: { kind: 'message', id: 0 } },
          scriptHooks: [],
          exits: [],
          features: [],
          lifecycle: {
            canEnter: { kind: 'always' },
            canLeave: { kind: 'always' },
            beforeEnter: [],
            afterEnter: [],
            beforeLeave: [],
            afterLeave: [],
            onEnterRejected: [],
            onLeaveRejected: [],
          },
        },
      ],
      interactables: [
        {
          id: 'key',
          traits: [],
          propertyAssignments: [],
          displayName: { markup: 'plain', source: { kind: 'message', id: 0 } },
          stackable: false,
          stackLimit: null,
          properties: [],
          features: [],
          inventories: [{ id: 'compartment', label: 'Compartment' }],
          presentation: {
            visual: null,
            material: null,
            cursor: null,
            inputRegions: [],
          },
        },
      ],
      verbs: [
        {
          id: 'look',
          slots: [],
          bindingOrder: [],
          offers: [],
          actionText: { markup: 'plain', source: { kind: 'inline', text: 'Look' } },
          completedCommandText: { markup: 'plain', source: { kind: 'inline', text: 'Look' } },
          availability: { kind: 'always' },
          defaultProgram: {
            instructions: [],
            completion: { kind: 'return' },
            outcome: 'unhandled',
          },
        },
      ],
      interactions: [
        {
          id: 'look-key',
          rules: [
            {
              id: 'look-key-rule',
              verb: { kind: 'verb', id: 'look' },
              slots: [],
              offer: null,
              guard: { kind: 'always' },
              priority: 0,
              program: {
                instructions: [
                  {
                    id: 'notify-key',
                    kind: 'notify',
                    message: { markup: 'plain', source: { kind: 'inline', text: 'A key.' } },
                  },
                ],
                completion: { kind: 'return' },
                outcome: 'handled',
              },
            },
          ],
        },
      ],
      scenes: [
        {
          id: 'opening',
          displayName: { markup: 'plain', source: { kind: 'message', id: 0 } },
          stage: {
            kind: 'blank',
            background: { asset: null, material: null, color: '#000000', fit: 'cover' },
            layout: null,
          },
          inputs: [],
          outcomes: [],
          terminal: { kind: 'complete-game' },
          program: {
            events: [
              {
                id: 'wait-for-input',
                timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
                completionDependencies: [],
                instruction: { id: 'wait-for-input', kind: 'wait-input', skippable: true },
              },
            ],
          },
        },
      ],
      dialogues: [
        {
          id: 'intro',
          displayName: { markup: 'plain', source: { kind: 'message', id: 0 } },
          defaultSpeaker: { kind: 'character', id: 'hero' },
          stageSlots: [],
          mediaSlots: [],
          settings: { showDisabledChoices: true, logMode: 'everything' },
          completion: { kind: 'end' },
          program: {
            entryBlockId: 'start',
            blocks: [
              {
                id: 'start',
                kind: 'sequence',
                defaultSpeaker: null,
                segments: [
                  {
                    id: 'line-1',
                    kind: 'line',
                    speaker: null,
                    text: { markup: 'active-text', source: { kind: 'inline', text: 'Hello' } },
                    cues: [],
                    effects: [],
                    showOnce: false,
                    logged: true,
                    autosaveSafePoint: true,
                  },
                ],
              },
            ],
            edges: [],
          },
        },
      ],
      maps: [
        {
          id: 'house-map',
          presentation: { title: null, background: null, layout: null, initialMode: 'full-map' },
          locations: [
            {
              id: 'foyer-location',
              room: { kind: 'room', id: 'foyer' },
              regions: [
                {
                  points: [
                    { x: 0.1, y: 0.1 },
                    { x: 0.2, y: 0.1 },
                    { x: 0.2, y: 0.2 },
                  ],
                },
              ],
              label: null,
              icon: null,
              style: null,
              labelAnchor: null,
              connectionAnchor: null,
              visibility: { kind: 'always' },
              pickOrder: 0,
              logicalOrder: 0,
            },
          ],
          connections: [],
        },
      ],
    },
    interactableInstances: [
      {
        id: 'key',
        definition: { kind: 'interactable-definition', id: 'key' },
        location: {
          kind: 'inventory',
          inventory: { owner: { kind: 'project' }, inventoryId: 'player' },
        },
        enabled: true,
        visible: true,
        quantity: 1,
        traitAdds: [],
        traitRemoves: [],
        propertyOverrides: [],
        localProperties: [],
        featureOverrides: [],
      },
    ],
  };
}

it('limits compiled Canvas Layout orders to the native signed 32-bit range', () => {
  const fixture = {
    ...representativeWireFixture(),
    stages: [
      {
        id: 'room:foyer:default',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'hud',
            canvasLayout: {
              layout: { kind: 'layout', id: 'hud' },
              mode: 'screen',
              order: 2147483648,
            },
          },
        ],
      },
    ],
    roomStageMounts: {
      foyer: [{ slotId: 'default', stage: { kind: 'stage', id: 'room:foyer:default' } }],
    },
  };
  expect(compiledProjectWireSchema.safeParse(fixture).success).toBe(false);
  fixture.stages[0]!.nodes[0]!.canvasLayout.order = 2147483647;
  expect(compiledProjectWireSchema.safeParse(fixture).success).toBe(true);
});

it('requires explicit Stage stacks and rejects legacy-only and mixed Room definitions', () => {
  const fixture = representativeWireFixture();
  expect(compiledProjectWireSchema.safeParse(fixture).success).toBe(true);
  const { roomStageMounts: _, ...missing } = fixture;
  expect(compiledProjectWireSchema.safeParse(missing).success).toBe(false);
  for (const field of [
    'background',
    'presentationSpace',
    'anchors',
    'overlays',
    'cast',
    'interactables',
    'props',
    'environments',
    'placements',
    'hotspots',
    'fallbackInteractablePlacementId',
  ]) {
    const definitions = {
      ...fixture.definitions,
      rooms: [{ ...fixture.definitions.rooms[0], [field]: null }],
    };
    expect(compiledProjectWireSchema.safeParse({ ...fixture, definitions }).success).toBe(false);
    expect(compiledProjectWireSchema.safeParse({ ...missing, definitions }).success).toBe(false);
  }
});

describe('compiled project wire', () => {
  it('rejects the retired Save Contract prefix', () => {
    const fixture = representativeWireFixture();
    expect(
      compiledProjectWireSchema.safeParse({
        ...fixture,
        saveContract: 'sc1:0123456789abcdef0123456789abcdef',
      }).success,
    ).toBe(false);
    expect(compiledProjectWireSchema.safeParse(fixture).success).toBe(true);
  });
  it('round-trips a representative wire document for every runtime-content family', () => {
    const fixture = representativeWireFixture();
    const image = fixture.resources.assets[0]!;
    fixture.resources.assets.push({ ...image, id: 'pixel-image', sampling: 'nearest' });
    const parsed = parseCompiledProjectWire(fixture);
    const serialized = serializeCompiledProjectWire(parsed);

    expect(parseCompiledProjectWire(JSON.parse(serialized))).toEqual(parsed);
    expect(parsed.resources.assets).toEqual([
      expect.objectContaining({ id: 'foyer-image', kind: 'image', sampling: 'linear' }),
      expect.objectContaining({ id: 'pixel-image', kind: 'image', sampling: 'nearest' }),
    ]);
    expect(parsed.definitions).toMatchObject({
      characters: [{ id: 'hero' }],
      rooms: [{ id: 'foyer' }],
      interactables: [{ id: 'key' }],
      verbs: [{ id: 'look' }],
      interactions: [{ id: 'look-key' }],
      scenes: [{ id: 'opening' }],
      dialogues: [{ id: 'intro' }],
      maps: [{ id: 'house-map' }],
    });
  });

  it('rejects editor-only fields, legacy names, comments, and unknown nested fields', () => {
    const fixture = representativeWireFixture();
    expect(compiledProjectWireSchema.safeParse({ ...fixture, editor: {} }).success).toBe(false);
    expect(
      compiledProjectWireSchema.safeParse({
        ...fixture,
        categories: [],
        tags: [],
        objects: [],
        actions: [],
      }).success,
    ).toBe(false);

    const commentFixture = {
      ...representativeWireFixture(),
      definitions: {
        ...representativeWireFixture().definitions,
        scenes: [
          {
            ...representativeWireFixture().definitions.scenes[0]!,
            program: {
              instructions: [{ id: 'comment', kind: 'comment', text: 'Not runtime content.' }],
            },
          },
        ],
      },
    };
    expect(compiledProjectWireSchema.safeParse(commentFixture).success).toBe(false);

    const nestedUnknownFixture = {
      ...representativeWireFixture(),
      definitions: {
        ...representativeWireFixture().definitions,
        rooms: [
          {
            ...representativeWireFixture().definitions.rooms[0]!,
            background: {
              editorPreviewColor: '#fff',
            },
          },
        ],
      },
    };
    expect(compiledProjectWireSchema.safeParse(nestedUnknownFixture).success).toBe(false);

    const duplicateIdFixture = {
      ...fixture,
      properties: [...fixture.properties, { ...fixture.properties[0]! }],
    };
    expect(compiledProjectWireSchema.safeParse(duplicateIdFixture).success).toBe(false);

    expect(
      compiledDiagnosticSchema.safeParse({
        code: 'wire.unknown-field',
        severity: 'error',
        sourcePath: '/rooms/foyer',
        jsonPointer: '/definitions/rooms/0',
        message: 'Unknown field.',
        sortKey: {
          code: 'wire.unknown-field',
          sourcePath: '/rooms/foyer',
          jsonPointer: '/definitions/rooms/0',
        },
        extra: true,
      }).success,
    ).toBe(false);
  });

  it('rejects Property and Trait state on immutable program definitions', () => {
    const fixture = representativeWireFixture();
    const sceneWithState = {
      ...fixture,
      definitions: {
        ...fixture.definitions,
        scenes: [{ ...fixture.definitions.scenes[0]!, traits: [], propertyAssignments: [] }],
      },
    };
    expect(compiledProjectWireSchema.safeParse(sceneWithState).success).toBe(false);

    const propertyWithProgramOwner = {
      ...fixture,
      properties: [{ ...fixture.properties[0]!, ownerKinds: ['scene'] }],
    };
    expect(compiledProjectWireSchema.safeParse(propertyWithProgramOwner).success).toBe(false);
  });

  it('rejects the retired display shape within Compiled Project Format V1', () => {
    const fixture = representativeWireFixture();
    const provisional = {
      ...fixture,
      schemaVersion: 1,
      settings: {
        ...fixture.settings,
        display: {
          aspectRatio: { width: 16, height: 9 },
          orientation: 'landscape',
          barColor: '#000000',
        },
      },
    };

    expect(compiledProjectWireSchema.safeParse(provisional).success).toBe(false);
  });

  it('requires current font-stack fields within Compiled Project Format V1', () => {
    const fixture = representativeWireFixture();
    expect(
      compiledProjectWireSchema.safeParse({
        ...fixture,
        settings: { ...fixture.settings, text: { defaultFont: null, fontStack: [] } },
      }).success,
    ).toBe(false);

    const { fontStack: _localeFontStack, ...localeWithoutFontStack } =
      fixture.localization.locales[0]!;
    expect(
      compiledProjectWireSchema.safeParse({
        ...fixture,
        localization: { ...fixture.localization, locales: [localeWithoutFontStack] },
      }).success,
    ).toBe(false);
  });

  it('rejects obsolete Asset-backed Layout Lua in compiled data', () => {
    const fixture = representativeWireFixture();
    const layout = fixture.resources.layouts[0]!;
    const obsolete = {
      ...fixture,
      resources: {
        ...fixture.resources,
        layouts: [
          {
            ...layout,
            lua: { kind: 'asset', asset: { kind: 'asset', id: 'foyer-image' } },
          },
        ],
      },
    };

    expect(compiledProjectWireSchema.safeParse(obsolete).success).toBe(false);
  });

  it('requires sampling on images and forbids it on non-image resources', () => {
    const fixture = representativeWireFixture();
    const image = fixture.resources.assets[0]!;

    const missingImageSampling = {
      ...fixture,
      resources: {
        ...fixture.resources,
        assets: [{ id: image.id, kind: image.kind, path: image.path, aliases: image.aliases }],
      },
    };
    expect(compiledProjectWireSchema.safeParse(missingImageSampling).success).toBe(false);

    const nonImageSampling = {
      ...fixture,
      resources: {
        ...fixture.resources,
        assets: [
          ...fixture.resources.assets,
          {
            id: 'voice',
            kind: 'audio',
            path: 'audio/voice.ogg',
            aliases: [],
            sampling: 'nearest',
          },
        ],
      },
    };
    expect(compiledProjectWireSchema.safeParse(nonImageSampling).success).toBe(false);
  });

  it('requires wire durations to use whole milliseconds', () => {
    const fixture = representativeWireFixture();
    const fractionalDurationFixture = {
      ...fixture,
      definitions: {
        ...fixture.definitions,
        scenes: [
          {
            ...fixture.definitions.scenes[0]!,
            program: {
              instructions: [
                {
                  id: 'fractional-wait',
                  kind: 'wait-duration',
                  durationMs: 0.5,
                  skippable: true,
                },
              ],
            },
          },
        ],
      },
    };

    expect(compiledProjectWireSchema.safeParse(fractionalDurationFixture).success).toBe(false);
  });

  it('rejects reference dimensions above the runtime display limit', () => {
    const fixture = representativeWireFixture();
    fixture.settings.display.referenceResolution.width = 10_001;

    expect(compiledProjectWireSchema.safeParse(fixture).success).toBe(false);
  });

  it('canonicalizes object keys without changing compiler-owned array order', () => {
    const fixture = parseCompiledProjectWire(representativeWireFixture());
    fixture.definitions.scenes.push({
      id: 'after-opening',
      displayName: { markup: 'plain', source: { kind: 'message', id: 0 } },
      stage: {
        kind: 'blank',
        background: { asset: null, material: null, color: null, fit: 'cover' },
        layout: null,
      },
      inputs: [],
      outcomes: [],
      terminal: { kind: 'complete-game' },
      program: {
        events: [
          {
            id: 'pause',
            timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
            completionDependencies: [],
            instruction: { id: 'pause', kind: 'wait-input', skippable: false },
          },
        ],
      },
    });

    const serialized = serializeCompiledProjectWire(fixture);
    const decoded = parseCompiledProjectWire(JSON.parse(serialized));
    expect(decoded.definitions.scenes.map((scene) => scene.id)).toEqual([
      'opening',
      'after-opening',
    ]);
    expect(serialized.indexOf('"definitions"')).toBeLessThan(serialized.indexOf('"entrypoint"'));

    const reorderedRoot = Object.fromEntries(Object.entries(fixture).reverse());
    expect(serializeCompiledProjectWire(reorderedRoot)).toBe(serialized);
  });

  it('validates play-video instructions, cinematic video flags, and prepared cinematicAudio', () => {
    const fixture = parseCompiledProjectWire(representativeWireFixture());
    fixture.resources.assets.push({
      id: 'intro-video',
      kind: 'video',
      aliases: [],
      path: 'assets/video/intro.mp4',
      cinematic: true,
    });
    const playVideoInstruction = {
      id: 'play-intro',
      kind: 'play-video' as const,
      owner: 'invocation' as const,
      video: { kind: 'asset' as const, id: 'intro-video' },
      waitForCompletion: true,
      fit: 'fit' as const,
      targetRect: null,
      background: '#000000',
      skipPolicy: 'always' as const,
      allowPlayerControls: true,
      order: 0,
    };
    fixture.definitions.scenes[0].program.events.unshift({
      id: 'play-intro',
      timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
      completionDependencies: [],
      instruction: {
        ...playVideoInstruction,
        audioSource: 'embedded',
        volume: 1,
        muted: false,
        backgroundAudioMix: 'pause',
      },
    });
    expect(compiledProjectWireSchema.safeParse(fixture).success).toBe(true);

    const invalidExternal = structuredClone(fixture);
    invalidExternal.definitions.scenes[0].program.events[0].instruction = {
      ...playVideoInstruction,
      audioSource: 'external',
      volume: 0.8,
      muted: false,
      backgroundAudioMix: 'duck',
    };
    expect(compiledProjectWireSchema.safeParse(invalidExternal).success).toBe(false);

    const validExternal = structuredClone(fixture);
    validExternal.resources.assets.push({
      id: 'intro-dub',
      kind: 'audio',
      aliases: [],
      path: 'assets/audio/intro-dub.flac',
    });
    validExternal.definitions.scenes[0].program.events[0].instruction = {
      ...playVideoInstruction,
      audioSource: 'external',
      audioAsset: { kind: 'asset', id: 'intro-dub' },
      volume: 0.8,
      muted: false,
      backgroundAudioMix: 'duck',
    };
    expect(compiledProjectWireSchema.safeParse(validExternal).success).toBe(true);

    // Reject out-of-bounds targetRect and invalid hex background color.
    const invalidRect = structuredClone(fixture);
    invalidRect.definitions.scenes[0].program.events[0].instruction = {
      ...playVideoInstruction,
      audioSource: 'embedded',
      volume: 1,
      muted: false,
      backgroundAudioMix: 'pause',
      targetRect: { x: 0.5, y: 0.0, width: 0.8, height: 1.0 },
    };
    expect(compiledProjectWireSchema.safeParse(invalidRect).success).toBe(false);

    const invalidBg = structuredClone(fixture);
    invalidBg.definitions.scenes[0].program.events[0].instruction = {
      ...playVideoInstruction,
      audioSource: 'embedded',
      volume: 1,
      muted: false,
      backgroundAudioMix: 'pause',
      background: 'transparent',
    };
    expect(compiledProjectWireSchema.safeParse(invalidBg).success).toBe(false);

    const videoHash = 'a'.repeat(64);
    const audioHash = 'b'.repeat(64);
    const validManifest = {
      schema: 'noveltea.private.prepared-media',
      version: 1,
      videos: [
        {
          assetId: 'intro-video',
          representation: 'opaque-vp9-webm',
          contentHash: videoHash,
          browserVideo: {
            path: `assets/.prepared-media/${videoHash}/opaque.webm`,
            width: 640,
            height: 360,
          },
          cinematicAudio: {
            contentHash: audioHash,
            path: preparedVideoAudioPackagePath(audioHash),
            durationMs: 500,
          },
          samples: [{ durationMs: 250 }, { durationMs: 250 }],
        },
      ],
    };
    expect(preparedMediaManifestSchema.safeParse(validManifest).success).toBe(true);
    expect(
      preparedMediaManifestSchema.safeParse({
        ...validManifest,
        videos: [
          {
            ...validManifest.videos[0],
            cinematicAudio: {
              contentHash: audioHash,
              path: `assets/.prepared-media/${audioHash}/wrong.ogg`,
              durationMs: 500,
            },
          },
        ],
      }).success,
    ).toBe(false);
    expect(
      preparedMediaManifestSchema.safeParse({
        ...validManifest,
        videos: [
          {
            ...validManifest.videos[0],
            cinematicAudio: {
              contentHash: audioHash,
              path: preparedVideoAudioPackagePath(audioHash),
              durationMs: 0,
            },
          },
        ],
      }).success,
    ).toBe(false);

    const subHash = 'c'.repeat(64);
    const subManifest = {
      ...validManifest,
      videos: [
        {
          ...validManifest.videos[0],
          cinematicSubtitles: [
            {
              locale: 'en',
              contentHash: subHash,
              path: `assets/.prepared-media/${subHash}/subtitles.json`,
              format: 'srt',
              cueCount: 2,
            },
          ],
        },
      ],
    };
    expect(preparedMediaManifestSchema.safeParse(subManifest).success).toBe(true);
    expect(
      preparedMediaManifestSchema.safeParse({
        ...validManifest,
        videos: [
          {
            ...validManifest.videos[0],
            cinematicSubtitles: [
              {
                locale: 'en',
                contentHash: subHash,
                path: `assets/.prepared-media/${subHash}/wrong.vtt`,
                format: 'webvtt',
                cueCount: 1,
              },
            ],
          },
        ],
      }).success,
    ).toBe(false);
    expect(
      preparedMediaManifestSchema.safeParse({
        ...validManifest,
        videos: [
          {
            ...validManifest.videos[0],
            cinematicSubtitles: [
              {
                locale: 'en',
                contentHash: subHash,
                path: `assets/.prepared-media/${subHash}/subtitles.json`,
                format: 'srt',
                cueCount: 1,
              },
              {
                locale: 'en',
                contentHash: 'd'.repeat(64),
                path: `assets/.prepared-media/${'d'.repeat(64)}/subtitles.json`,
                format: 'webvtt',
                cueCount: 1,
              },
            ],
          },
        ],
      }).success,
    ).toBe(false);
  });
});

nativeIt('round-trips group bounds, child clips and Color Matrices in the Save Contract', () => {
  const contract = (fields: object) => {
    const wire = parseCompiledProjectWire({
      ...minimalGolden,
      stages: [
        ...minimalGolden.stages,
        { id: 'canvas', space: 'canvas-2d', nodes: [{ id: 'group', flatten: true, ...fields }] },
      ],
    });
    const reparsed = parseCompiledProjectWire(JSON.parse(serializeCompiledProjectWire(wire)));
    expect(reparsed.stages!.at(-1)!.nodes[0]).toEqual({ id: 'group', flatten: true, ...fields });
    return nativeSaveContract(wire);
  };
  const rect = { x: 0, y: 0, width: 10, height: 10 };
  const identity = [1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0];
  const graded = [...identity.slice(0, 4), 0.25, ...identity.slice(5)];
  // Shared oracle with native_disk_project_validation_tests.cpp.
  const baseline = 'sc2:d0d5caf125eb7ba38d7306e19ead163f';
  const clipped = contract({ compositing: { clip: rect } });
  expect(contract({})).toBe(baseline);
  expect(contract({ compositing: {} })).toBe(baseline);
  const asset = { kind: 'asset', id: 'hum' } as const;
  const audible = contract({ audioSource: { asset, playback: 'loop' } });
  expect(audible).not.toBe(baseline);
  expect(
    contract({
      audioSource: {
        asset,
        playback: 'loop',
        purpose: 'ambience',
        playing: true,
        gain: 1,
        pitch: 1,
        pausePolicy: 'gameplay',
        mode: 'spatial',
      },
    }),
  ).toBe(audible);
  expect(contract({ audioSource: { asset, playback: 'loop', gain: 0 } })).not.toBe(audible);
  const emitted = contract({ compositing: { emission: {} } });
  expect(emitted).toBe('sc2:b41962c051a0250234fe3890954b1a86');
  expect(contract({ compositing: { emission: { strength: 1, tint: '#ffffff' } } })).toBe(emitted);
  expect(contract({ compositing: { emission: { strength: 0 } } })).toBe(
    'sc2:521608b35ee63e8967265e836eb4cbd5',
  );
  const image = { kind: 'asset', id: 'mask' };
  const emissionMask = (channel?: string) =>
    contract({ compositing: { emission: { mask: { image, ...(channel && { channel }) } } } });
  expect(emissionMask()).toBe('sc2:75e40e2cd7ba9fa6a90c00fcd7903afa');
  expect(emissionMask('r')).toBe(emissionMask());
  expect(emissionMask('g')).not.toBe(emissionMask());
  expect(contract({ compositing: { blendMode: 'normal', colorMatrix: identity } })).toBe(baseline);
  expect(contract({ compositing: { clip: rect, colorMatrix: identity } })).toBe(clipped);
  const contracts = [
    baseline,
    clipped,
    contract({ compositing: { colorMatrix: graded } }),
    contract({ flattenBounds: rect }),
  ];
  expect(new Set(contracts).size).toBe(4);
  expect(contract({ compositing: { blurRadius: 0 } })).toBe(baseline);
  expect(contracts).not.toContain(contract({ compositing: { blurRadius: 8 } }));
  const mask = { image: { kind: 'asset', id: 'mask' } };
  const defaults = {
    channel: 'a',
    coordinates: 'artwork',
    offset: [0, 0],
    scale: [1, 1],
    rotation: 0,
    invert: false,
    coverage: 'continuous',
    cutoff: 0.5,
    feather: 0,
  };
  const masked = contract({ compositing: { mask } });
  expect(contracts).not.toContain(masked);
  expect(contract({ compositing: { mask: { ...mask, ...defaults } } })).toBe(masked);
  expect(contract({ compositing: { mask: { ...mask, cutoff: 0 } } })).not.toBe(masked);

  const grid = { gridMesh: { columns: 4, rows: 4 }, flattenBounds: rect };
  const plain = contract(grid);
  const sway = (fields: object) => contract({ ...grid, deformation: { kind: 'sway', ...fields } });
  const still = {
    direction: [1, 0],
    amplitude: 0,
    frequency: 0.5,
    phase: 0,
    tilt: 0,
    anchor: [0.5, 0],
    clock: 'gameplay',
  };
  expect(sway({})).toBe(plain);
  expect(sway(still)).toBe(plain);
  expect(sway({ amplitude: 4 })).not.toBe(plain);
  expect(sway({ ...still, amplitude: 4 })).toBe(sway({ amplitude: 4 }));
  expect(sway({ frequency: 0 })).not.toBe(plain);
  expect(sway({ amplitude: 4, tilt: 90 })).not.toBe(sway({ amplitude: 4 }));

  const influence = { image: { kind: 'asset', id: 'mask' } };
  const weighted = (slots: object) =>
    contract({ ...grid, deformation: { kind: 'weightedTransform', influence, ...slots } });
  const rest = { pivot: [0.5, 0.5], translation: [0, 0], scale: [1, 1], rotation: 0 };
  expect(weighted({ r: {}, b: rest })).toBe(plain);
  const turned = weighted({ r: { rotation: 5 } });
  expect(turned).not.toBe(plain);
  expect(weighted({ r: { ...rest, rotation: 5 } })).toBe(turned);
  expect(weighted({ g: { rotation: 5 } })).not.toBe(turned);

  const shape = (kind: string, fields: object = {}) =>
    contract({ ...grid, deformation: { kind, ...fields } });
  for (const [kind, defaults, change] of [
    ['bend', { axis: [0, 1], pivot: [0.5, 0], angle: 0, falloff: 1, tilt: 0 }, { angle: 5 }],
    [
      'wave',
      { direction: [1, 0], amplitude: 0, wavelength: 100, speed: 0, phase: 0, tilt: 0 },
      { amplitude: 5 },
    ],
    ['expand', { pivot: [0.5, 0.5], scale: [1, 1], strength: 1 }, { scale: [2, 1] }],
  ] as const) {
    expect(shape(kind)).toBe(plain);
    expect(shape(kind, defaults)).toBe(plain);
    const changed = shape(kind, change);
    expect(changed).not.toBe(plain);
    expect(shape(kind, { ...defaults, ...change })).toBe(changed);
  }
  const map = (fields: object) => shape('displacementMap', { influence, ...fields });
  const usual = {
    channels: ['r', 'g', 'b'],
    alphaInfluence: false,
    uvOffset: [0, 0],
    uvScale: [1, 1],
    uvRotation: 0,
  };
  expect(map({ ...usual, amplitude: [0, 0], depth: 0 })).toBe(plain);
  const shifted = map({ amplitude: [4, 0] });
  expect(shifted).not.toBe(plain);
  expect(map({ ...usual, amplitude: [4, 0] })).toBe(shifted);
  for (const change of [{ channels: ['g', 'g', 'b'] }, { alphaInfluence: true }, { depth: 1 }])
    expect(map({ amplitude: [4, 0], ...change })).not.toBe(shifted);
});

nativeIt('omits absent Stage parameter writers and accepts typed ones in the Save Contract', () => {
  const compile = (motionTracks: object[], fields: object = {}) => {
    const wire = parseCompiledProjectWire({
      ...minimalGolden,
      stages: [
        ...minimalGolden.stages,
        {
          id: 'canvas',
          space: 'canvas-2d',
          nodes: [{ id: 'group', flatten: true, ...fields }],
          ...(motionTracks.length ? { motionTracks } : {}),
        },
      ],
    });
    const reparsed = parseCompiledProjectWire(JSON.parse(serializeCompiledProjectWire(wire)));
    expect(reparsed.stages!.at(-1)!.motionTracks ?? []).toMatchObject(motionTracks);
    return nativeSaveContract(wire);
  };
  const track = (root: object) => ({ id: 'soften', durationMs: 100, root });
  const lane = (parameter: string, value: unknown) =>
    track({
      type: 'keyframes',
      durationMs: 100,
      target: ['group'],
      property: 'stageParameter',
      parameter,
      frames: [{ timeMs: 0, value }],
    });
  // The same oracle as the group fixture above, which predates parameter writers.
  expect(compile([])).toBe('sc2:d0d5caf125eb7ba38d7306e19ead163f');
  expect(compile([lane('compositing.blurRadius', 12)])).toMatch(/^sc2:/);
  expect(
    compile([
      track({
        type: 'oscillate',
        durationMs: 100,
        target: ['group'],
        kind: 'parameter',
        parameter: 'compositing.blurRadius',
        amplitude: 4,
        periodMs: 1000,
      }),
    ]),
  ).toMatch(/^sc2:/);
});
