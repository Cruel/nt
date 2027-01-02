import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  defaultSceneData,
  defaultSceneStep,
  sceneAssetRef,
  sceneCharacterRef,
  sceneDataSchema,
  sceneDialogueRef,
  sceneStepDataSchema,
  sceneStepTypeValues,
  sceneVariableRef,
  validateSceneData,
} from '../../shared/project-schema/authoring-scenes';
import { defaultVariableData } from '../../shared/project-schema/authoring-variables';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import { defaultVerbData } from '../../shared/project-schema/authoring-verbs';
import { defaultInteractableInstanceData } from '../../shared/project-schema/authoring-interactables';
import { buildScenePreviewDocumentData } from '../../shared/project-schema/scene-project';
import { compileAudioFilterTarget } from '../../shared/project-schema/authoring-audio';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import { assetDataFromImportMetadata } from '../../shared/project-schema/authoring-assets';
import { compileNativeFixture, nativeIt } from './native-compiler-fixture';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';
import { sceneRecordSchema } from '../../shared/project-schema/authoring-records';

describe('authoring scenes', () => {
  it.each(sceneStepTypeValues)('reopens a saved default %s Event', (type) => {
    const record = {
      id: 'scene',
      label: 'Scene',
      data: { ...defaultSceneData('Scene'), events: [defaultSceneStep(type, 'event')] },
    };
    const reopened = sceneRecordSchema.safeParse(
      decodeSparseRecordYaml('scenes', encodeSparseRecordYaml('scenes', record)),
    );
    expect(reopened.error?.issues ?? []).toEqual([]);
    expect(reopened.data).toMatchObject(sceneRecordSchema.parse(record));
  });

  nativeIt('preserves Voice speaker and opt-out through YAML and compiled lowering', () => {
    const project = createAuthoringProject();
    project.characters.hero = { id: 'hero', label: 'Hero', data: defaultCharacterData('Hero') };
    project.assets.voice = {
      id: 'voice',
      label: 'Voice',
      data: assetDataFromImportMetadata({
        kind: 'audio',
        projectRelativePath: 'assets/audio/voice.ogg',
        extension: '.ogg',
        byteSize: 10,
        contentHash: 'voice-hash',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'voice.ogg',
        originalPath: '/tmp/voice.ogg',
        imageMetadata: null,
      }),
    };
    const data = defaultSceneData('Speech');
    const cue = sceneStepDataSchema.parse({
      ...defaultSceneStep('audio-cue'),
      id: 'voice',
      purpose: 'voice',
      asset: sceneAssetRef('voice'),
      causality: 'causal',
      speaker: sceneCharacterRef('hero'),
      speechSync: false,
      startMs: 125,
      duck: false,
    });
    data.events = [cue];
    project.scenes.speech = { id: 'speech', label: 'Speech', data };
    project.entrypoint = { kind: 'scene', id: 'speech' };
    const record = project.scenes.speech;
    expect(
      sceneRecordSchema.parse(
        decodeSparseRecordYaml('scenes', encodeSparseRecordYaml('scenes', record)),
      ),
    ).toEqual(sceneRecordSchema.parse(record));
    expect(validateSceneData(project, 'speech', record)).toEqual([]);
    const result = compileNativeFixture(project);
    expect(result.definitions.scenes[0]?.program.events[0]?.instruction).toMatchObject({
      kind: 'audio-cue',
      speaker: { kind: 'character', id: 'hero' },
      speechSync: false,
      startMs: 125,
      duck: false,
    });
    record.data.events = [sceneStepDataSchema.parse({ ...cue, purpose: 'sound-effect' })];
    expect(validateSceneData(project, 'speech', record)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ message: 'Speech options require Voice playback.' }),
        expect.objectContaining({ message: 'Ducking is only supported on Voice cues.' }),
      ]),
    );
  });
  it('round-trips sparse Audio Spatial Bindings and rejects the obsolete field', () => {
    const cue = { ...defaultSceneStep('audio-cue'), id: 'cue' };
    const encode = (event: unknown) =>
      encodeSparseRecordYaml('scenes', {
        id: 'cue-scene',
        label: 'Cue',
        data: { ...defaultSceneData('Cue'), events: [event] },
      });
    const decode = (source: string) =>
      sceneRecordSchema.safeParse(decodeSparseRecordYaml('scenes', source));
    expect(encode(cue)).not.toContain('spatialBinding');
    expect(decode(encode(cue)).data?.data.events[0]).toMatchObject({ spatialBinding: null });
    const bindings = [
      { kind: 'scene-actor', slotId: 'guide' },
      {
        kind: 'room-anchor',
        room: { $ref: { collection: 'rooms', id: 'hall' } },
        anchorId: 'left',
      },
      {
        kind: 'stage-node',
        owner: 'room',
        room: { $ref: { collection: 'rooms', id: 'hall' } },
        slotId: 'default',
        address: { compositionInstances: [], terminal: ['shelf', 'radio'] },
        attenuation: { model: 'linear', maxDistance: 40, silenceDistance: 50 },
        cone: { innerDegrees: 60, outerDegrees: 120 },
      },
      {
        kind: 'character-presentation',
        actor: { kind: 'scoped', instanceId: 'host' },
        mode: 'pan',
      },
    ];
    for (const spatialBinding of bindings) {
      const source = encode({ ...cue, spatialBinding });
      expect(decode(source).data?.data.events[0]).toMatchObject({ spatialBinding });
      expect(decode(source.replace('spatialBinding:', 'panSource:')).success).toBe(false);
      for (const sampling of ['snapshot', 'track'] as const) {
        const sampled = { ...cue, spatialBinding: { ...spatialBinding, sampling } };
        expect(decode(encode(sampled)).data?.data.events[0]).toMatchObject(sampled);
        const loop = { ...sampled, lifetime: 'desired-loop', instanceId: 'hum' };
        expect(sceneStepDataSchema.safeParse(loop).success).toBe(sampling === 'track');
      }
    }
  });
  it('validates owner-qualified audio filters and canonical transition parameters', () => {
    const step = defaultSceneStep('audio-filter');
    const filter = { ...step, params: { cutoffHz: 800 }, fadeMs: 120 };
    expect(sceneStepDataSchema.parse(filter)).toMatchObject({
      params: { cutoffHz: 800, order: 2, wet: 1 },
      fadeMs: 120,
    });
    for (const change of [
      { filterKind: 'all' },
      { target: { kind: 'bus', purpose: 'ui-sound' } },
      { params: { cutoffHz: 19 } },
      { params: { cutoffHz: 800, order: 3 } },
      { fadeMs: 30_001 },
      { action: 'remove' },
    ]) {
      expect(sceneStepDataSchema.safeParse({ ...filter, ...change }).success).toBe(false);
    }
    expect(
      sceneStepDataSchema.parse({ ...filter, action: 'remove', filterKind: 'all', params: null }),
    ).toMatchObject({ action: 'remove', filterKind: 'all', params: null });
    expect(
      compileAudioFilterTarget({ kind: 'instance', instanceId: 'background-music' }),
    ).toMatchObject({ instanceOwner: 'session' });
    expect(compileAudioFilterTarget({ kind: 'instance', instanceId: 'radio' })).toMatchObject({
      instanceOwner: 'declaring',
    });
  });
  it('rejects unresolved named Room audio filter targets', () => {
    const project = createAuthoringProject();
    const data = defaultSceneData('Filter');
    const step = sceneStepDataSchema.parse({
      ...defaultSceneStep('audio-filter'),
      target: {
        kind: 'instance',
        instanceId: 'radio',
        instanceOwner: 'room',
        instanceRoom: { $ref: { collection: 'rooms', id: 'missing-room' } },
      },
    });
    data.events.push(step);
    project.scenes.filter = { id: 'filter', label: 'Filter', data };
    expect(validateSceneData(project, 'filter', project.scenes.filter)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: expect.stringContaining('/target/instanceRoom'),
        }),
      ]),
    );
  });
  it('admits a rollback barrier on runtime steps but not comments', () => {
    for (const type of ['show-text', 'wait', 'gameplay-effect-batch'] as const) {
      const step = defaultSceneStep(type);
      expect(sceneStepDataSchema.safeParse({ ...step, blockRollback: true }).success).toBe(true);
      expect(sceneStepDataSchema.safeParse({ ...step, blockRollback: 'true' }).success).toBe(false);
    }
    expect(
      sceneStepDataSchema.safeParse({ ...defaultSceneStep('comment'), blockRollback: true })
        .success,
    ).toBe(false);
  });

  it('creates a strict scene with editor state excluded', () => {
    const data = defaultSceneData('Opening');
    expect(data).toEqual(
      expect.objectContaining({
        kind: 'scene',
        displayName: 'Opening',
        inputs: [],
        outcomes: [],
        terminal: { kind: 'complete-game' },
        events: [
          expect.objectContaining({ id: 'start', type: 'comment', label: 'Start', text: '' }),
        ],
      }),
    );
    expect(data).not.toHaveProperty('preview');
    expect(data).not.toHaveProperty('settings');
  });

  it('rejects inactive payloads and unknown nested fields', () => {
    expect(
      sceneStepDataSchema.safeParse({
        ...defaultSceneStep('wait'),
        background: { color: '#fff' },
      }).success,
    ).toBe(false);
    expect(
      sceneDataSchema.safeParse({
        ...defaultSceneData(),
        defaultBackground: { asset: null, material: null, color: null, fit: 'cover' },
      }).success,
    ).toBe(false);
  });

  it('admits seen identity overrides only on text and choice options', () => {
    const text = defaultSceneStep('show-text');
    const choice = defaultSceneStep('choice');
    expect(
      sceneStepDataSchema.safeParse({ ...text, seenTracking: 'never', seenKey: 'intro' }).success,
    ).toBe(true);
    expect(sceneStepDataSchema.safeParse({ ...text, seenKey: '' }).success).toBe(false);
    expect(sceneStepDataSchema.safeParse({ ...text, seenTracking: 'always' }).success).toBe(false);
    expect(
      sceneStepDataSchema.safeParse({
        ...choice,
        options: choice.options.map((option) => ({
          ...option,
          seenTracking: 'normal',
          seenKey: 'intro-choice',
        })),
      }).success,
    ).toBe(true);
    expect(sceneStepDataSchema.safeParse({ ...choice, seenKey: 'whole-choice' }).success).toBe(
      false,
    );
  });

  it('rejects the superseded Scene-specific gameplay operation shape', () => {
    const batch = defaultSceneStep('gameplay-effect-batch');
    expect(
      sceneStepDataSchema.safeParse({
        ...batch,
        operations: [
          {
            kind: 'set-character-state',
            character: { $ref: { collection: 'characters', id: 'hero' } },
            enabled: true,
            visible: true,
          },
        ],
      }).success,
    ).toBe(false);
  });

  it('rejects non-immediate shared commands from Scene gameplay mutation batches', () => {
    const project = createAuthoringProject();
    const batch = defaultSceneStep('gameplay-effect-batch');
    batch.operations = [
      {
        id: 'inventory',
        kind: 'present-inventory',
        inventory: { kind: 'player-inventory' },
      },
      { id: 'navigate', kind: 'navigate-exit', exitId: 'north' },
      { id: 'change', kind: 'change-room', room: { kind: 'current-room' } },
    ];
    const data = defaultSceneData('Opening');
    data.events = [batch];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };

    expect(validateSceneData(project, 'opening', project.scenes.opening)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/opening/data/events/0/operations/0/kind' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/0/operations/1/kind' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/0/operations/2/kind' }),
      ]),
    );
  });

  it('creates valid defaults for every standalone step variant', () => {
    expect(sceneStepDataSchema.safeParse(defaultSceneStep('run-lua')).success).toBe(true);
    expect(defaultSceneStep('run-lua')).toMatchObject({ source: '-- Lua' });
  });

  it('accepts only strict TransitionGroup children and rejects the stale standalone transition', () => {
    const group = defaultSceneStep('transition-group');
    expect(sceneStepDataSchema.safeParse(group).success).toBe(true);
    expect(sceneStepDataSchema.safeParse({ ...group, type: 'transition' }).success).toBe(false);
    expect(sceneStepDataSchema.safeParse({ ...group, children: [] }).success).toBe(false);
    expect(
      sceneStepDataSchema.safeParse({
        ...group,
        children: [{ id: 'side-effect', type: 'run-lua', source: 'mutate()' }],
      }).success,
    ).toBe(false);
  });

  it('validates TransitionGroup timing, child IDs, and participating Layout planes', () => {
    const project = createAuthoringProject();
    project.layouts.ui = { id: 'ui', label: 'UI', data: defaultLayoutData('UI', 'document') };
    const group = defaultSceneStep('transition-group');
    group.transitionKind = 'cut';
    group.durationMs = 100;
    group.waitForCompletion = true;
    group.color = '#000000';
    group.children = [
      { id: 'same', type: 'clear-background' },
      {
        id: 'same',
        type: 'set-layout',
        action: 'show',
        slot: 'overlay',
        layout: { $ref: { collection: 'layouts', id: 'ui' } },
      },
    ];
    const data = defaultSceneData('Opening');
    data.events = [group];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    expect(validateSceneData(project, 'opening', project.scenes.opening)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/opening/data/events/0/durationMs' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/0/waitForCompletion' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/0/color' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/0/children/1/id' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/0/children/1/layout' }),
      ]),
    );
  });

  it('validates standalone finite presentation timing and visual-kind combinations', () => {
    const project = createAuthoringProject();
    const background = defaultSceneStep('set-background');
    background.id = 'background';
    background.transition = 'cut';
    background.durationMs = 50;
    background.waitForCompletion = true;
    const actor = defaultSceneStep('actor-cue');
    actor.id = 'actor';
    actor.action = 'expression';
    actor.transition = 'slide';
    actor.durationMs = 0;
    const layout = defaultSceneStep('set-layout');
    layout.id = 'layout';
    layout.action = 'hide';
    layout.transition = 'fade';
    layout.durationMs = 0;
    const data = defaultSceneData('Opening');
    data.events = [background, actor, layout];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    expect(validateSceneData(project, 'opening', project.scenes.opening)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/opening/data/events/0/durationMs' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/0/waitForCompletion' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/1/durationMs' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/1/transition' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/2/durationMs' }),
      ]),
    );
  });

  it('validates set-layout camera feed bindings and overlay restrictions', () => {
    const project = createAuthoringProject();
    project.layouts.viewer = {
      id: 'viewer',
      label: 'Viewer',
      data: {
        ...defaultLayoutData('Viewer', 'document'),
        target: 'default-ui',
        contract: {
          inputs: {},
          signals: {},
          feeds: { closeup: {} },
        },
      },
    };
    project.stages.evidence = {
      id: 'evidence',
      label: 'Evidence',
      data: {
        kind: 'stage',
        space: 'world-3d',
        continuity: 'continuous',
        nodes: [],
        outputs: [
          {
            camera: { compositionInstances: [], terminal: ['cam'] },
            target: { kind: 'surface', surface: 'closeup', scale: 1 },
          },
        ],
      },
    };
    const valid = {
      ...defaultSceneStep('set-layout'),
      id: 'valid-feed',
      action: 'show' as const,
      slot: 'custom' as const,
      layout: { $ref: { collection: 'layouts' as const, id: 'viewer' } },
      feeds: [
        {
          port: 'closeup',
          mount: {
            owner: 'continuous' as const,
            stage: { $ref: { collection: 'stages' as const, id: 'evidence' } },
          },
          surface: 'closeup',
        },
      ],
    };
    const invalid = {
      ...defaultSceneStep('set-layout'),
      id: 'bad-feed',
      action: 'show' as const,
      slot: 'overlay' as const,
      layout: { $ref: { collection: 'layouts' as const, id: 'viewer' } },
      feeds: [
        {
          port: 'closeup',
          mount: {
            owner: 'continuous' as const,
            stage: { $ref: { collection: 'stages' as const, id: 'evidence' } },
          },
          surface: 'missing-surface',
        },
        {
          port: 'closeup',
          mount: { owner: 'active-room' as const, slotId: 'main' },
          surface: 'feed',
        },
        {
          port: 'undeclared',
          mount: { owner: 'runtime-session' as const, slotId: 'main' },
          surface: 'feed',
        },
      ],
    };
    const data = defaultSceneData('Opening');
    data.events = [valid, invalid];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    const diagnostics = validateSceneData(project, 'opening', project.scenes.opening);
    expect(diagnostics.filter((entry) => entry.path.includes('/events/0/'))).toEqual([]);
    expect(diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/opening/data/events/1/slot' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/1/feeds/0/surface' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/1/feeds/1/port' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/1/feeds/2/port' }),
      ]),
    );
  });

  it('validates references, branch targets, and terminal targets', () => {
    const project = createAuthoringProject();
    const data = defaultSceneData('Opening');
    data.events = [
      {
        ...defaultSceneStep('call-dialogue'),
        id: 'dialogue',
        dialogue: sceneDialogueRef('missing'),
      },
      {
        ...defaultSceneStep('conditional-branch'),
        id: 'branch',
        fallbackStepId: 'missing',
        branches: [{ id: 'arm', condition: { kind: 'always' }, targetStepId: 'missing' }],
      },
    ];
    data.terminal = {
      kind: 'continue-scene',
      scene: { $ref: { collection: 'scenes', id: 'missing-scene' } },
      inputs: [],
    };
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    expect(validateSceneData(project, 'opening', project.scenes.opening)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/opening/data/events/0/dialogue' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/1/branches/0/targetStepId' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/1/fallbackStepId' }),
        expect.objectContaining({ path: '/scenes/opening/data/terminal/scene' }),
      ]),
    );
  });

  it('validates Scene Interaction bindings against declared Interactable Instances', () => {
    const project = createAuthoringProject();
    project.verbs.use = { id: 'use', label: 'Use', data: defaultVerbData('Use') };
    project.interactableInstances['key-instance'] = defaultInteractableInstanceData(
      'key-instance',
      'key-definition',
    );
    const interaction = defaultSceneStep('call-interaction');
    interaction.verb = { $ref: { collection: 'verbs', id: 'use' } };
    interaction.bindings = [
      {
        slotId: 'target',
        subject: {
          kind: 'interactable',
          interactable: { $ref: { registry: 'interactableInstances', id: 'key-instance' } },
        },
      },
    ];
    const data = defaultSceneData('Opening');
    data.events = [interaction];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };

    expect(validateSceneData(project, 'opening', project.scenes.opening)).toEqual([]);

    delete project.interactableInstances['key-instance'];
    expect(validateSceneData(project, 'opening', project.scenes.opening)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/scenes/opening/data/events/0/bindings/0/subject/interactable',
          message: "Missing Interactable Instance 'key-instance'.",
        }),
      ]),
    );
  });

  it('rejects a required input on a direct Scene entrypoint without a default', () => {
    const project = createAuthoringProject();
    const data = defaultSceneData('Opening');
    data.inputs = [{ id: 'name', label: 'Name', type: 'string', nullable: false }];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    project.entrypoint = { kind: 'scene', id: 'opening' };

    expect(validateSceneData(project, 'opening', project.scenes.opening!)).toEqual(
      expect.arrayContaining([expect.objectContaining({ path: '/scenes/opening/data/inputs/0' })]),
    );
  });

  it('rejects detached targets that await foreground-only work through nested Scenes', () => {
    const project = createAuthoringProject();
    const unsafe = defaultSceneData('Unsafe');
    unsafe.events = [
      {
        ...defaultSceneStep('set-background'),
        id: 'await-background',
        transition: 'fade',
        durationMs: 100,
        waitForCompletion: true,
      },
    ];
    unsafe.terminal = { kind: 'return', outcome: null };
    project.scenes.unsafe = { id: 'unsafe', label: 'Unsafe', data: unsafe };

    const wrapper = defaultSceneData('Wrapper');
    wrapper.events = [
      {
        ...defaultSceneStep('call-scene'),
        id: 'nested',
        scene: { $ref: { collection: 'scenes', id: 'unsafe' } },
        inputs: [],
      },
    ];
    wrapper.terminal = { kind: 'return', outcome: null };
    project.scenes.wrapper = { id: 'wrapper', label: 'Wrapper', data: wrapper };

    const opening = defaultSceneData('Opening');
    opening.events = [
      {
        ...defaultSceneStep('start-detached-scene'),
        id: 'detached',
        scene: { $ref: { collection: 'scenes', id: 'wrapper' } },
        inputs: [],
      },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: opening };

    expect(validateSceneData(project, 'opening', project.scenes.opening)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/opening/data/events/0/scene' }),
      ]),
    );
  });

  it('requires completion dependencies to name earlier enabled runtime Events', () => {
    const project = createAuthoringProject();
    const data = defaultSceneData('Opening');
    data.events = [
      { ...defaultSceneStep('comment'), id: 'note' },
      { ...defaultSceneStep('wait'), id: 'disabled', enabled: false },
      {
        ...defaultSceneStep('wait'),
        id: 'dependent',
        completionDependencies: ['note', 'disabled', 'later'],
      },
      { ...defaultSceneStep('wait'), id: 'later' },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };

    const diagnostics = validateSceneData(project, 'opening', project.scenes.opening);
    expect(diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/scenes/opening/data/events/2/completionDependencies/0',
        }),
        expect.objectContaining({
          path: '/scenes/opening/data/events/2/completionDependencies/1',
        }),
        expect.objectContaining({
          path: '/scenes/opening/data/events/2/completionDependencies/2',
        }),
      ]),
    );
  });

  it('validates all scene references, nested IDs, and variable value types', () => {
    const project = createAuthoringProject();
    project.variables.flag = { id: 'flag', label: 'Flag', data: defaultVariableData('boolean') };
    const data = defaultSceneData();
    if (data.stage.kind !== 'blank') throw new Error('default Scene Stage must be blank');
    data.stage.background.asset = sceneAssetRef('missing-asset');
    data.stage.background.materialApplication = {
      material: { $ref: { collection: 'materials', id: 'missing-material' } },
      parameters: {},
      textures: {},
    };
    data.events = [
      {
        ...defaultSceneStep('set-variable'),
        id: 'set',
        variable: sceneVariableRef('flag'),
        value: 'wrong',
      },
      {
        ...defaultSceneStep('choice'),
        id: 'choice',
        options: [
          {
            id: 'same',
            label: { source: { kind: 'inline', text: 'One' }, markup: 'plain' },
            effects: [],
            targetStepId: 'set',
          },
          {
            id: 'same',
            label: { source: { kind: 'inline', text: 'Two' }, markup: 'plain' },
            effects: [
              {
                id: 'set-flag',
                kind: 'set-global-property',
                variable: sceneVariableRef('flag'),
                value: 1,
              },
            ],
            targetStepId: 'set',
          },
        ],
      },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    expect(validateSceneData(project, 'opening', project.scenes.opening)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/opening/data/stage/background/asset' }),
        expect.objectContaining({
          path: '/scenes/opening/data/stage/background/materialApplication/material',
        }),
        expect.objectContaining({ path: '/scenes/opening/data/events/0/value' }),
        expect.objectContaining({ path: '/scenes/opening/data/events/1/options/1/id' }),
        expect.objectContaining({
          path: '/scenes/opening/data/events/1/options/1/effects/0/value',
        }),
      ]),
    );
  });

  it('keeps yielding Scene Choice effects at top level and result-free', () => {
    const project = createAuthoringProject();
    const data = defaultSceneData();
    const choice = defaultSceneStep('choice');
    choice.id = 'choice';
    choice.options = [
      {
        id: 'option',
        label: { source: { kind: 'inline', text: 'Continue' }, markup: 'plain' },
        effects: [
          {
            id: 'create-room',
            kind: 'create-room',
            source: {
              kind: 'archetype',
              archetype: { $ref: { collection: 'archetypes', id: 'missing-room-archetype' } },
            },
            result: 'created-room',
          },
          { id: 'top-level-lua', kind: 'run-lua', source: 'return true' },
        ],
        targetStepId: 'choice',
      },
    ];
    data.events = [choice];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };

    const diagnostics = validateSceneData(project, 'opening', project.scenes.opening);
    expect(diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/scenes/opening/data/events/0/options/0/effects/0/result',
        }),
      ]),
    );
    expect(
      diagnostics.some(
        (diagnostic) =>
          diagnostic.path === '/scenes/opening/data/events/0/options/0/effects/1/kind',
      ),
    ).toBe(false);
  });

  it('builds preview data from editor-owned selection', () => {
    const project = createAuthoringProject();
    const data = defaultSceneData('Opening');
    data.events.push({
      ...defaultSceneStep('show-text'),
      id: 'line',
      text: { source: { kind: 'inline', text: 'Hello' }, markup: 'active-text' },
    });
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    expect(buildScenePreviewDocumentData(project, 'opening', 'line')).toMatchObject({
      schema: 'noveltea.scene-preview',
      selectedStepId: 'line',
      selectedStep: { type: 'show-text' },
    });
  });

  it('defaults play-video to invocation ownership and blocking wait and enforces Video Asset kind', () => {
    const project = createAuthoringProject();
    project.assets['intro-video'] = {
      id: 'intro-video',
      label: 'Intro Video',
      data: assetDataFromImportMetadata({
        kind: 'video',
        projectRelativePath: 'assets/video/intro.mp4',
        extension: '.mp4',
        byteSize: 100,
        contentHash: 'video-hash',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'intro.mp4',
        originalPath: '/tmp/intro.mp4',
        imageMetadata: null,
      }),
    };
    project.assets['bg-image'] = {
      id: 'bg-image',
      label: 'Background Image',
      data: assetDataFromImportMetadata({
        kind: 'image',
        projectRelativePath: 'assets/images/bg.png',
        extension: '.png',
        byteSize: 100,
        contentHash: 'image-hash',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'bg.png',
        originalPath: '/tmp/bg.png',
        imageMetadata: { width: 1280, height: 720, hasAlpha: false, orientation: 1 },
      }),
    };

    const step = defaultSceneStep('play-video');
    expect(step.owner).toBe('invocation');
    expect(step.audioSource).toBe('embedded');
    expect(step.audioAsset).toBeNull();
    expect(step.volume).toBe(1);
    expect(step.muted).toBe(false);
    expect(step.backgroundAudioMix).toBe('pause');
    expect(step.waitForCompletion).toBe(true);
    expect(step.fit).toBe('fit');
    expect(step.targetRect).toBeNull();
    expect(step.background).toBe('#000000');
    expect(step.skipPolicy).toBe('always');
    expect(step.allowPlayerControls).toBe(true);
    expect(step.order).toBe(0);
    expect(sceneStepDataSchema.safeParse(step).success).toBe(true);
    expect(
      sceneStepDataSchema.safeParse({
        ...step,
        fit: 'fill',
        targetRect: { x: 0.1, y: 0.1, width: 0.8, height: 0.8 },
        background: null,
        skipPolicy: 'after-viewed',
        allowPlayerControls: false,
        order: -2,
      }).success,
    ).toBe(true);
    for (const order of [1.5, 2 ** 31])
      expect(sceneStepDataSchema.safeParse({ ...step, order }).success).toBe(false);
    expect(
      sceneStepDataSchema.safeParse({
        ...step,
        targetRect: { x: 0.6, y: 0.0, width: 0.5, height: 1.0 },
      }).success,
    ).toBe(false);
    expect(sceneStepDataSchema.safeParse({ ...step, background: 'red' }).success).toBe(false);

    project.assets['dub-en'] = {
      id: 'dub-en',
      label: 'English Dub',
      data: assetDataFromImportMetadata({
        kind: 'audio',
        projectRelativePath: 'assets/audio/dub-en.flac',
        extension: '.flac',
        byteSize: 100,
        contentHash: 'audio-hash',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'dub-en.flac',
        originalPath: '/tmp/dub-en.flac',
        imageMetadata: null,
      }),
    };

    const validScene = defaultSceneData('Opening');
    validScene.events = [{ ...step, id: 'play-intro', video: sceneAssetRef('intro-video') }];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: validScene };
    expect(validateSceneData(project, 'opening', project.scenes.opening)).toEqual([]);

    const externalDubScene = defaultSceneData('ExternalDub');
    externalDubScene.events = [
      {
        ...step,
        id: 'play-dub',
        video: sceneAssetRef('intro-video'),
        audioSource: 'external',
        audioAsset: sceneAssetRef('dub-en'),
        volume: 0.75,
        muted: false,
        backgroundAudioMix: 'duck',
      },
    ];
    project.scenes.externalDub = {
      id: 'externalDub',
      label: 'External Dub',
      data: externalDubScene,
    };
    expect(validateSceneData(project, 'externalDub', project.scenes.externalDub)).toEqual([]);

    const missingAudioScene = defaultSceneData('MissingAudio');
    missingAudioScene.events = [
      {
        ...step,
        id: 'play-missing-audio',
        video: sceneAssetRef('intro-video'),
        audioSource: 'external',
        audioAsset: null,
      },
    ];
    project.scenes.missingAudio = {
      id: 'missingAudio',
      label: 'Missing Audio',
      data: missingAudioScene,
    };
    expect(validateSceneData(project, 'missingAudio', project.scenes.missingAudio)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/missingAudio/data/events/0/audioAsset' }),
      ]),
    );

    const embeddedWithAudioScene = defaultSceneData('EmbeddedWithAudio');
    embeddedWithAudioScene.events = [
      {
        ...step,
        id: 'play-embedded-extra',
        video: sceneAssetRef('intro-video'),
        audioSource: 'embedded',
        audioAsset: sceneAssetRef('dub-en'),
      },
    ];
    project.scenes.embeddedExtra = {
      id: 'embeddedExtra',
      label: 'Embedded Extra',
      data: embeddedWithAudioScene,
    };
    expect(validateSceneData(project, 'embeddedExtra', project.scenes.embeddedExtra)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/embeddedExtra/data/events/0/audioAsset' }),
      ]),
    );

    expect(sceneStepDataSchema.safeParse({ ...step, volume: 1.5 }).success).toBe(false);
    expect(sceneStepDataSchema.safeParse({ ...step, volume: -0.1 }).success).toBe(false);

    const wrongKindScene = defaultSceneData('WrongKind');
    wrongKindScene.events = [{ ...step, id: 'play-wrong', video: sceneAssetRef('bg-image') }];
    project.scenes.wrong = { id: 'wrong', label: 'Wrong', data: wrongKindScene };
    expect(validateSceneData(project, 'wrong', project.scenes.wrong)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/wrong/data/events/0/video' }),
      ]),
    );

    // Blocking play-video is foreground-only and rejected as a detached Scene target.
    const caller = defaultSceneData('Caller');
    caller.events = [
      {
        ...defaultSceneStep('start-detached-scene'),
        id: 'detached',
        scene: { $ref: { collection: 'scenes', id: 'opening' } },
        inputs: [],
      },
    ];
    project.scenes.caller = { id: 'caller', label: 'Caller', data: caller };
    expect(validateSceneData(project, 'caller', project.scenes.caller)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/caller/data/events/0/scene' }),
      ]),
    );
  });

  it('validates Stage playback waits, marker seeking, cancel-waits, and invalid wait combinations', () => {
    const project = createAuthoringProject();
    project.assets['intro-video'] = {
      id: 'intro-video',
      label: 'Intro Video',
      data: {
        ...assetDataFromImportMetadata({
          kind: 'video',
          projectRelativePath: 'assets/video/intro.webm',
          extension: '.webm',
          byteSize: 100,
          contentHash: 'video-hash',
          importedAt: '2026-01-01T00:00:00.000Z',
          originalName: 'intro.webm',
          originalPath: '/tmp/intro.webm',
          imageMetadata: null,
        }),
        videoMarkers: [{ id: 'cue-1', timeMs: 1200 }],
      },
    };
    const stageStep = defaultSceneStep('stage-playback');
    expect(stageStep.type).toBe('stage-playback');
    if (stageStep.type !== 'stage-playback') return;

    // Valid seek-marker, cancel-waits, and waits on play/set-loop/set-range
    expect(
      sceneStepDataSchema.safeParse({
        ...stageStep,
        command: { action: 'seek-marker', marker: 'cue-1' },
      }).success,
    ).toBe(true);
    expect(
      sceneStepDataSchema.safeParse({
        ...stageStep,
        command: { action: 'cancel-waits' },
      }).success,
    ).toBe(true);
    expect(
      sceneStepDataSchema.safeParse({
        ...stageStep,
        command: { action: 'play' },
        wait: { kind: 'marker', marker: 'cue-1', skippable: true },
      }).success,
    ).toBe(true);

    // Invalid combinations flagged by validateSceneData
    const invalidScene = defaultSceneData('InvalidWaits');
    const playVideo = defaultSceneStep('play-video');
    if (playVideo.type !== 'play-video') return;
    invalidScene.events = [
      {
        ...stageStep,
        id: 'stop-wait',
        command: { action: 'stop' },
        wait: { kind: 'completion', skippable: true },
      },
      {
        ...stageStep,
        id: 'loop-completion',
        command: { action: 'set-loop', loop: true },
        wait: { kind: 'completion', skippable: true },
      },
      {
        ...stageStep,
        id: 'nonloop-loop',
        command: { action: 'set-loop', loop: false },
        wait: { kind: 'loop', skippable: true },
      },
      {
        ...stageStep,
        id: 'range-oob',
        command: { action: 'set-range', startMs: 1000, endMs: 2000 },
        wait: { kind: 'position', timeMs: 1500, skippable: true },
      },
      {
        ...playVideo,
        id: 'cinematic-1',
        video: sceneAssetRef('intro-video'),
        waitForCompletion: false,
      },
      {
        id: 'wait-cinematic-loop',
        label: 'Wait Cinematic Loop',
        type: 'wait',
        enabled: true,
        timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
        completionDependencies: [],
        waitKind: 'playback',
        target: { kind: 'video-event', eventId: 'cinematic-1' },
        wait: { kind: 'loop', skippable: true },
        skippable: true,
      },
      {
        id: 'wait-cinematic-missing-marker',
        label: 'Wait Missing Marker',
        type: 'wait',
        enabled: true,
        timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
        completionDependencies: [],
        waitKind: 'playback',
        target: { kind: 'video-event', eventId: 'cinematic-1' },
        wait: { kind: 'marker', marker: 'does-not-exist', skippable: true },
        skippable: true,
      },
      {
        id: 'wait-cinematic-valid-marker',
        label: 'Wait Valid Marker',
        type: 'wait',
        enabled: true,
        timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
        completionDependencies: [],
        waitKind: 'playback',
        target: { kind: 'video-event', eventId: 'cinematic-1' },
        wait: { kind: 'marker', marker: 'cue-1', skippable: true },
        skippable: true,
      },
    ];
    project.scenes.invalidWaits = {
      id: 'invalidWaits',
      label: 'Invalid Waits',
      data: invalidScene,
    };
    const diagnostics = validateSceneData(project, 'invalidWaits', project.scenes.invalidWaits);
    expect(diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/invalidWaits/data/events/0/wait' }),
        expect.objectContaining({ path: '/scenes/invalidWaits/data/events/1/wait' }),
        expect.objectContaining({ path: '/scenes/invalidWaits/data/events/2/wait' }),
        expect.objectContaining({ path: '/scenes/invalidWaits/data/events/3/wait/timeMs' }),
        expect.objectContaining({ path: '/scenes/invalidWaits/data/events/5/wait' }),
        expect.objectContaining({ path: '/scenes/invalidWaits/data/events/6/wait/marker' }),
      ]),
    );
    expect(diagnostics.some((d) => d.path.startsWith('/scenes/invalidWaits/data/events/7'))).toBe(
      false,
    );
  });

  it('validates video-playback controls, earlier Play Video targeting, markers, and loop waits (#890)', () => {
    const project = createAuthoringProject();
    project.assets['intro-video'] = {
      id: 'intro-video',
      label: 'Intro Video',
      data: {
        ...assetDataFromImportMetadata({
          kind: 'video',
          projectRelativePath: 'assets/video/intro.webm',
          extension: '.webm',
          byteSize: 100,
          contentHash: 'video-hash',
          importedAt: '2026-01-01T00:00:00.000Z',
          originalName: 'intro.webm',
          originalPath: '/tmp/intro.webm',
          imageMetadata: null,
        }),
        videoMarkers: [{ id: 'cue-1', timeMs: 1200 }],
      },
    };
    const playVideo = defaultSceneStep('play-video');
    const videoControl = defaultSceneStep('video-playback');
    expect(playVideo.type).toBe('play-video');
    expect(videoControl.type).toBe('video-playback');
    if (playVideo.type !== 'play-video' || videoControl.type !== 'video-playback') return;

    expect(
      sceneStepDataSchema.safeParse({
        ...videoControl,
        eventId: 'cinematic-1',
        command: { action: 'set-volume', volume: 0.4 },
      }).success,
    ).toBe(true);
    expect(
      sceneStepDataSchema.safeParse({
        ...videoControl,
        eventId: 'cinematic-1',
        command: { action: 'set-muted', muted: true },
      }).success,
    ).toBe(true);
    expect(
      sceneStepDataSchema.safeParse({
        ...videoControl,
        eventId: 'cinematic-1',
        command: { action: 'set-volume', volume: 1.5 },
      }).success,
    ).toBe(false);

    const scene = defaultSceneData('CinematicControls');
    scene.events = [
      {
        ...videoControl,
        id: 'too-early',
        eventId: 'cinematic-1',
        command: { action: 'pause' },
      },
      {
        ...playVideo,
        id: 'cinematic-1',
        video: sceneAssetRef('intro-video'),
        waitForCompletion: false,
      },
      {
        ...videoControl,
        id: 'enable-loop',
        eventId: 'cinematic-1',
        command: { action: 'set-loop', loop: true },
      },
      {
        id: 'wait-loop-valid',
        label: 'Wait Loop Valid',
        type: 'wait',
        enabled: true,
        timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
        completionDependencies: [],
        waitKind: 'playback',
        target: { kind: 'video-event', eventId: 'cinematic-1' },
        wait: { kind: 'loop', skippable: true },
        skippable: true,
      },
      {
        ...videoControl,
        id: 'bad-marker',
        eventId: 'cinematic-1',
        command: { action: 'seek-marker', marker: 'missing' },
      },
      {
        ...videoControl,
        id: 'bad-wait-combo',
        eventId: 'cinematic-1',
        command: { action: 'stop' },
        wait: { kind: 'completion', skippable: true },
      },
      {
        ...videoControl,
        id: 'valid-marker-seek',
        eventId: 'cinematic-1',
        command: { action: 'seek-marker', marker: 'cue-1' },
        wait: { kind: 'marker', marker: 'cue-1', skippable: true },
      },
    ];
    project.scenes.cinematicControls = {
      id: 'cinematicControls',
      label: 'Cinematic Controls',
      data: scene,
    };
    const diagnostics = validateSceneData(
      project,
      'cinematicControls',
      project.scenes.cinematicControls,
    );
    expect(diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/scenes/cinematicControls/data/events/0/eventId' }),
        expect.objectContaining({ path: '/scenes/cinematicControls/data/events/4/command/marker' }),
        expect.objectContaining({ path: '/scenes/cinematicControls/data/events/5/wait' }),
      ]),
    );
    expect(
      diagnostics.some((entry) => entry.path.startsWith('/scenes/cinematicControls/data/events/3')),
    ).toBe(false);
    expect(
      diagnostics.some((entry) => entry.path.startsWith('/scenes/cinematicControls/data/events/6')),
    ).toBe(false);
  });
});
