import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultDialogueData } from '../../shared/project-schema/authoring-dialogues';
import { defaultSceneData, defaultSceneStep } from '../../shared/project-schema/authoring-scenes';
import {
  defaultTestData,
  defaultTestExpectation,
  defaultTestStep,
  parseTestData,
  testCharacterSubject,
  testInteractableSubject,
  testAudioFilterSchema,
  testDesiredAudioSchema,
  validateTestData,
} from '../../shared/project-schema/authoring-tests';
import { buildRuntimePlaybackSpecFromTestData } from '../../shared/project-schema/test-playback-projection';

describe('authoring tests schema', () => {
  it('lowers strict owner-qualified audio observations and text locale changes', () => {
    const filter = defaultTestExpectation('expect-audio-filter');
    filter.audioFilter = {
      target: { kind: 'instance', instanceOwner: { kind: 'session' }, instanceId: 'radio' },
      absent: false,
      filterKind: 'low-pass',
      cutoffHz: 800,
      order: 4,
      wet: 0.5,
      declaringOwner: { kind: 'scene', scene: 'opening' },
    };
    const audio = defaultTestExpectation('expect-desired-audio');
    audio.desiredAudio = {
      instanceId: 'background-music',
      absent: false,
      asset: 'track',
      purpose: 'music',
      loopRange: { startMs: 125, endMs: 1500 },
    };
    const step = defaultTestStep('set-text-locale');
    step.setTextLocale = { locale: 'fr' };
    step.expectations = [filter, audio];
    const data = parseTestData({ ...defaultTestData(), steps: [step] });
    expect(data).not.toBeNull();
    expect(buildRuntimePlaybackSpecFromTestData('audio', data!).spec).toMatchObject({
      steps: [
        {
          input: { type: 'set-text-locale', locale: 'fr' },
          expectations: [
            { type: 'expect-audio-filter', ...filter.audioFilter },
            { type: 'expect-desired-audio', ...audio.desiredAudio },
          ],
        },
      ],
    });
    expect(
      testAudioFilterSchema.safeParse({
        target: { kind: 'bus', purpose: 'ui-sound' },
        filterKind: 'any',
        absent: true,
      }).success,
    ).toBe(false);
    expect(testAudioFilterSchema.safeParse({ ...filter.audioFilter, absent: true }).success).toBe(
      false,
    );
    expect(testAudioFilterSchema.safeParse({ ...filter.audioFilter, order: 3 }).success).toBe(
      false,
    );
    expect(
      testDesiredAudioSchema.safeParse({
        ...audio.desiredAudio,
        loopRange: { startMs: 100, endMs: 100 },
      }).success,
    ).toBe(false);
    expect(testDesiredAudioSchema.safeParse({ ...audio.desiredAudio, absent: true }).success).toBe(
      false,
    );
  });

  it('lowers player-loop operands and preserves composite Scene choice identity', () => {
    const target = {
      kind: 'scene-choice' as const,
      recordId: 'opening',
      stepId: 'second-choice',
      optionId: 'yes',
    };
    const seen = defaultTestExpectation('expect-seen');
    seen.seenContent = { target, seen: true };
    const data = parseTestData({
      ...defaultTestData('Player loop'),
      steps: [
        {
          ...defaultTestStep('set-profile-state'),
          setProfileState: { unlocks: ['ending'], properties: { count: 2 }, seen: [target] },
          expectations: [seen],
        },
        { ...defaultTestStep('rollback'), rollback: { steps: 2, clamp: true } },
        defaultTestStep('quick-save'),
        defaultTestStep('set-voice-locale'),
      ],
    });
    expect(data).not.toBeNull();
    const result = buildRuntimePlaybackSpecFromTestData('player-loop', data!);
    expect(result.ok).toBe(true);
    expect(result.spec).toMatchObject({
      steps: [
        {
          input: {
            type: 'set-profile-state',
            unlocks: ['ending'],
            properties: { count: 2 },
            seen: [target],
          },
          expectations: [{ type: 'expect-seen', target, seen: true }],
        },
        { input: { type: 'rollback', steps: 2, clamp: true } },
        { input: { type: 'quick-save' } },
        { input: { type: 'set-voice-locale', locale: null } },
      ],
    });
    expect(
      parseTestData({
        ...defaultTestData('Invalid'),
        steps: [
          {
            ...defaultTestStep('set-profile-state'),
            setProfileState: { seen: [{ ...target, itemId: 'yes' }] },
          },
        ],
      }),
    ).toBeNull();
  });

  it('validates exact seen targets and invalidates non-tracked content', () => {
    const project = createAuthoringProject();
    const scene = defaultSceneData('Opening');
    const line = { ...defaultSceneStep('show-text'), id: 'line', seenKey: 'shared' };
    scene.events = [line];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: scene };
    const data = defaultTestData('Seen');
    const target = { kind: 'scene-text' as const, recordId: 'opening', seenKey: 'shared' };
    const seed = defaultTestStep('set-profile-state');
    seed.setProfileState = { seen: [target] };
    const seen = defaultTestExpectation('expect-seen');
    seen.seenContent = { target, seen: true };
    seed.expectations = [seen];
    data.steps = [seed];
    data.preview.selectedStepId = seed.id;
    const record = { id: 'seen', label: 'Seen', data };
    expect(validateTestData(project, 'seen', record)).toEqual([]);
    scene.events = [{ ...line, seenTracking: 'never' }];
    expect(validateTestData(project, 'seen', record)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/tests/seen/data/steps/0/setProfileState/seen/0' }),
        expect.objectContaining({
          path: '/tests/seen/data/steps/0/expectations/0/seenContent/target',
        }),
      ]),
    );
  });

  it('provides semantic playback defaults', () => {
    expect(defaultTestData('Smoke')).toMatchObject({
      kind: 'test',
      displayName: 'Smoke',
      steps: [{ id: 'start', input: 'tick', label: 'Start', tick: { deltaSeconds: 0 } }],
      preview: { selectedStepId: 'start' },
    });
    expect(defaultTestStep('dialogue-choice')).toMatchObject({
      input: 'dialogue-choice',
      dialogueChoice: { edgeId: 'choice' },
    });
    expect(defaultTestStep('scene-choice')).toMatchObject({
      input: 'scene-choice',
      sceneChoice: { optionId: 'choice' },
    });
    expect(defaultTestStep('navigate')).toMatchObject({
      input: 'navigate',
      navigate: { exitId: 'exit' },
    });
    expect(defaultTestStep('save')).toMatchObject({
      input: 'save',
      saveSlot: { slotId: 'autosave' },
      expectations: [],
    });
    expect(defaultTestStep('ui-click')).toMatchObject({
      input: 'ui-click',
      uiClick: { documentId: 'runtime_game', selector: '#target' },
    });
    expect(defaultTestData('Smoke').finalExpectations).toEqual([]);
    expect(defaultTestExpectation('trait')).toMatchObject({
      type: 'trait',
      operator: 'present',
      trait: { ownerKind: 'interactable', ownerId: '', traitId: 'trait' },
    });
    const structuredLayout = defaultTestExpectation('layout', 'eq');
    structuredLayout.layout = {
      layoutId: 'hud',
      field: 'state',
      value: { page: 2, flags: [true, false] },
    };
    expect(
      parseTestData({ ...defaultTestData('Smoke'), finalExpectations: [structuredLayout] }),
    ).not.toBeNull();
  });

  it('strictly rejects obsolete positional test forms while admitting selector clicks', () => {
    const data = defaultTestData('Smoke');
    expect(
      parseTestData({
        ...data,
        entrypoint: { $ref: { collection: 'scenes', id: 'opening' } },
      }),
    ).toBeNull();
    expect(
      parseTestData({
        ...data,
        steps: [
          {
            ...defaultTestStep('primary-activate'),
            subjectAction: {
              subject: {
                kind: 'item-stack',
                itemStack: { $ref: { collection: 'itemStacks', id: 'coins' } },
              },
            },
          },
        ],
      }),
    ).toBeNull();
    expect(
      parseTestData({
        ...data,
        steps: [
          {
            ...defaultTestStep('tick'),
            input: 'dialogue-option',
            dialogueOption: { optionIndex: 0 },
          },
        ],
      }),
    ).toBeNull();
    expect(
      parseTestData({
        ...data,
        steps: [
          {
            ...defaultTestStep('ui-click'),
            uiClick: { documentId: 'runtime_title', selector: '#start' },
          },
        ],
      }),
    ).not.toBeNull();
  });

  it('lowers spatial assertions and preserves an explicit pre-action opt-in', () => {
    const data = defaultTestData('Spatial');
    const expectation = defaultTestExpectation('spatial-clickable');
    expect(expectation.operator).toBe('present');
    expect(expectation.spatialClickable.allowInconclusive).toBe(false);
    expectation.spatialClickable = {
      targetKind: 'interactable',
      targetId: 'door',
      roomId: '',
      allowInconclusive: true,
    };
    data.steps = [
      {
        ...defaultTestStep('primary-activate'),
        subjectAction: { subject: testInteractableSubject('door') },
        verifyClickable: true,
        expectations: [expectation],
      },
    ];
    const parsed = parseTestData(data);
    expect(parsed).not.toBeNull();
    const result = buildRuntimePlaybackSpecFromTestData('spatial', parsed!);
    expect(result.ok).toBe(true);
    expect(result.spec).toMatchObject({
      steps: [
        {
          verifyClickable: true,
          input: { type: 'primary-activate', subject: { kind: 'interactable', id: 'door' } },
          expectations: [
            {
              type: 'spatial-clickable',
              targetKind: 'interactable',
              targetId: 'door',
              allowInconclusive: true,
            },
          ],
        },
      ],
    });
    expect(
      parseTestData({
        ...data,
        steps: [{ ...data.steps[0], verifyClickable: 'true' }],
      }),
    ).toBeNull();
  });

  it('accepts only canonical authored save-slot identities', () => {
    const project = createAuthoringProject();
    const diagnosticsFor = (slotId: string) => {
      const data = defaultTestData('Smoke');
      data.steps = [{ ...defaultTestStep('save'), saveSlot: { slotId } }];
      data.preview.selectedStepId = data.steps[0]!.id;
      return validateTestData(project, 'smoke', { id: 'smoke', label: 'Smoke', data });
    };

    expect(diagnosticsFor('autosave')).toEqual([]);
    expect(diagnosticsFor('slot-0')).toEqual([]);
    expect(diagnosticsFor('slot-54')).toEqual([]);
    for (const slotId of ['54', 'slot54', 'manual-54', 'slot-054'])
      expect(diagnosticsFor(slotId)).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            path: '/tests/smoke/data/steps/0/saveSlot/slotId',
            severity: 'error',
            message: "Save slot must be 'autosave' or 'slot-N' for a non-negative integer N.",
          }),
        ]),
      );
  });

  it('validates referenced semantic subjects and duplicate step IDs', () => {
    const project = createAuthoringProject();
    const data = defaultTestData('Smoke');
    data.steps = [
      {
        ...defaultTestStep('run-interaction'),
        id: 'step',
        label: 'Interaction',
        runInteraction: {
          verb: { $ref: { collection: 'verbs', id: 'missing-verb' } },
          bindings: [
            { slotId: 'character', subject: testCharacterSubject('missing-character') },
            { slotId: 'interactable', subject: testInteractableSubject('missing-interactable') },
          ],
        },
      },
      { ...defaultTestStep('tick'), id: 'step', label: 'Duplicate' },
    ];
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };

    expect(validateTestData(project, 'smoke', project.tests.smoke)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/tests/smoke/data/steps/1/id', severity: 'error' }),
        expect.objectContaining({
          path: '/tests/smoke/data/steps/0/runInteraction/verb/$ref',
          severity: 'error',
        }),
        expect.objectContaining({
          path: '/tests/smoke/data/steps/0/runInteraction/bindings/0/subject/character/$ref',
          severity: 'error',
        }),
        expect.objectContaining({
          path: '/tests/smoke/data/steps/0/runInteraction/bindings/1/subject/interactable/$ref',
          severity: 'error',
        }),
      ]),
    );
  });

  it('validates typed expectation operators, targets, and duplicate IDs', () => {
    const project = createAuthoringProject();
    const data = defaultTestData('Smoke');
    const invalidRoom = defaultTestExpectation('current-room', 'eq');
    invalidRoom.id = 'same';
    invalidRoom.currentRoom.roomId = 'missing-room';
    const invalidTrait = defaultTestExpectation('trait', 'eq');
    invalidTrait.id = 'same';
    invalidTrait.trait.ownerId = 'missing-instance';
    invalidTrait.trait.traitId = 'missing-trait';
    data.steps[0]!.expectations = [invalidRoom, invalidTrait];
    data.finalExpectations = [
      {
        ...defaultTestExpectation('property', 'gt'),
        property: {
          scope: 'global',
          ownerId: '',
          propertyId: 'missing-property',
          value: 'not-a-number',
        },
      },
    ];
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };

    expect(validateTestData(project, 'smoke', project.tests.smoke)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/tests/smoke/data/steps/0/expectations/1/id' }),
        expect.objectContaining({
          path: '/tests/smoke/data/steps/0/expectations/0/currentRoom/roomId',
        }),
        expect.objectContaining({ path: '/tests/smoke/data/steps/0/expectations/1/operator' }),
        expect.objectContaining({ path: '/tests/smoke/data/steps/0/expectations/1/trait/ownerId' }),
        expect.objectContaining({ path: '/tests/smoke/data/steps/0/expectations/1/trait/traitId' }),
        expect.objectContaining({ path: '/tests/smoke/data/finalExpectations/0/property/value' }),
        expect.objectContaining({
          path: '/tests/smoke/data/finalExpectations/0/property/propertyId',
        }),
      ]),
    );
  });

  it('accepts and validates explicit seenKey targets on Dialogue and Scene choices', () => {
    const project = createAuthoringProject();
    const inline = (text: string) => ({
      markup: 'plain' as const,
      source: { kind: 'inline' as const, text },
    });
    project.dialogues.opening = {
      id: 'opening',
      label: 'Opening',
      data: {
        ...defaultDialogueData('Opening'),
        entryBlockId: 'choose',
        blocks: [{ id: 'choose', type: 'choice', label: 'Choose' }],
        edges: [
          {
            id: 'yes',
            kind: 'choice',
            fromBlockId: 'choose',
            toBlockId: 'choose',
            label: inline('Yes'),
            effects: [],
            logged: true,
            autosaveSafePoint: false,
            seenKey: 'dialogue-choice-key',
          },
        ],
        completion: { kind: 'end' },
      },
    };
    project.scenes.after = {
      id: 'after',
      label: 'After',
      data: {
        ...defaultSceneData('After'),
        events: [
          {
            ...defaultSceneStep('choice', 'pick'),
            type: 'choice',
            prompt: null,
            options: [
              {
                id: 'opt-a',
                label: inline('Option A'),
                effects: [],
                targetStepId: 'pick',
                seenKey: 'scene-choice-key',
              },
            ],
          },
        ],
      },
    };
    const data = defaultTestData('ChoiceSeenKeys');
    data.steps = [
      {
        ...defaultTestStep('set-profile-state'),
        id: 'start',
        setProfileState: {
          seen: [
            { kind: 'dialogue-choice', recordId: 'opening', seenKey: 'dialogue-choice-key' },
            { kind: 'scene-choice', recordId: 'after', seenKey: 'scene-choice-key' },
          ],
        },
        expectations: [
          {
            ...defaultTestExpectation('expect-seen', 'eq'),
            id: 'd-choice-key',
            seenContent: {
              target: {
                kind: 'dialogue-choice',
                recordId: 'opening',
                seenKey: 'dialogue-choice-key',
              },
              seen: true,
            },
          },
          {
            ...defaultTestExpectation('expect-seen', 'eq'),
            id: 's-choice-key',
            seenContent: {
              target: { kind: 'scene-choice', recordId: 'after', seenKey: 'scene-choice-key' },
              seen: true,
            },
          },
        ],
      },
    ];
    project.tests.choice_seen = { id: 'choice_seen', label: 'ChoiceSeenKeys', data };
    expect(parseTestData(data)).not.toBeNull();
    expect(validateTestData(project, 'choice_seen', project.tests.choice_seen)).toEqual([]);
  });

  it('strictly rejects retired generic assertion payloads', () => {
    const data = defaultTestData('Smoke');
    expect(
      parseTestData({
        ...data,
        steps: [
          {
            ...defaultTestStep('tick'),
            assertions: [{ type: 'lua', value: 'return true' }],
          },
        ],
      }),
    ).toBeNull();
  });
});
