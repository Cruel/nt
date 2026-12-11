import { describe, expect, it } from 'vite-plus/test';
import { toJsonValue } from '@/project/json-value';
import { createInitialCommandBusState, executeCommand, undoCommand } from './command-test-utils';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultInteractionProgram } from '../../shared/project-schema/authoring-interaction-programs';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
} from '../../shared/project-schema/authoring-interactables';
import { roomDestroyInteractableInstanceCommand } from '@/commands/builtin-commands';
import { nativeViewRecordGraphSnapshotFixture } from '../test-support/native-renderer-graph-fixture';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';

const occupants = (document: unknown) =>
  (document as AuthoringProject).rooms.foyer!.data.stages![0]!.slotClaims![0]!.occupants;
function fixture() {
  const project = createAuthoringProject();
  const room = defaultRoomData('Foyer');
  room.stages = [
    {
      inline: {
        id: 'default',
        space: 'canvas-2d',
        nodes: [{ id: 'slot', bounds: { x: 0, y: 0, width: 20, height: 20 } }],
      },
      slotClaims: [
        {
          node: ['slot'],
          placementId: 'key-placement',
          occupants: [
            {
              id: 'key-occurrence',
              interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
              condition: { kind: 'always' },
              visible: true,
            },
          ],
        },
      ],
    },
  ];
  project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: room };
  project.interactables.key = { id: 'key', label: 'Key', data: defaultInteractableData('Key') };
  project.interactableInstances.key = defaultInteractableInstanceData('key', 'key', {
    kind: 'room',
    room: { $ref: { collection: 'rooms', id: 'foyer' } },
  });
  return project;
}

