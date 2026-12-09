import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import {
  defaultRoomData,
  parseRoomData,
  roomInteractableRef,
  roomRoomRef,
  roomStageAnchorIds,
  validateRoomData,
} from '../../shared/project-schema/authoring-rooms';

describe('authoring rooms schema', () => {
  it('rejects the retired fallback placement even when null', () => {
    expect(
      parseRoomData({ ...defaultRoomData('Foyer'), fallbackInteractablePlacementId: null }),
    ).toBeNull();
  });

  it('requires the ordered Stage stack and rejects retired Room anchors', () => {
    const current = defaultRoomData('Foyer');
    const { stages: _stages, ...retired } = current;
    expect(parseRoomData(retired)).toBeNull();
    expect(parseRoomData({ ...current, anchors: [] })).toBeNull();
    expect(parseRoomData({ ...current, background: null })).toBeNull();
    expect(parseRoomData({ ...current, presentationSpace: {} })).toBeNull();
    expect(parseRoomData({ ...current, overlays: [] })).toBeNull();
    expect(parseRoomData({ ...current, environments: [] })).toBeNull();
  });

  it('provides typed room defaults', () => {
    expect(defaultRoomData('Foyer')).toMatchObject({
      kind: 'room',
      displayName: 'Foyer',
      description: { markup: 'active-text', source: { kind: 'inline', text: '' } },
      stages: [{ inline: { id: 'default', space: 'canvas-2d', nodes: [] } }],
      lifecycle: {
        canEnter: { kind: 'always' },
        canLeave: { kind: 'always' },
      },
      exits: [],
    });
  });

  it('authors Room Interactable occurrences against exact declared Instance identities', () => {
    const data = defaultRoomData('Foyer');
    data.stages = [
      {
        inline: { id: 'default', space: 'canvas-2d', nodes: [{ id: 'key' }] },
        slotClaims: [
          {
            node: ['key'],
            placementId: 'key-placement',
            occupants: [
              {
                id: 'key-occurrence',
                interactable: roomInteractableRef('key-instance'),
                condition: { kind: 'always' },
                visible: true,
              },
            ],
          },
        ],
      },
    ];

    const parsed = parseRoomData(data);
    const mount = parsed?.stages[0];
    expect(
      mount && 'slotClaims' in mount && mount.slotClaims?.[0]?.occupants?.[0]?.interactable,
    ).toEqual({
      $ref: { registry: 'interactableInstances', id: 'key-instance' },
    });
  });

  it('validates room dependencies and subrecord IDs', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    const data = defaultRoomData('Foyer');
    data.stages[0]!.camera = 'missing-camera';
    data.exits = [
      {
        id: 'exit',
        label: 'Exit',
        direction: 'north',
        target: roomRoomRef('missing-room'),
        condition: { kind: 'always' },
        onRejected: [],
      },
      {
        id: 'exit',
        label: 'Duplicate',
        direction: 'north',
        target: roomRoomRef('missing-room'),
        condition: { kind: 'always' },
        onRejected: [],
      },
    ];
    data.stages[0]!.slotClaims = [
      { node: ['lamp'], placementId: 'lamp' },
      { node: ['lamp'], placementId: 'lamp' },
    ];
    project.rooms.foyer.data = data;

    expect(validateRoomData(project, 'foyer', project.rooms.foyer)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/rooms/foyer/data/stages/0/camera',
          severity: 'error',
        }),
        expect.objectContaining({ path: '/rooms/foyer/data/exits/1/id', severity: 'error' }),
        expect.objectContaining({
          path: '/rooms/foyer/data/exits/1/direction',
          severity: 'error',
        }),
        expect.objectContaining({
          path: '/rooms/foyer/data/exits/0/target/$ref',
          severity: 'error',
        }),
        expect.objectContaining({
          path: '/rooms/foyer/data/stages/0/slotClaims/1',
          severity: 'error',
        }),
      ]),
    );
  });

  it('accepts same-Room exits as real self-loop navigation', () => {
    const project = createAuthoringProject();
    const data = defaultRoomData('Foyer');
    data.exits = [
      {
        id: 'self-loop',
        label: 'Re-enter Foyer',
        direction: 'north',
        target: roomRoomRef('foyer'),
        condition: { kind: 'always' },
        onRejected: [],
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data };

    expect(
      validateRoomData(project, 'foyer', project.rooms.foyer).filter(
        (diagnostic) => diagnostic.path === '/rooms/foyer/data/exits/0/target/$ref',
      ),
    ).toEqual([]);
  });

  it('validates mounted Camera and Anchor identities', () => {
    const project = createAuthoringProject();
    const data = defaultRoomData('Foyer');
    data.stages = [
      {
        camera: 'close-up',
        inline: {
          id: 'first',
          space: 'canvas-2d',
          nodes: [
            { id: 'desk', anchor: true, bounds: { x: 384, y: 432, width: 384, height: 216 } },
          ],
        },
      },
      {
        camera: 'desk',
        inline: {
          id: 'second',
          space: 'canvas-2d',
          nodes: [
            { id: 'desk', anchor: true, bounds: { x: 960, y: 432, width: 384, height: 216 } },
          ],
        },
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data };

    expect(validateRoomData(project, 'foyer', project.rooms.foyer)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/rooms/foyer/data/stages/0/camera',
          severity: 'error',
        }),
        expect.objectContaining({ code: 'spatial.invalid_room_anchor', severity: 'error' }),
        expect.objectContaining({
          path: '/rooms/foyer/data/stages/1/camera',
          severity: 'error',
        }),
      ]),
    );
  });

  it('discovers only unique mounted Canvas Anchors, including nested Stage nodes', () => {
    const project = createAuthoringProject();
    const bounds = { x: 100, y: 100, width: 100, height: 100 };
    project.stages.shared = {
      id: 'shared',
      label: 'Shared',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [{ id: 'group', children: [{ id: 'door', anchor: true, bounds }] }],
      },
    };
    const room = defaultRoomData('Foyer');
    room.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          nodes: [
            { id: 'desk', anchor: true, bounds },
            { id: 'unbounded', anchor: true },
          ],
        },
      },
      { slotId: 'shared', stage: { $ref: { collection: 'stages', id: 'shared' } } },
      {
        inline: { id: 'world', space: 'world-3d', nodes: [{ id: 'other', anchor: true, bounds }] },
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: room };
    expect(roomStageAnchorIds(project, 'foyer')).toEqual(['desk', 'door']);
    room.stages.push({
      slotId: 'duplicate',
      stage: { $ref: { collection: 'stages', id: 'shared' } },
    });
    expect(roomStageAnchorIds(project, 'foyer')).toEqual(['desk']);
  });

  it('validates mounted Stage cast pose/expression and Hook Registry resources', () => {
    const project = createAuthoringProject();
    project.characters.guard = { id: 'guard', label: 'Guard', data: defaultCharacterData('Guard') };
    const data = defaultRoomData('Foyer');
    data.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          nodes: [{ id: 'doorway', bounds: { x: 0, y: 0, width: 100, height: 100 } }],
          cast: [
            {
              id: 'guard',
              node: ['doorway'],
              character: { $ref: { collection: 'characters', id: 'guard' } },
              condition: { kind: 'always' },
              poseId: 'missing-pose',
              expressionId: 'missing-expression',
            },
          ],
        },
      },
    ];
    data.scriptHooks = [
      {
        hook: 'resolve',
        handler: {
          module: { $ref: { collection: 'scripts', id: 'missing-compose' } },
          export: 'compose',
        },
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data };

    expect(validateRoomData(project, 'foyer', project.rooms.foyer)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/rooms/foyer/data/stages/0/inline/cast/0/poseId',
          severity: 'error',
        }),
        expect.objectContaining({
          path: '/rooms/foyer/data/stages/0/inline/cast/0/expressionId',
          severity: 'error',
        }),
        expect.objectContaining({
          path: '/rooms/foyer/data/scriptHooks/0/handler/module/$ref',
          severity: 'error',
        }),
      ]),
    );
  });
});
