import { describe, expect, it } from 'vite-plus/test';
import { toJsonValue } from '@/project/json-value';
import { createInitialCommandBusState, executeCommand } from './command-test-utils';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultInteractableData } from '../../shared/project-schema/authoring-interactables';
import { defaultHotspotBehavior } from '../../shared/project-schema/authoring-hotspots';

function spriteAlphaInteractable(label = 'Lamp') {
  const data = defaultInteractableData(label);
  data.presentation.inputRegions = [
    {
      ...defaultHotspotBehavior(label),
      shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
      sampleVisualAlpha: true,
    },
  ];
  return data;
}

describe('hotspot commands', () => {
  it('rejects retired Room and stale Interactable hotspot rename commands without patches', () => {
    const project = createAuthoringProject();
    const room = defaultRoomData('Foyer');
    room.features.push({
      id: 'door',
      label: 'Door',
      traits: [],
      localProperties: [],
      defaultProperties: [],
      inventories: [],
    });
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: room };
    project.interactables.lamp = {
      id: 'lamp',
      label: 'Lamp',
      data: spriteAlphaInteractable(),
    };
    const state = createInitialCommandBusState(toJsonValue(project));

    const roomRename = executeCommand(state, {
      type: 'room.renameHotspot',
      payload: { roomId: 'foyer', hotspotId: 'missing', nextId: 'door' },
    });
    expect(roomRename.ok).toBe(false);
    expect(roomRename.diagnostics[0]?.message).toContain('Unknown command');

    const interactableRename = executeCommand(state, {
      type: 'interactable.renameHotspot',
      payload: { interactableId: 'lamp', hotspotId: 'missing', nextId: 'renamed' },
    });
    expect(interactableRename.ok).toBe(false);
    expect(interactableRename.diagnostics[0]?.message).toBe('Hotspot does not exist.');
  });

  it('can delete an Interactable Input Region without removing its semantic Feature', () => {
    const project = createAuthoringProject();
    const interactable = spriteAlphaInteractable();
    interactable.features.push({
      id: 'switch',
      label: 'Switch',
      traits: [],
      localProperties: [],
      defaultProperties: [],
      inventories: [],
    });
    interactable.presentation.inputRegions[0]!.target = {
      kind: 'owner-feature',
      featureId: 'switch',
    };
    project.interactables.lamp = { id: 'lamp', label: 'Lamp', data: interactable };
    const state = createInitialCommandBusState(toJsonValue(project));

    const switched = executeCommand(state, {
      type: 'interactable.deleteHotspot',
      payload: { interactableId: 'lamp', hotspotId: 'primary' },
    });
    expect(switched.ok).toBe(true);
    expect(switched.document).toMatchObject({
      interactables: {
        lamp: { data: { features: [{ id: 'switch' }], presentation: { inputRegions: [] } } },
      },
    });
  });
});
