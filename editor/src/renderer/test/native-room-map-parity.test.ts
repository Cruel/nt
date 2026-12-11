import { spawnSync } from 'node:child_process';
import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  defaultRoomData,
  parseRoomData,
  validateRoomData,
} from '../../shared/project-schema/authoring-rooms';
import { defaultMapData, validateMapData } from '../../shared/project-schema/authoring-maps';
import { mapRecordSchema } from '../../shared/project-schema/authoring-records';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';
import { validateRoomHotspotAuthoringSemantics } from '../../shared/project-schema/authoring-hotspot-validation';
import { validateInteractableRecordHotspotAuthoringSemantics } from '../../shared/project-schema/authoring-hotspot-validation';
import {
  defaultInteractableData,
  parseInteractableData,
} from '../../shared/project-schema/authoring-interactables';
import { defaultHotspotBehavior } from '../../shared/project-schema/authoring-hotspots';
import { lowerSharedAuthoringProject } from '../../shared/authoring-compiler-shared-lowering';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { emptyMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import {
  defaultVariableData,
  validateVariableData,
} from '../../shared/project-schema/authoring-variables';
const executable = process.env.NOVELTEA_ROOM_MAP_CERTIFY;
type NativeResult = {
  valid: boolean;
  nativeNormalized?: unknown;
  diagnostics: { path: string; code: string; severity: string; message: string }[];
};
const call = (mode: string, source: string): NativeResult => {
  const result = spawnSync(executable!, [mode], { input: source, encoding: 'utf8' });
  expect(result.error).toBeUndefined();
  expect(result.status, result.stderr).toBe(0);
  return JSON.parse(result.stdout) as NativeResult;
};

const fixture = () => {
  const project = createAuthoringProject();
  for (const id of ['foyer', 'hall', 'attic']) {
    project.rooms[id] = {
      id,
      label: id,
      traits: [],
      data: defaultRoomData(id),
    };
  }
  project.rooms.foyer!.data.exits.push({
    id: 'to-hall',
    label: 'Hall',
    direction: 'east',
    target: { $ref: { collection: 'rooms', id: 'hall' } },
    condition: { kind: 'always' },
    onRejected: [],
  });
  project.rooms.hall!.data.exits.push({
    id: 'to-foyer',
    label: 'Foyer',
    direction: 'west',
    target: { $ref: { collection: 'rooms', id: 'foyer' } },
    condition: { kind: 'always' },
    onRejected: [],
  });
  const map = defaultMapData();
  for (const [id, room] of [
    ['foyer', 'foyer'],
    ['hall', 'hall'],
  ] as const)
    map.locations.push({
      id,
      room: { $ref: { collection: 'rooms', id: room } },
      regions: [
        {
          points: [
            { x: 0, y: 0 },
            { x: 0.4, y: 0 },
            { x: 0.4, y: 0.4 },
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
    });
  map.connections.push({
    id: 'foyer-hall',
    exits: [
      { room: 'foyer', exit: 'to-hall' },
      { room: 'hall', exit: 'to-foyer' },
    ],
    label: null,
    icon: null,
    style: null,
    visibility: { kind: 'always' },
    logicalOrder: 0,
    path: [],
    hitRegions: [],
  });
  project.maps.world = { id: 'world', label: 'World', data: map };
  project.entrypoint = { kind: 'room', id: 'foyer' };
  return project;
};

describe.skipIf(!executable)('native Room/Map/Hotspot semantic differential', () => {
  it('reproduces sparse Map normalization, nullable choices, and geometry errors', () => {
    const project = fixture();
    const yaml = encodeSparseRecordYaml('maps', project.maps.world);
    const valid = call('--map', yaml);
    const reference = mapRecordSchema.safeParse(decodeSparseRecordYaml('maps', yaml));
    expect(reference.success).toBe(true);
    expect(valid.valid, JSON.stringify(valid.diagnostics)).toBe(true);
    if (reference.success) expect(valid.nativeNormalized).toEqual(reference.data);

    project.maps.world!.data.locations[0]!.regions[0]!.points[0]!.x = 1.5;
    const badYaml = yaml.replace('x: 0', 'x: 1.5');
    const bad = call('--map', badYaml);
    expect(bad.valid).toBe(false);
    expect(bad.diagnostics.map((d) => d.path)).toContain('/data/locations/0/regions/0/points/0/x');
    expect(mapRecordSchema.safeParse(decodeSparseRecordYaml('maps', badYaml)).success).toBe(false);
  });

  it('matches key Room, Map, and Hotspot effective semantic outcomes', () => {
    const project = fixture();
    const baseline = call('--project', JSON.stringify(project));
    expect(baseline.valid, JSON.stringify(baseline.diagnostics)).toBe(true);
    expect(validateMapData(project, 'world', project.maps.world!)).toEqual([]);
    expect(
      validateRoomData(project, 'foyer', project.rooms.foyer!).filter(
        (d) => d.severity === 'error',
      ),
    ).toEqual([]);

    project.rooms.foyer!.data.exits[0]!.target.$ref.id = 'attic';
    project.maps.world!.data.locations[1]!.room.$ref.id = 'foyer';
    project.rooms.foyer!.data.stages[0]!.camera = 'missing-camera';
    const ts = [
      ...validateMapData(project, 'world', project.maps.world!),
      ...validateRoomData(project, 'foyer', project.rooms.foyer!),
      ...validateRoomHotspotAuthoringSemantics(project, 'foyer'),
    ].filter((d) => d.severity === 'error');
    const native = call('--project', JSON.stringify(project));
    expect(native.valid).toBe(false);
    for (const path of [
      '/maps/world/data/locations/1/room/$ref',
      '/maps/world/data/connections/0/exits',
      '/rooms/foyer/data/stages/0/camera',
    ]) {
      expect(ts.map((d) => d.path)).toContain(path);
      expect(native.diagnostics.map((d) => d.path)).toContain(path);
    }
  });

  it('rejects duplicate Room exit directions and invalid hotspot-owned targets', () => {
    const project = fixture();
    project.rooms.foyer!.data.exits.push({
      ...structuredClone(project.rooms.foyer!.data.exits[0]!),
      id: 'other',
      target: { $ref: { collection: 'rooms', id: 'attic' } },
    });
    const native = call('--project', JSON.stringify(project));
    const ts = validateRoomData(project, 'foyer', project.rooms.foyer!);
    const path = '/rooms/foyer/data/exits/1/direction';
    expect(ts.map((d) => d.path)).toContain(path);
    expect(native.diagnostics.map((d) => d.path)).toContain(path);
  });

  it('agrees with TypeScript on cast selector fallback and invalid presentation references', () => {
    const project = fixture();
    project.characters.guard = {
      id: 'guard',
      label: 'Guard',
      data: defaultCharacterData('Guard'),
    };
    const room = project.rooms.foyer!.data;
    room.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          nodes: [{ id: 'doorway', bounds: { x: 0, y: 0, width: 0.5, height: 0.5 } }],
          cast: [
            {
              id: 'guard',
              node: ['doorway'],
              character: { $ref: { collection: 'characters', id: 'guard' } },
              condition: { kind: 'always' },
              expressionId: 'neutral',
            },
          ],
        },
      },
    ];
    const mount = room.stages[0]!;
    if (!('inline' in mount)) throw new Error('Expected inline Stage');
    const cast = mount.inline.cast![0]!;
    const baseline = call('--project', JSON.stringify(project));
    expect(baseline.valid, JSON.stringify(baseline.diagnostics)).toBe(true);
    expect(
      validateRoomData(project, 'foyer', project.rooms.foyer!).filter(
        (d) => d.severity === 'error',
      ),
    ).toEqual([]);
    for (const selector of [
      'profileId',
      'poseId',
      'expressionId',
      'appearanceId',
      'idleId',
    ] as const) {
      cast[selector] = 'not-in-character';
      const target = `/rooms/foyer/data/stages/0/inline/cast/0/${selector}`;
      const ts = validateRoomData(project, 'foyer', project.rooms.foyer!);
      const native = call('--project', JSON.stringify(project));
      expect(
        ts.map((d) => d.path),
        selector,
      ).toContain(target);
      expect(
        native.diagnostics.map((d) => d.path),
        selector,
      ).toContain(target);
      expect(native.valid, selector).toBe(false);
      delete cast[selector];
    }
    // The default profile's default pose is used only if not explicitly overridden.
    cast.poseId = 'default';
    expect(call('--project', JSON.stringify(project)).valid).toBe(true);
  });

  it('validates Animation motion selection on canonical Inline Stage nodes', () => {
    const project = fixture();
    project.animations.loop = {
      id: 'loop',
      label: 'Loop',
      data: {
        kind: 'animation',
        canvas: { width: 100, height: 100 },
        defaultMotionId: 'idle',
        motions: [{ id: 'idle', kind: 'sprite-sequence', frames: [], markers: [] }],
      },
    };
    const visual = {
      kind: 'animation' as const,
      animation: { $ref: { collection: 'animations' as const, id: 'loop' } },
      motionId: null as string | null,
      playback: null,
    };
    project.rooms.foyer!.data.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          nodes: [
            {
              id: 'rain',
              plane: 'world-background',
              visual,
            },
          ],
        },
      },
    ];
    expect(call('--project', JSON.stringify(project)).valid).toBe(true);
    visual.motionId = 'unknown-motion';
    const path = '/rooms/foyer/data/stages/0/inline/nodes/0/visual/motionId';
    expect(validateRoomData(project, 'foyer', project.rooms.foyer!).map((d) => d.path)).toContain(
      path,
    );
    const native = call('--project', JSON.stringify(project));
    expect(native.valid).toBe(false);
    expect(native.diagnostics.map((d) => d.path)).toContain(path);
  });

  it('matches Variable comparison types across Room lifecycle and Map visibility Conditions', () => {
    const project = fixture();
    const values = [
      { type: 'boolean', value: 'true', validValue: true },
      { type: 'integer', value: 3.5, validValue: 3 },
      { type: 'number', value: '3', validValue: 3 },
      { type: 'string', value: false, validValue: 'text' },
      { type: 'enum', value: 'forbidden', validValue: 'default' },
      { type: 'message', value: 'text', validValue: null },
    ] as const;
    for (const { type, value, validValue } of values) {
      project.variables.choice = {
        id: 'choice',
        label: 'Choice',
        data: defaultVariableData(type),
      };
      const invalid = {
        kind: 'variable-comparison' as const,
        variable: { $ref: { collection: 'variables' as const, id: 'choice' } },
        operator: 'equal' as const,
        value,
      };
      project.rooms.foyer!.data.lifecycle.canEnter = invalid;
      project.maps.world!.data.locations[0]!.visibility = invalid;
      const roomPath = '/rooms/foyer/data/lifecycle/canEnter/value';
      const mapPath = '/maps/world/data/locations/0/visibility/value';
      expect(
        validateRoomData(project, 'foyer', project.rooms.foyer!).map((d) => d.path),
        type,
      ).toContain(roomPath);
      expect(
        validateMapData(project, 'world', project.maps.world!).map((d) => d.path),
        type,
      ).toContain(mapPath);
      const native = call('--project', JSON.stringify(project));
      expect(native.valid, type).toBe(false);
      for (const path of [roomPath, mapPath])
        expect(native.diagnostics, type).toEqual(
          expect.arrayContaining([
            expect.objectContaining({
              path,
              code: 'authoring.condition.variable-type-mismatch',
            }),
          ]),
        );
      project.rooms.foyer!.data.lifecycle.canEnter = { ...invalid, value: validValue };
      project.maps.world!.data.locations[0]!.visibility = {
        ...invalid,
        value: validValue,
      };
      expect(
        call('--project', JSON.stringify(project)).diagnostics.filter(
          (d) => d.code === 'authoring.condition.variable-type-mismatch',
        ),
        type,
      ).toEqual([]);
    }
    project.variables.choice!.data = { ...defaultVariableData('boolean'), nullable: true };
    project.rooms.foyer!.data.lifecycle.canEnter = {
      kind: 'variable-comparison',
      variable: { $ref: { collection: 'variables', id: 'choice' } },
      operator: 'equal',
      value: null,
    };
    expect(
      call('--project', JSON.stringify(project)).diagnostics.filter(
        (d) => d.path === '/rooms/foyer/data/lifecycle/canEnter/value',
      ),
    ).toEqual([]);
    project.variables.choice!.data.nullable = false;
    const nonnullable = call('--project', JSON.stringify(project));
    expect(nonnullable.diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/rooms/foyer/data/lifecycle/canEnter/value',
          code: 'authoring.condition.variable-type-mismatch',
        }),
      ]),
    );
  }, 30_000);

  it('uses ECMAScript whitespace trimming for enum comparisons in Rooms and Maps', () => {
    const project = fixture();
    const padded = '\u00a0\u2003\u2028\ufeffdefault\u2029\u202f\u1680\u3000';
    project.variables.choice = {
      id: 'choice',
      label: 'Choice',
      data: { ...defaultVariableData('enum'), enumValues: [padded] },
    };
    const condition = {
      kind: 'variable-comparison' as const,
      variable: { $ref: { collection: 'variables' as const, id: 'choice' } },
      operator: 'equal' as const,
      value: 'default',
    };
    project.rooms.foyer!.data.lifecycle.canEnter = condition;
    project.maps.world!.data.locations[0]!.visibility = condition;

    expect(padded.trim()).toBe('default');
    expect(validateVariableData(project, 'choice', project.variables.choice!)).toEqual([]);
    expect(
      validateRoomData(project, 'foyer', project.rooms.foyer!).filter(
        (d) => d.severity === 'error',
      ),
    ).toEqual([]);
    expect(
      validateMapData(project, 'world', project.maps.world!).filter((d) => d.severity === 'error'),
    ).toEqual([]);
    const native = call('--project', JSON.stringify(project));
    expect(native.valid, JSON.stringify(native.diagnostics)).toBe(true);

    // Trimming removes only boundary whitespace, not whitespace inside Enum values.
    project.variables.choice!.data.enumValues = ['def\u00a0ault'];
    project.variables.choice!.data.value = 'def\u00a0ault';
    expect(validateVariableData(project, 'choice', project.variables.choice!)).toEqual([]);
    const roomPath = '/rooms/foyer/data/lifecycle/canEnter/value';
    const mapPath = '/maps/world/data/locations/0/visibility/value';
    expect(validateRoomData(project, 'foyer', project.rooms.foyer!).map((d) => d.path)).toContain(
      roomPath,
    );
    expect(validateMapData(project, 'world', project.maps.world!).map((d) => d.path)).toContain(
      mapPath,
    );
    const invalidNative = call('--project', JSON.stringify(project));
    expect(invalidNative.valid).toBe(false);
    expect(invalidNative.diagnostics.map((d) => d.path)).toEqual(
      expect.arrayContaining([roomPath, mapPath]),
    );
  });

  it('validates visual references at the actual Inline Stage owner and standalone Stage owner', () => {
    const project = fixture();
    project.rooms.foyer!.data.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          background: {
            visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'missing-bg' } } },
          },
          nodes: [
            {
              id: 'group',
              children: [
                {
                  id: 'sprite',
                  visual: {
                    kind: 'image',
                    image: { $ref: { collection: 'assets', id: 'missing-sprite' } },
                  },
                },
              ],
            },
          ],
        },
      },
    ];
    const paths = [
      '/rooms/foyer/data/stages/0/inline/background/visual/image/$ref',
      '/rooms/foyer/data/stages/0/inline/nodes/0/children/0/visual/image/$ref',
    ];
    const ts = validateRoomData(project, 'foyer', project.rooms.foyer!);
    const native = call('--project', JSON.stringify(project));
    for (const issues of [ts, native.diagnostics])
      expect(
        issues
          .filter((d) => d.code === 'spatial.invalid_visual_image')
          .map((d) => d.path)
          .sort(),
      ).toEqual(paths.sort());
    project.stages.extracted = {
      id: 'extracted',
      label: 'Extracted',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'sprite',
            visual: {
              kind: 'image',
              image: { $ref: { collection: 'assets', id: 'missing-sprite' } },
            },
          },
        ],
      },
    };
    project.rooms.foyer!.data.stages = [
      { slotId: 'default', stage: { $ref: { collection: 'stages', id: 'extracted' } } },
    ];
    expect(call('--project', JSON.stringify(project)).diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/stages/extracted/data/nodes/0/visual/image/$ref',
          code: 'spatial.invalid_visual_image',
        }),
      ]),
    );
  });

  it('validates canonical Stage Canvas Layout references instead of retired Room overlays', () => {
    const project = fixture();
    const room = project.rooms.foyer!.data;
    room.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          nodes: [
            {
              id: 'hud',
              plane: 'world-overlay',
              canvasLayout: {
                layout: { $ref: { collection: 'layouts', id: 'missing-hud' } },
                mode: 'screen',
                condition: { kind: 'always' },
              },
            },
          ],
        },
      },
    ];
    const expected = {
      path: '/rooms/foyer/data/stages/0/inline/nodes/0/canvasLayout/layout/$ref',
      code: 'spatial.invalid_canvas_layout',
    };
    expect(validateRoomData(project, 'foyer', project.rooms.foyer!)).toEqual(
      expect.arrayContaining([expect.objectContaining(expected)]),
    );
    expect(call('--project', JSON.stringify(project)).diagnostics).toEqual(
      expect.arrayContaining([expect.objectContaining(expected)]),
    );
    project.stages.hud = {
      id: 'hud',
      label: 'HUD',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'hud',
            canvasLayout: {
              layout: { $ref: { collection: 'layouts', id: 'missing-hud' } },
              mode: 'screen',
            },
          },
        ],
      },
    };
    room.stages = [{ slotId: 'hud', stage: { $ref: { collection: 'stages', id: 'hud' } } }];
    expect(call('--project', JSON.stringify(project)).diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/stages/hud/data/nodes/0/canvasLayout/layout/$ref',
          code: 'spatial.invalid_canvas_layout',
        }),
      ]),
    );
  });

  it('rejects retired Room overlays in native normalization, including an empty list', () => {
    const project = fixture();
    const room = project.rooms.foyer!;
    const retired = { ...room.data, overlays: [] };
    const native = call('--room', JSON.stringify(retired));
    expect(native.valid).toBe(false);
    expect(native.nativeNormalized).toBeUndefined();
  });

  it('rejects retired Room environments in native normalization, including an empty list', () => {
    const project = fixture();
    const room = project.rooms.foyer!;
    const retired = { ...room.data, environments: [] };
    const native = call('--room', JSON.stringify(retired));
    expect(native.valid).toBe(false);
    expect(native.nativeNormalized).toBeUndefined();
  });

  it('rejects retired Room props in native normalization, including an empty list', () => {
    const project = fixture();
    const room = project.rooms.foyer!;
    expect(parseRoomData({ ...room.data, props: [] })).toBeNull();
    const native = call('--room', JSON.stringify({ ...room.data, props: [] }));
    expect(native.valid).toBe(false);
    expect(native.nativeNormalized).toBeUndefined();
  });

  it('rejects retired Room cast, interactables, and placements even when empty', () => {
    const room = fixture().rooms.foyer!.data;
    for (const field of ['cast', 'interactables', 'placements'] as const) {
      const legacy = { ...room, [field]: [] };
      expect(parseRoomData(legacy), field).toBeNull();
      const native = call('--room', JSON.stringify(legacy));
      expect(native.valid, field).toBe(false);
      expect(native.nativeNormalized, field).toBeUndefined();
    }
  });

  it('fails closed on legacy-only and mixed-shape Rooms and the retired compose hook', () => {
    const room = fixture().rooms.foyer!.data;
    const { stages: _stages, ...withoutStages } = room;
    const cases = [
      { ...withoutStages, background: null },
      { ...room, background: null },
      {
        ...room,
        scriptHooks: [
          {
            hook: 'compose',
            handler: {
              module: { $ref: { collection: 'scripts', id: 'legacy' } },
              export: 'compose',
            },
          },
        ],
      },
    ];
    for (const legacy of cases) {
      expect(parseRoomData(legacy)).toBeNull();
      const native = call('--room', JSON.stringify(legacy));
      expect(native.valid).toBe(false);
      expect(native.nativeNormalized).toBeUndefined();
    }
  });

  it('rejects the retired InteractableHotspots presentation shape', () => {
    const project = fixture();
    const data = defaultInteractableData('Legacy');
    const legacy = {
      ...data,
      presentation: { ...data.presentation, hotspots: { mode: 'visual-alpha' } },
    };
    expect(parseInteractableData(legacy)).toBeNull();
    project.interactables.legacy = { id: 'legacy', label: 'Legacy', data: legacy as typeof data };
    const native = call('--project', JSON.stringify(project));
    expect(native.valid).toBe(false);
  });

  it('rejects duplicate and unbounded mounted Canvas Anchors', () => {
    const project = fixture();
    const room = project.rooms.foyer!.data;
    room.stages = [
      {
        inline: {
          id: 'first',
          space: 'canvas-2d',
          nodes: [{ id: 'desk', anchor: true, bounds: { x: 10, y: 10, width: 20, height: 20 } }],
        },
      },
      {
        inline: {
          id: 'second',
          space: 'canvas-2d',
          nodes: [
            { id: 'desk', anchor: true, bounds: { x: 30, y: 10, width: 20, height: 20 } },
            { id: 'unbounded', anchor: true },
          ],
        },
      },
    ];
    const diagnostics = [
      validateRoomData(project, 'foyer', project.rooms.foyer!),
      call('--project', JSON.stringify(project)).diagnostics,
    ];
    for (const issues of diagnostics)
      expect(issues.filter((d) => d.code === 'spatial.invalid_room_anchor')).toEqual([
        expect.objectContaining({ path: '/rooms/foyer/data/stages/1' }),
        expect.objectContaining({ path: '/rooms/foyer/data/stages/1' }),
      ]);
  });

  it('resolves nested neutral Input Regions and rejects stale or duplicate Room bindings', () => {
    const project = fixture();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'door',
            bounds: { x: 0, y: 0, width: 100, height: 100 },
            inputRegions: [{ id: 'touch', shape: 'bounds' }],
          },
        ],
      },
    };
    const room = project.rooms.foyer!.data;
    room.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          nodes: [
            { id: 'panel', composition: { $ref: { collection: 'compositions', id: 'panel' } } },
          ],
        },
      },
    ];
    const binding = {
      slotId: 'default',
      node: { compositionInstances: [['panel']], terminal: ['door'] },
      regionId: 'touch',
      target: { kind: 'exit' as const, exitId: 'to-hall' },
    };
    room.regionBindings = [binding];
    const diagnostics = () => [
      validateRoomData(project, 'foyer', project.rooms.foyer!),
      call('--project', JSON.stringify(project)).diagnostics,
    ];
    for (const issues of diagnostics())
      expect(issues.filter((d) => d.code === 'spatial.invalid_region_binding')).toEqual([]);

    for (const invalid of [
      { ...binding, slotId: 'missing' },
      { ...binding, regionId: 'missing' },
      { ...binding, node: { ...binding.node, terminal: ['missing'] } },
    ]) {
      room.regionBindings = [invalid];
      for (const issues of diagnostics())
        expect(issues).toEqual(
          expect.arrayContaining([
            expect.objectContaining({
              path: '/rooms/foyer/data/regionBindings/0',
              code: 'spatial.invalid_region_binding',
            }),
          ]),
        );
    }
    room.regionBindings = [binding, structuredClone(binding)];
    for (const issues of diagnostics())
      expect(issues).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            path: '/rooms/foyer/data/regionBindings/1',
            code: 'spatial.invalid_region_binding',
          }),
        ]),
      );
  });

  it('matches Room and Interactable Hotspot target, image, and informational diagnostics', () => {
    const project = fixture();
    project.assets.image = {
      id: 'image',
      label: 'Image',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/image.png' },
        aliases: [],
        imageMetadata: {
          width: 640,
          height: 480,
          orientation: 1,
          hasAlpha: false,
        },
      },
    };
    const room = project.rooms.foyer!.data;
    room.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          nodes: [
            {
              id: 'background',
              visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'image' } } },
              bounds: { x: 0, y: 0, width: 640, height: 480 },
              inputRegions: [{ id: 'exit-hotspot', shape: 'bounds', highlight: { kind: 'none' } }],
            },
          ],
        },
      },
    ];
    room.regionBindings = [
      {
        slotId: 'default',
        node: { compositionInstances: [], terminal: ['background'] },
        regionId: 'exit-hotspot',
        target: { kind: 'exit', exitId: 'unknown' },
      },
    ];
    const interactable = defaultInteractableData('Coin');
    interactable.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'image' } },
    };
    interactable.presentation.inputRegions = [
      {
        ...defaultHotspotBehavior('Coin'),
        target: { kind: 'owner-feature', featureId: 'unknown' },
        shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
        sampleVisualAlpha: true,
      },
    ];
    project.interactables.coin = { id: 'coin', label: 'Coin', data: interactable };
    const ts = [
      ...validateRoomHotspotAuthoringSemantics(project, 'foyer'),
      ...validateInteractableRecordHotspotAuthoringSemantics(project, 'coin'),
    ];
    const native = call('--project', JSON.stringify(project));
    for (const code of [
      'spatial.invalid_region_target',
      'hotspot.authoring.target.feature-missing',
      'hotspot.authoring.alpha.opaque-image',
    ]) {
      expect(ts.map((d) => d.code)).toContain(code);
      expect(native.diagnostics.map((d) => d.code)).toContain(code);
    }
    expect(
      native.diagnostics.find((d) => d.code === 'hotspot.authoring.alpha.opaque-image')?.severity,
    ).toBe('warning');
    expect(native.valid).toBe(false);
  });

  it('compares resolved Material preset roles and hotspot sampler interfaces', () => {
    const project = fixture();
    project.assets.image = {
      id: 'image',
      label: 'Image',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/image.png' },
        aliases: [],
        imageMetadata: { width: 640, height: 480, hasAlpha: true, orientation: 1 },
      },
    };
    const interactable = defaultInteractableData('Focus');
    interactable.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'image' } },
    };
    interactable.presentation.inputRegions.push({
      ...defaultHotspotBehavior('Focus'),
      id: 'focus',
      target: { kind: 'none' },
      shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
      highlight: { kind: 'material', materialApplication: emptyMaterialApplication('hotspot') },
    });
    project.interactables.focus = { id: 'focus', label: 'Focus', data: interactable };
    project.materials.hotspot = {
      id: 'hotspot',
      label: 'Hotspot',
      data: defaultMaterialData('Hotspot', 'hotspot-overlay-custom'),
    };
    const validNative = call('--project', JSON.stringify(project));
    expect(validNative.diagnostics.map((d) => d.code)).not.toContain(
      'hotspot.authoring.highlight.sampler-interface',
    );
    expect(
      validateInteractableRecordHotspotAuthoringSemantics(project, 'focus').map((d) => d.code),
    ).not.toContain('hotspot.authoring.highlight.sampler-interface');
    project.materials.hotspot!.data = defaultMaterialData('Hotspot', 'hotspot-overlay-alpha');
    const invalidNative = call('--project', JSON.stringify(project));
    expect(invalidNative.diagnostics.map((d) => d.code)).toContain(
      'hotspot.authoring.highlight.sampler-interface',
    );
    expect(
      validateInteractableRecordHotspotAuthoringSemantics(project, 'focus').map((d) => d.code),
    ).toContain('hotspot.authoring.highlight.sampler-interface');
    project.materials.hotspot!.data = defaultMaterialData('Hotspot', 'engine-2d');
    expect(call('--project', JSON.stringify(project)).diagnostics.map((d) => d.code)).toContain(
      'hotspot.authoring.highlight.material-role',
    );
  });

  it('persists ID-keyed nested Map edits while retaining YAML comments and compiled inputs', () => {
    const project = fixture();
    const original = '# World map notes\n' + encodeSparseRecordYaml('maps', project.maps.world);
    const result = spawnSync(executable!, ['--map-roundtrip'], {
      input: original,
      encoding: 'utf8',
    });
    expect(result.status, result.stderr).toBe(0);
    const changed = JSON.parse(result.stdout) as {
      savedSource: string;
      nativeNormalized: unknown;
      affectedRecords: string[];
    };
    expect(changed.affectedRecords).toEqual(['maps/world']);
    expect(changed.savedSource).toContain('# World map notes');
    const normalized = mapRecordSchema.parse(decodeSparseRecordYaml('maps', changed.savedSource));
    expect(changed.nativeNormalized).toEqual(normalized);
    expect(normalized.label).toBe('New Map');
    expect(normalized.data.locations[0]!.pickOrder).toBe(7);
    expect(normalized.data.locations[0]!.room.$ref.id).toBe('foyer');
    expect(normalized.data.connections).toEqual(project.maps.world!.data.connections);
    const reopenedProject = structuredClone(project);
    reopenedProject.maps.world = normalized;
    const beforeCompiled = lowerSharedAuthoringProject(project);
    const afterCompiled = lowerSharedAuthoringProject(reopenedProject);
    expect(beforeCompiled.draft, JSON.stringify(beforeCompiled.diagnostics)).toBeDefined();
    expect(afterCompiled.draft, JSON.stringify(afterCompiled.diagnostics)).toBeDefined();
    if (beforeCompiled.draft && afterCompiled.draft) {
      expect(afterCompiled.draft.definitions.maps[0]!.connections).toEqual(
        beforeCompiled.draft.definitions.maps[0]!.connections,
      );
      expect(afterCompiled.draft.definitions.rooms).toEqual(beforeCompiled.draft.definitions.rooms);
      expect(afterCompiled.draft.definitions.maps[0]!.locations[0]!.pickOrder).toBe(7);
    }
  });
});
