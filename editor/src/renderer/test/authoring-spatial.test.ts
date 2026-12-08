import { describe, expect, it } from 'vite-plus/test';
import {
  compositionRecordSchema,
  roomRecordSchema,
  stageRecordSchema,
  motionTrackRecordSchema,
  materialRecordSchema,
} from '../../shared/project-schema/authoring-records';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { compileAuthoringProjectValue } from '../../shared/authoring-compiler-lowering';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';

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
  it('round-trips named normalized Input Regions and lowers their geometry', () => {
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
    const result = compileAuthoringProjectValue(project);
    expect(result.ok).toBe(true);
    if (!result.ok) throw new Error(JSON.stringify(result.diagnostics));
    expect(result.project.stages?.[0]?.nodes[1]?.inputRegions).toEqual(
      stage.data.nodes[1]?.inputRegions,
    );
  });
  it('lowers a named indexed mask and its custom HotspotOverlay Material', () => {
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
      inputRegions:
        - id: masked
          shape: bounds
          alphaMask: mask
          maskMode: indexed
          maskIndex: 2
          hitTolerance: 4
          highlight: {kind: material, materialApplication: {material: overlay}}
`,
      ),
    );
    project.stages.regions = stage;
    expect(
      stageRecordSchema.parse(
        decodeSparseRecordYaml('stages', encodeSparseRecordYaml('stages', stage)),
      ),
    ).toEqual(stage);
    const result = compileAuthoringProjectValue(project);
    expect(result.ok).toBe(true);
    if (!result.ok) throw new Error(JSON.stringify(result.diagnostics));
    expect(result.project.stages?.[0]?.nodes[1]?.inputRegions?.[0]).toMatchObject({
      id: 'masked',
      maskMode: 'indexed',
      maskIndex: 2,
      hitTolerance: 4,
      alphaMask: { kind: 'asset', id: 'mask' },
      highlight: { kind: 'material', material: { kind: 'material', id: 'overlay' } },
    });
  });
  it('lowers a driven custom float Material default without changing unrelated interfaces', () => {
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
    const result = compileAuthoringProjectValue(project);
    expect(result.ok).toBe(true);
    if (!result.ok) throw new Error(JSON.stringify(result.diagnostics));
    expect(result.project.stages?.[0]?.nodes[1]?.materialApplication?.parameters).toEqual([
      {
        name: 'u_strength',
        type: 'float',
        source: { kind: 'literal', value: { type: 'float', value: 0.25 } },
      },
    ]);
    const declaration = result.project.resources.materialInterfaces.find(
      (entry) => entry.id === 'driven',
    );
    expect(declaration?.parameters).toContainEqual({
      name: 'u_strength',
      type: 'float',
      rendererBinding: null,
    });
    expect(declaration?.parameters.some((entry) => entry.name === 'u_other')).toBe(false);
  });
  it('round-trips standalone motion track source and lowers it into compiled projects', () => {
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
    const compiled = compileAuthoringProjectValue(project);
    expect(compiled.ok).toBe(true);
    if (compiled.ok)
      expect(compiled.project.motionTracks).toMatchObject([
        { id: 'bob', root: { kind: 'vertical' } },
      ]);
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

  it('preserves the distinction between absent mounts and ordered explicit mounts', () => {
    const legacy = { id: 'classroom', label: 'Classroom', data: defaultRoomData('Classroom') };
    const source = encodeSparseRecordYaml('rooms', legacy);
    expect(
      roomRecordSchema.parse(decodeSparseRecordYaml('rooms', source)).data.stages,
    ).toBeUndefined();
    const mounted = roomRecordSchema.parse(
      decodeSparseRecordYaml(
        'rooms',
        source +
          '  stages:\n    - { slotId: world, stage: classroom-3d }\n    - { slotId: foreground, stage: classroom-fg }\n',
      ),
    );
    expect(mounted.data.stages?.map((mount) => mount.slotId)).toEqual(['world', 'foreground']);
    expect(
      roomRecordSchema.parse(
        decodeSparseRecordYaml('rooms', encodeSparseRecordYaml('rooms', mounted)),
      ),
    ).toEqual(mounted);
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

  it('compiles spatial definitions and ordered mounts into the Save Contract', () => {
    const project = createAuthoringProject();
    project.rooms.classroom = {
      id: 'classroom',
      label: 'Classroom',
      data: defaultRoomData('Classroom'),
    };
    project.entrypoint = { kind: 'room', id: 'classroom' };
    const baseline = compileAuthoringProjectValue(project);
    expect(baseline.ok).toBe(true);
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
    const result = compileAuthoringProjectValue(project);
    expect(result.ok).toBe(true);
    if (!result.ok || !baseline.ok)
      throw new Error('Expected compiled spatial and baseline projects.');
    expect(result.project).toMatchObject({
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
    expect(result.project.saveContract).not.toEqual(baseline.project.saveContract);
  });
});
