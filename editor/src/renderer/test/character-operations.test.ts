import { describe, expect, it } from 'vite-plus/test';
import { createInitialCommandBusState, executeCommand, undoCommand } from './command-test-utils';
import { toJsonValue } from '@/project/json-value';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  characterAssetRef,
  defaultCharacterData,
  type CharacterData,
} from '../../shared/project-schema/authoring-characters';

describe('character commands', () => {
  it('creates typed character data through entity.createRecord', () => {
    const project = createAuthoringProject();
    const state = createInitialCommandBusState(toJsonValue(project));

    const result = executeCommand(state, {
      type: 'entity.createRecord',
      payload: { collection: 'characters', entityId: 'iris', label: 'Iris' },
    });

    expect(result.ok).toBe(true);
    expect(result.document).toMatchObject({
      characters: {
        iris: {
          data: {
            kind: 'character',
            displayName: 'Iris',
            profiles: [
              {
                id: 'stage',
                defaultPoseId: 'default',
                poses: [{ id: 'default' }],
              },
            ],
            expressions: [{ id: 'neutral' }],
          },
        },
      },
    });
  });

  it('patches valid character data and rejects invalid data', () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    let state = createInitialCommandBusState(toJsonValue(project));

    const invalid = executeCommand(state, {
      type: 'character.replaceData',
      payload: { characterId: 'iris', data: { ...defaultCharacterData('Iris'), poses: [] } },
    });
    expect(invalid.ok).toBe(false);

    const next = {
      ...defaultCharacterData('Iris'),
      dialogue: { name: 'Iris V.', nameColor: null, textColor: null, styleClass: 'hero' },
    };
    const valid = executeCommand(state, {
      type: 'character.replaceData',
      label: 'Set character dialogue style',
      payload: { characterId: 'iris', data: next },
    });
    expect(valid.ok).toBe(true);
    expect(valid.document).toMatchObject({
      characters: { iris: { data: { dialogue: { name: 'Iris V.', styleClass: 'hero' } } } },
    });

    state = valid.state;
    expect(undoCommand(state).document).toMatchObject({
      characters: { iris: { data: { dialogue: { name: 'Iris', styleClass: '' } } } },
    });
  });

  it('retains mixed layered and Model profiles through replacement and undo', () => {
    const project = createAuthoringProject();
    const original = defaultCharacterData('Iris');
    project.characters.iris = { id: 'iris', label: 'Iris', data: original };
    const state = createInitialCommandBusState(toJsonValue(project));
    const model: CharacterData['profiles'][number] = {
      kind: 'model-3d',
      id: 'world',
      label: 'World',
      asset: characterAssetRef('hero-model'),
      defaultPoseId: 'idle',
      poses: [{ id: 'idle', label: 'Idle', morphWeights: { smile: 0.4 } }],
      automaticAnimations: {
        blink: { mode: 'random-range', minIntervalMs: 1000, maxIntervalMs: 2000, clip: 'Blink' },
        speaking: { morphWeights: { jaw: 0.7 } },
      },
    };
    const next: CharacterData = { ...original, profiles: [...original.profiles, model] };
    const result = executeCommand(state, {
      type: 'character.replaceData',
      payload: { characterId: 'iris', data: next },
    });
    expect(result.ok).toBe(true);
    expect(result.document).toMatchObject({
      characters: { iris: { data: { profiles: next.profiles } } },
    });
    expect(undoCommand(result.state).document).toMatchObject({
      characters: { iris: { data: { profiles: original.profiles } } },
    });
    const rejected = executeCommand(state, {
      type: 'character.replaceData',
      payload: {
        characterId: 'iris',
        data: {
          ...next,
          profiles: [
            ...original.profiles,
            { ...model, poses: [{ id: 'idle', label: 'Idle', morphWeights: { smile: 5 } }] },
          ],
        },
      },
    });
    expect(rejected.ok).toBe(false);
  });
});
