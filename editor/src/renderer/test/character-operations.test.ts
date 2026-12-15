import { describe, expect, it } from 'vite-plus/test';
import {
  createInitialCommandBusState,
  executeCommand,
  undoCommand,
  redoCommand,
} from './command-test-utils';
import { createCharacterProfile, switchCharacterProfileKind } from '@/project/character-operations';
import { toJsonValue } from '@/project/json-value';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  characterAssetRef,
  defaultCharacterData,
  type CharacterData,
} from '../../shared/project-schema/authoring-characters';

describe('character commands', () => {
  it('switches a profile kind while preserving identity and pruning its mappings atomically', () => {
    const original: CharacterData = defaultCharacterData('Iris');
    original.profiles.push(createCharacterProfile('other', 'Other', 'model-3d', 'hero-model'));
    original.expressions[0]!.profiles = [
      { profileId: 'stage', layers: [] },
      { profileId: 'other', morphWeights: { smile: 1 } },
    ];
    original.appearances.push({
      id: 'costume',
      label: 'Costume',
      profiles: [{ profileId: 'stage', layers: [] }],
    });
    original.gestures.push({
      id: 'wave',
      label: 'Wave',
      profiles: [{ profileId: 'other', clip: 'Wave', cues: [] }],
    });
    original.idles.push({
      id: 'idle',
      label: 'Idle',
      kind: 'bob',
      amplitude: 1,
      periodMs: 1000,
      clock: 'unscaled-presentation',
      profiles: [{ profileId: 'other', clip: 'Idle' }],
    });
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: original };
    const state = createInitialCommandBusState(toJsonValue(project));
    const next = switchCharacterProfileKind(original, 'other', 'layered-2d');
    expect(next.profiles[1]).toEqual(createCharacterProfile('other', 'Other', 'layered-2d'));
    expect(next.expressions[0]!.profiles).toEqual([{ profileId: 'stage', layers: [] }]);
    expect(next.appearances).toEqual(original.appearances);
    expect(next.gestures[0]!.profiles).toEqual([]);
    expect(next.idles[0]!.profiles).toEqual([]);
    const result = executeCommand(state, {
      type: 'character.replaceData',
      payload: { characterId: 'iris', data: next },
    });
    expect(result.ok).toBe(true);
    const undone = undoCommand(result.state);
    expect(undone.document).toEqual(state.document);
    expect(redoCommand(undone.state).document).toEqual(result.document);
  });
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