describe('Room Stage slot claim commands', () => {
  it('adds a second exact occurrence to a slot without cloning the Instance and undoes it', () => {
    const project = fixture();
    const initial = createInitialCommandBusState(toJsonValue(project));
    const request = {
      type: 'room.addInteractableOccurrence',
      payload: {
        roomId: 'foyer',
        instanceId: 'key',
        occurrenceId: 'second',
        placementId: 'key-placement',
      },
    };
    const result = executeCommand(initial, request);
    expect(result.ok).toBe(true);
    expect(occupants(result.document)?.map((item) => item.id)).toEqual([
      'key-occurrence',
      'second',
    ]);
    expect((result.document as AuthoringProject).interactableInstances).toEqual(
      project.interactableInstances,
    );
    expect(undoCommand(result.state).document).toEqual(initial.document);
    expect(executeCommand(result.state, request).ok).toBe(false);
  });
  it('rejects retired geometry commands rather than mutating parallel Room fields', () => {
    const initial = createInitialCommandBusState(toJsonValue(fixture()));
    for (const type of [
      'room.translateSelection',
      'room.resizeSelection',
      'room.setPlacementBounds',
      'room.addPresentationContent',
      'room.deleteSelection',
      'room.placeInteractable',
      'room.setFallbackInteractablePlacement',
      'room.reorderPresentation',
      'room.moveInteractableToPlacement',
      'room.detachInteractablePlacement',
      'room.addHotspot',
    ]) {
      const result = executeCommand(initial, { type, payload: {} });
      expect(result.ok).toBe(false);
      expect(result.diagnostics[0]?.message).toContain('Unknown command');
      expect(result.state.document).toEqual(initial.document);
    }
  });
  it('separates occurrence removal, semantic unplacement, and destruction', () => {
    const project = fixture();
    const initial = {
      ...createInitialCommandBusState(toJsonValue(project)),
      graphSnapshot: nativeViewRecordGraphSnapshotFixture(project),
      projectInstanceId: 'project-instance',
      projectRevision: 1,
    };

    const occurrenceOnly = executeCommand(initial, {
      type: 'room.removeInteractableOccurrence',
      payload: { roomId: 'foyer', occurrenceId: 'key-occurrence' },
    });
    expect(occurrenceOnly.ok).toBe(true);
    expect(
      (occurrenceOnly.document as typeof project).interactableInstances.key?.location.kind,
    ).toBe('room');
    expect(occupants(occurrenceOnly.document)).toEqual([]);

    const unplaced = executeCommand(initial, {
      type: 'room.unplaceInteractableInstance',
      payload: { instanceId: 'key' },
    });
    expect(unplaced.ok).toBe(true);
    expect((unplaced.document as typeof project).interactableInstances.key?.location).toEqual({
      kind: 'unplaced',
    });
    expect(occupants(unplaced.document)).toEqual([]);

    const destroyed = executeCommand(initial, {
      type: 'room.destroyInteractableInstance',
      payload: { instanceId: 'key' },
    });
    expect(destroyed.ok).toBe(true);
    expect((destroyed.document as typeof project).interactableInstances.key).toBeUndefined();
    expect(occupants(destroyed.document)).toEqual([]);
  });

  it('blocks Instance destruction while typed references remain', () => {
    const project = createAuthoringProject();
    project.interactables.key = { id: 'key', label: 'Key', data: defaultInteractableData('Key') };
    project.interactableInstances.key = defaultInteractableInstanceData('key', 'key');
    project.undefinedInteractionProgram = defaultInteractionProgram();
    project.undefinedInteractionProgram.instructions.push({
      id: 'move-key',
      kind: 'move-instance',
      subject: {
        kind: 'interactable',
        interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
      },
      location: { kind: 'unplaced' },
    });
    const target = { kind: 'project-field' as const, path: '/interactableInstances/key' };
    const source = { kind: 'project-field' as const, path: '/undefinedInteractionProgram' };
    const initial = {
      ...createInitialCommandBusState(toJsonValue(project)),
      graphSnapshot: nativeViewRecordGraphSnapshotFixture(project, {
        nodes: [
          { key: target, keyText: JSON.stringify(target), owningPath: target.path, label: 'Key' },
          {
            key: source,
            keyText: JSON.stringify(source),
            owningPath: source.path,
            label: 'Program',
          },
        ],
        edges: [
          {
            id: 'native-instance-program-reference',
            source,
            target,
            sourcePath: '/undefinedInteractionProgram/instructions/0/subject/interactable/$ref',
            targetPath: target.path,
            role: 'explicit-ref',
            facets: ['reference-integrity', 'tooling-reference'],
            targetImpactPaths: [target.path],
            repair: { kind: 'blocked', reason: 'Instance remains referenced.' },
          },
        ],
      }),
      projectInstanceId: 'project-instance',
      projectRevision: 1,
    };

    const destroyed = executeCommand(initial, {
      type: 'room.destroyInteractableInstance',
      payload: { instanceId: 'key' },
    });

    expect(destroyed.ok).toBe(false);
    expect(destroyed.state.document).toEqual(initial.document);
    expect(destroyed.diagnostics).toEqual([
      expect.objectContaining({
        severity: 'error',
        path: '/interactableInstances/key',
        message: expect.stringContaining('confirmed native dependencies'),
      }),
    ]);
  });

  it('fails closed when Instance destruction has no current dependency graph', () => {
    const project = createAuthoringProject();
    project.interactables.key = { id: 'key', label: 'Key', data: defaultInteractableData('Key') };
    project.interactableInstances.key = defaultInteractableInstanceData('key', 'key');
    const document = toJsonValue(project);

    const result = roomDestroyInteractableInstanceCommand({
      document,
      savedDocument: document,
      payload: { instanceId: 'key' },
      request: {
        type: 'room.destroyInteractableInstance',
        payload: { instanceId: 'key' },
        originSaveUnitId: 'test:room',
        persistencePolicy: 'manual-save',
      },
      graphSnapshot: null,
      projectInstanceId: 'test:project',
      projectRevision: 1,
    });

    expect(result.patches).toEqual([]);
    expect(result.diagnostics).toEqual([
      expect.objectContaining({
        severity: 'error',
        message: 'The dependency graph is not ready for the current project revision.',
        path: '/interactableInstances/key',
      }),
    ]);
  });
});
