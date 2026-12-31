import { describe, expect, it } from 'vite-plus/test';
import { assetDataFromImportMetadata } from '../../shared/project-schema/authoring-assets';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import {
  defaultDialogueBlock,
  defaultDialogueData,
  defaultDialogueSegment,
  dialogueCharacterRef,
  dialogueDataSchema,
  dialogueLineCueSchema,
  validateDialogueData,
  type DialogueData,
  type DialogueLineCue,
  type DialogueSegmentData,
} from '../../shared/project-schema/authoring-dialogues';
import { inlineTextContent } from '../../shared/project-schema/authoring-flow';
import { defaultLayoutData, layoutDataSchema } from '../../shared/project-schema/authoring-layouts';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultSceneData } from '../../shared/project-schema/authoring-scenes';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';
import {
  projectActiveText,
  validateCuePlacements,
} from '../../shared/project-schema/displayed-text';
import {
  buildDialoguePreviewDocumentData,
  dialoguePreviewRevision,
} from '../../shared/project-schema/dialogue-project';

type DialogueLineSegment = Extract<DialogueSegmentData, { type: 'line' }>;

const interruptDialogue = () =>
  dialogueDataSchema.parse({
    ...defaultDialogueData('Cross-examination'),
    manualAdvance: true,
    interrupts: [
      {
        id: 'present',
        label: inlineTextContent('Present Evidence'),
        hideFromBuiltIn: true,
        payload: [{ id: 'item', type: 'interactable-instance' }],
        sources: [
          {
            kind: 'layout-signal',
            layout: { $ref: { collection: 'layouts', id: 'record' } },
            signalId: 'evidence_chosen',
          },
        ],
        routes: [
          {
            id: 'present-any',
            canReturn: true,
            effects: [
              {
                id: 'reveal',
                kind: 'set-visible',
                subject: { kind: 'interrupt-payload', fieldId: 'item' },
                visible: true,
              },
            ],
            target: { kind: 'block', blockId: 'objection' },
          },
        ],
      },
    ],
    blocks: [
      {
        ...defaultDialogueBlock('sequence', 'start'),
        statementNavigation: { wrap: true },
        interrupts: [{ interruptId: 'present', disabled: true }],
        segments: [
          {
            ...defaultDialogueSegment('line', 'line-1'),
            text: inlineTextContent('Statement'),
            interrupts: [
              {
                interruptId: 'present',
                routes: [
                  { id: 'press', effects: [], target: { kind: 'block', blockId: 'objection' } },
                ],
              },
            ],
          },
        ],
      },
      {
        ...defaultDialogueBlock('sequence', 'objection'),
        segments: [
          { ...defaultDialogueSegment('line', 'line-2'), text: inlineTextContent('Objection') },
          defaultDialogueSegment('return-from-interrupt', 'back'),
        ],
      },
    ],
  });

const interruptProject = () => {
  const project = createAuthoringProject();
  project.layouts.record = {
    id: 'record',
    label: 'Record',
    data: layoutDataSchema.parse({
      ...defaultLayoutData('Record'),
      contract: {
        inputs: {},
        signals: { evidence_chosen: { fields: { item: { type: 'string', nullable: false } } } },
      },
    }),
  } as never;
  return project;
};

describe('authoring dialogues schema', () => {
  it('round-trips Line Interrupts through sparse YAML without default noise', () => {
    const data = interruptDialogue();
    const yaml = encodeSparseRecordYaml('dialogues', {
      id: 'trial',
      label: 'Trial',
      data,
    } as never);
    expect(yaml).toContain('statementNavigation');
    expect(yaml).toContain('canReturn: true');
    expect(yaml).not.toMatch(/dismissSource|interruptContinuations|disabled: false/);
    expect(decodeSparseRecordYaml('dialogues', yaml)).toMatchObject({ data });
    const plain = encodeSparseRecordYaml('dialogues', {
      id: 'plain',
      label: 'Plain',
      data: defaultDialogueData('Plain'),
    } as never);
    expect(plain).not.toMatch(/interrupt|manualAdvance|statementNavigation/i);
  });

  it('validates Line Interrupt references, payload scope and Statement Navigation', () => {
    const messages = (edit: (data: DialogueData) => void) => {
      const data = interruptDialogue();
      edit(data);
      return validateDialogueData(interruptProject(), 'trial', {
        id: 'trial',
        label: 'Trial',
        data,
      } as never).map((item) => `${item.severity}: ${item.message}`);
    };
    const start = (data: DialogueData) =>
      data.blocks[0] as Extract<DialogueData['blocks'][number], { type: 'sequence' }>;
    expect(messages(() => {})).toEqual([]);
    const cases: [string, (data: DialogueData) => void][] = [
      ['error: Missing Line Interrupt target block', (data) => data.blocks.splice(1, 1)],
      [
        "error: Line Interrupt 'gone' is not declared",
        (data) => (start(data).interrupts![0]!.interruptId = 'gone'),
      ],
      [
        'error: Duplicate Line Interrupt route ID',
        (data) => {
          data.interrupts![0]!.routes[0]!.id = 'press';
        },
      ],
      ['is not in scope here', (data) => (data.interrupts![0]!.payload = [])],
      [
        'is not an Interactable Instance',
        (data) => {
          data.interrupts![0]!.payload[0]!.type = 'string';
        },
      ],
      [
        'does not supply required payload field',
        (data) => {
          data.interrupts![0]!.payload[0]!.type = 'integer';
        },
      ],
      [
        'A disabled Line Interrupt cannot declare routes',
        (data) => {
          start(data).interrupts![0]!.routes = [
            { id: 'extra', effects: [], target: { kind: 'block', blockId: 'objection' } },
          ];
        },
      ],
      [
        'may contain only Lines and comments',
        (data) => {
          start(data).segments.push(defaultDialogueSegment('handoff', 'leave'));
        },
      ],
      [
        'warning: Statement Navigation cannot return to a show-once Line',
        (data) => {
          (start(data).segments[0] as { showOnce: boolean }).showOnce = true;
        },
      ],
    ];
    for (const [expected, edit] of cases)
      expect(messages(edit)).toEqual(expect.arrayContaining([expect.stringContaining(expected)]));
  });

  it('applies typed audio filter cue defaults', () => {
    const cue = dialogueLineCueSchema.parse({
      id: 'muffle',
      kind: 'audio-filter',
      position: { start: 2, order: 0 },
      action: 'upsert',
      filterKind: 'reverb',
      target: { kind: 'instance', instanceId: 'radio', instanceOwner: 'session' },
      params: { roomSize: 0.6, damping: 0.2 },
    });
    expect(cue).toMatchObject({
      params: { roomSize: 0.6, damping: 0.2, wet: 0.35, width: 1 },
      fadeMs: 0,
    });
    expect(dialogueLineCueSchema.safeParse({ ...cue, owner: 'session' }).success).toBe(false);
  });
  it('rejects unresolved named Room audio filter cue targets', () => {
    const project = createAuthoringProject();
    const data = defaultDialogueData('Filter');
    const block = data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected a Line.');
    block.segments[0].text = inlineTextContent('Hello');
    block.segments[0].cues = [
      dialogueLineCueSchema.parse({
        id: 'filter',
        kind: 'audio-filter',
        position: { start: 1, order: 0 },
        action: 'remove',
        filterKind: 'all',
        target: {
          kind: 'instance',
          instanceId: 'radio',
          instanceOwner: 'room',
          instanceRoom: { $ref: { collection: 'rooms', id: 'missing-room' } },
        },
      }),
    ];
    project.dialogues.filter = { id: 'filter', label: 'Filter', data };
    expect(validateDialogueData(project, 'filter', project.dialogues.filter)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: expect.stringContaining('/target/instanceRoom'),
        }),
      ]),
    );
  });
  it('admits an optional boolean rollback barrier on lines only', () => {
    const data = defaultDialogueData('Intro');
    const block = data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected a Line.');
    block.segments[0].blockRollback = true;
    expect(dialogueDataSchema.safeParse(data).success).toBe(true);
    block.segments[0].blockRollback = 'true' as never;
    expect(dialogueDataSchema.safeParse(data).success).toBe(false);
  });

  it('validates merged Dialogue Window metadata and clear-window segments', () => {
    const project = createAuthoringProject();
    project.settings.dialogueLineMetaShape = {
      type: 'object',
      nullable: false,
      fields: {
        tone: { required: true, shape: { type: 'string', nullable: false } },
        count: { required: true, shape: { type: 'integer', nullable: false } },
      },
    };
    const data = defaultDialogueData('Intro');
    data.presentationMode = 'nvl';
    data.windowPolicy = 'append';
    data.meta = { tone: 'dialogue' };
    const block = data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected default Sequence and Line.');
    block.meta = { count: 1 };
    block.segments[0].meta = { tone: 'line' };
    block.segments[0].text = inlineTextContent('Hello');
    block.segments.push(defaultDialogueSegment('clear-window', 'clear'));
    project.dialogues.intro = { id: 'intro', label: 'Intro', data };
    expect(dialogueDataSchema.safeParse(data).success).toBe(true);
    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual([]);
    block.segments[0].meta = { tone: 7 };
    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/dialogues/intro/data/blocks/0/segments/0/meta',
          severity: 'error',
        }),
      ]),
    );
  });

  it('validates structured placements and rejects retired cue shapes', () => {
    const project = createAuthoringProject();
    const messages = (text: DialogueLineSegment['text'], cues: unknown[]) => {
      const data = defaultDialogueData('Intro');
      const block = data.blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default line.');
      block.segments[0].text = text;
      block.segments[0].cues = cues as DialogueLineCue[];
      expect(dialogueDataSchema.safeParse(data).success).toBe(true);
      return validateDialogueData(project, 'intro', { id: 'intro', label: 'Intro', data })
        .filter((item) => /\/(?:position|text)$/.test(item.path))
        .map((item) => item.message);
    };
    const expression = (id: string, position: object) => ({
      id,
      kind: 'speaker-expression',
      position,
      expressionId: 'angry',
    });
    const text = inlineTextContent('[b]Hi[/b] {name}', 'active-text');
    expect(
      messages(text, [
        expression('point', { start: 0, order: 0 }),
        expression('span', { start: 0, end: 4, order: 1 }),
      ]),
    ).toEqual([]);
    expect(messages(text, [expression('late', { start: 5, order: 0 })])).toEqual([
      expect.stringContaining('exceeds the displayed text length 4'),
    ]);
    const lua: DialogueLineSegment['text'] = {
      markup: 'plain',
      source: {
        kind: 'lua-expression',
        source: 'return "Hi"',
        additionalDependencies: { targets: [] },
      },
    } as never;
    expect(messages(lua, [expression('start', { start: 0, order: 0 })])).toEqual([]);
    expect(messages(lua, [expression('span', { start: 0, end: 1, order: 0 })])).toHaveLength(1);

    const cue = expression('pose', { start: 0, order: 0 });
    expect(dialogueLineCueSchema.safeParse(cue).success).toBe(true);
    for (const retired of [
      { ...cue, position: { offset: 0, order: 0 } },
      { ...cue, position: { start: 0, offset: 0, order: 0 } },
      { id: 'tag', kind: 'active-text', position: { start: 0, order: 0 }, token: '[b]' },
      { id: 'bad', kind: 'invalid-markup', position: cue.position, token: '[x', message: 'x' },
    ])
      expect(dialogueLineCueSchema.safeParse(retired).success).toBe(false);
    expect(
      messages(
        { source: { kind: 'inline', text: 'Hi [nt-cue id=pose]' }, markup: 'active-text' },
        [],
      ),
    ).toEqual([expect.stringContaining('Malformed ActiveText')]);
  });

  it('keeps Stage cues as sparse point cues', () => {
    const slot = { slotId: 'world' };
    const camera = { compositionInstances: [], terminal: ['rig', 'camera'] };
    const point = (start: number, order: number) => ({ position: { start, order } });
    const change = { owner: 'invocation', target: { slotId: 'world', address: camera } };
    const cues = [
      {
        id: 'cut',
        kind: 'set-stage-camera',
        ...point(1, 0),
        owner: 'invocation',
        target: slot,
        selectionOwner: 'invocation',
        camera,
      },
      {
        id: 'move',
        kind: 'set-stage-transform',
        ...point(1, 1),
        ...change,
        set: { lookAt: { worldPoint: [0, 1, 0] }, lens: { fovDeg: 35 } },
        durationMs: 400,
        await: true,
        skippable: true,
      },
      { id: 'lens', kind: 'set-camera-lens', ...point(3, 0), ...change, set: { fovDeg: 50 } },
    ].map((cue) => dialogueLineCueSchema.parse(cue));
    const data = defaultDialogueData('Intro');
    const block = data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected default line.');
    block.segments[0].text = inlineTextContent('Hello');
    block.segments[0].cues = cues;
    const yaml = encodeSparseRecordYaml('dialogues', {
      id: 'intro',
      label: 'Intro',
      data,
    } as never);
    expect(yaml).toMatch(/position:\s+start: 1\s+order: 1/);
    expect(yaml).not.toContain('order: 0');
    expect(decodeSparseRecordYaml('dialogues', yaml)).toMatchObject({ data });
    expect(validateCuePlacements(cues, 5, true)).toEqual([]);
    for (const cue of cues)
      expect(
        validateCuePlacements([{ ...cue, position: { ...cue.position, end: 4 } }], 5, true),
      ).toMatchObject([{ code: 'span-unsupported' }]);
  });

  it('keeps cue placements sparse in YAML', () => {
    const data = defaultDialogueData('Intro');
    const block = data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected default line.');
    block.segments[0].text = inlineTextContent('Hello');
    const cue = { kind: 'speaker-expression' as const, expressionId: 'angry', weight: 1 };
    block.segments[0].cues = [
      { ...cue, id: 'default', position: { start: 0, order: 0 } },
      { ...cue, id: 'ordered', position: { start: 0, order: 1 } },
      { ...cue, id: 'span', position: { start: 2, end: 5, order: 0 } },
    ];
    const yaml = encodeSparseRecordYaml('dialogues', {
      id: 'intro',
      label: 'Intro',
      data,
    } as never);
    expect(yaml.match(/position:/g)).toHaveLength(2);
    expect(yaml).toMatch(/position:\s+order: 1/);
    expect(yaml).toMatch(/position:\s+start: 2\s+end: 5/);
    expect(decodeSparseRecordYaml('dialogues', yaml)).toMatchObject({ data });
  });

  it('admits fades only on Expression spans', () => {
    const project = createAuthoringProject();
    const diagnostics = (end: number | undefined, fadeInMs: number) => {
      const data = defaultDialogueData('Intro');
      const block = data.blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default line.');
      block.segments[0].text = { source: { kind: 'inline', text: 'Hello' }, markup: 'plain' };
      block.segments[0].cues = [
        {
          id: 'face',
          kind: 'speaker-expression',
          position: { start: 1, order: 0, ...(end === undefined ? {} : { end }) },
          expressionId: 'neutral',
          fadeInMs,
        },
      ];
      project.dialogues.intro = {
        id: 'intro',
        label: 'Intro',
        data: dialogueDataSchema.parse(data),
      };
      return validateDialogueData(project, 'intro', project.dialogues.intro)
        .map((item) => item.message)
        .filter((message) => /fade|span/i.test(message));
    };
    expect(diagnostics(3, 120)).toEqual([]);
    expect(diagnostics(undefined, 0)).toEqual([]);
    expect(diagnostics(undefined, 120)).toEqual(['Only an Expression span can fade.']);
    // Deleting the marked words leaves a repairable empty span.
    expect(diagnostics(1, 0)).toEqual(['Cue span end must be greater than its start.']);
    expect(() => diagnostics(3, 10_001)).toThrow();
  });

  it('keeps Expression weights sparse in YAML and bounded in the schema', () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    const build = (weight: number | undefined) => {
      const data = defaultDialogueData('Intro');
      const selection = {
        character: dialogueCharacterRef('iris'),
        profileId: 'stage',
        poseId: 'default',
        expressionId: 'neutral',
        appearanceId: null,
        ...(weight === undefined ? {} : { weight }),
      };
      data.stageSlots = [
        {
          id: 'left',
          label: 'Left',
          speakerSync: true,
          initial: {
            ...selection,
            position: 'left',
            offset: { x: 0, y: 0 },
            scale: 1,
            visible: true,
          },
        },
      ];
      data.mediaSlots = [
        {
          id: 'portrait',
          label: 'Portrait',
          visible: true,
          initial: { kind: 'character', ...selection },
        },
      ];
      const block = data.blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default line.');
      const position = { start: 0, order: 0 };
      block.segments[0].cues = [
        {
          id: 'speaker',
          kind: 'speaker-expression',
          position,
          expressionId: 'neutral',
          ...(weight === undefined ? {} : { weight }),
        },
        {
          id: 'media',
          kind: 'media',
          position: { start: 0, order: 1 },
          mutation: {
            slotId: 'portrait',
            action: 'update',
            content: { kind: 'character', ...selection },
          },
        },
      ];
      return { id: 'intro', label: 'Intro', data };
    };
    const omitted = encodeSparseRecordYaml('dialogues', build(undefined));
    expect(omitted).not.toContain('weight');
    expect(encodeSparseRecordYaml('dialogues', build(1))).toBe(omitted);
    const weighted = encodeSparseRecordYaml('dialogues', build(0.25));
    expect(weighted.match(/weight: 0\.25/g)).toHaveLength(4);
    expect(
      dialogueDataSchema.parse((decodeSparseRecordYaml('dialogues', weighted) as never)['data']),
    ).toEqual(build(0.25).data);

    // A weight alone is an update of its own, so it is never treated as a default.
    const update = build(undefined);
    const block = update.data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected default line.');
    block.segments[0].cues = [
      {
        id: 'stage',
        kind: 'stage',
        position: { start: 0, order: 0 },
        mutation: { slotId: 'left', action: 'update', weight: 1 },
      },
    ];
    expect(encodeSparseRecordYaml('dialogues', update)).toContain('weight: 1');

    for (const invalid of [-0.1, 1.1, Number.NaN, Number.POSITIVE_INFINITY])
      expect(dialogueDataSchema.safeParse(build(invalid).data).success).toBe(false);
  });

  it('projects [say] pronunciation markup and escaped brackets consistently with ActiveText', () => {
    const escaped = projectActiveText('[[label|id]] [obj=key]Key[/obj]');
    expect(escaped).toMatchObject({
      text: '[label|id] Key',
      tags: ['[obj=key]', '[/obj]'],
      diagnostics: [],
    });
    const spoken = projectActiveText(
      'Hello [say="Doctor"][b]Dr.[/b][/say] [say="a[b]c \\"q\\" \\\\s"]X[/say] [[say="lit"]]y[[/say]]',
    );
    expect(spoken.diagnostics).toEqual([]);
    expect(spoken.text).toBe('Hello Dr. X [say="lit"]y[/say]');

    for (const invalid of [
      '[say=""]Dr.[/say]',
      '[say=Doctor]Dr.[/say]',
      '[say="Doctor]Dr.[/say]',
      '[say="Doctor" extra]Dr.[/say]',
      '[say="a\\nb"]x[/say]',
      '[say]x[/say]',
      '[say="Doctor"]Dr.',
      'Dr.[/say]',
      '[say="a"]x [say="b"]y[/say][/say]',
      '[say="a"][b]x[/say][/b]',
      '[say="a"]x[pause 200ms]y[/say]',
      '[say="a"]x[wait]y[/say]',
      '[say="a"]x[fast]y[/say]',
      '[say="a"]x[nw][/say]',
      '[say="a"]x[page]y[/say]',
      '[say="a"]x[icon=coin]y[/say]',
    ]) {
      expect(projectActiveText(invalid).diagnostics.length, invalid).toBeGreaterThan(0);
    }
  });

  it('validates Voice SFX and camera cues through preview dependencies', () => {
    const project = createAuthoringProject();
    project.assets.voice = {
      id: 'voice',
      label: 'Voice',
      data: assetDataFromImportMetadata({
        kind: 'audio',
        projectRelativePath: 'assets/audio/voice.ogg',
        extension: '.ogg',
        byteSize: 10,
        contentHash: 'voice-hash-a',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'voice.ogg',
        originalPath: '/tmp/voice.ogg',
        imageMetadata: null,
      }),
    };
    const data = defaultDialogueData('Intro');
    const block = data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected default line.');
    block.segments[0].text = inlineTextContent('ABCDE');
    const cues: DialogueLineCue[] = [
      {
        id: 'voice',
        kind: 'voice',
        position: { start: 1, order: 0 },
        asset: { $ref: { collection: 'assets', id: 'voice' } },
        pausePolicy: 'gameplay',
        gain: 0.8,
        pan: -0.2,
        waitForCompletion: true,
        speechSync: false,
        startMs: 125,
        skipBehavior: 'stop',
      },
      {
        id: 'sfx',
        kind: 'sound-effect',
        position: { start: 2, order: 0 },
        asset: { $ref: { collection: 'assets', id: 'voice' } },
        pausePolicy: 'owner',
        gain: 0.5,
        pan: 0.25,
        waitForCompletion: false,
        causality: 'disposable',
        synchronized: false,
        skipBehavior: 'suppress',
      },
      {
        id: 'camera',
        kind: 'camera',
        position: { start: 3, order: 0 },
        emphasis: {
          kind: 'shake',
          amplitude: { x: 4, y: 2 },
          frequencyHz: 12,
          durationMs: 150,
          skippable: true,
          waitForCompletion: false,
        },
      },
    ];
    block.segments[0].cues = cues;
    project.dialogues.intro = { id: 'intro', label: 'Intro', data };

    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual([]);
    expect(buildDialoguePreviewDocumentData(project, 'intro')).toMatchObject({
      selectedSegment: { cues },
    });

    const before = dialoguePreviewRevision(project, 'intro');
    project.assets.voice = {
      ...project.assets.voice,
      data: assetDataFromImportMetadata({
        kind: 'audio',
        projectRelativePath: 'assets/audio/voice.ogg',
        extension: '.ogg',
        byteSize: 11,
        contentHash: 'voice-hash-b',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'voice.ogg',
        originalPath: '/tmp/voice.ogg',
        imageMetadata: null,
      }),
    };
    expect(dialoguePreviewRevision(project, 'intro')).not.toBe(before);

    const sfx = cues.find(
      (cue): cue is Extract<DialogueLineCue, { kind: 'sound-effect' }> =>
        cue.kind === 'sound-effect',
    );
    if (!sfx) throw new Error('Expected SFX cue.');
    block.segments[0].cues = [{ ...sfx, waitForCompletion: true }];
    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/dialogues/intro/data/blocks/0/segments/0/cues/0/causality',
          severity: 'error',
        }),
      ]),
    );
  });

  it('provides strict dialogue defaults without editor state', () => {
    expect(defaultDialogueData('Intro')).toEqual({
      kind: 'dialogue',
      displayName: 'Intro',
      presentationMode: 'adv',
      windowPolicy: 'replace',
      includeChoicesInWindow: false,
      maxWindowEntries: 100,
      manualAdvance: false,
      defaultSpeaker: null,
      stageSlots: [],
      mediaSlots: [],
      settings: { showDisabledChoices: true, logMode: 'everything' },
      entryBlockId: 'start',
      blocks: [
        {
          id: 'start',
          type: 'sequence',
          label: 'Sequence',
          defaultSpeaker: null,
          segments: [
            {
              id: 'line-1',
              type: 'line',
              blockRollback: false,
              clearWindow: false,
              seenTracking: 'normal',
              speaker: null,
              text: inlineTextContent(),
              cues: [],
              effects: [],
              showOnce: false,
              logged: true,
              autosaveSafePoint: false,
            },
          ],
        },
      ],
      edges: [],
      completion: { kind: 'end' },
    });
    expect(dialogueDataSchema.parse(defaultDialogueData('Intro'))).toEqual(
      defaultDialogueData('Intro'),
    );
  });

  it('rejects legacy shapes and mismatched nested payloads', () => {
    const legacy = {
      ...defaultDialogueData('Intro'),
      settings: {
        showDisabledChoices: true,
        allowDisabledChoiceSelection: false,
        logMode: 'everything',
      },
      preview: { selectedBlockId: 'start' },
    };
    expect(dialogueDataSchema.safeParse(legacy).success).toBe(false);

    const mismatched = defaultDialogueData('Intro') as unknown as Record<string, unknown>;
    mismatched.blocks = [{ id: 'start', type: 'choice', label: 'Choice', segments: [] }];
    expect(dialogueDataSchema.safeParse(mismatched).success).toBe(false);
  });

  it('enforces block and edge semantics plus redirect cycle rejection', () => {
    const project = createAuthoringProject();
    const data = defaultDialogueData('Intro');
    data.blocks = [
      defaultDialogueBlock('sequence', 'start', 'Start'),
      defaultDialogueBlock('choice', 'decision', 'Decision'),
      {
        ...defaultDialogueBlock('redirect', 'redirect-a', 'Redirect A'),
        targetBlockId: 'redirect-b',
      },
      {
        ...defaultDialogueBlock('redirect', 'redirect-b', 'Redirect B'),
        targetBlockId: 'redirect-a',
      },
    ];
    data.edges = [
      {
        id: 'wrong-choice',
        kind: 'choice',
        fromBlockId: 'start',
        toBlockId: 'decision',
        label: inlineTextContent('Choose'),
        effects: [],
        logged: true,
        autosaveSafePoint: false,
      },
      { id: 'wrong-next', kind: 'next', fromBlockId: 'decision', toBlockId: 'start' },
    ];
    project.dialogues.intro = { id: 'intro', label: 'Intro', data };

    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/dialogues/intro/data/blocks/0', severity: 'error' }),
        expect.objectContaining({ path: '/dialogues/intro/data/blocks/1', severity: 'error' }),
        expect.objectContaining({
          path: '/dialogues/intro/data/blocks',
          message: expect.stringContaining('Redirect-only cycle'),
          severity: 'error',
        }),
      ]),
    );
  });

  it('validates speakers, stable nested IDs, choice policy, and completion targets', () => {
    const project = createAuthoringProject();
    const data = defaultDialogueData('Intro');
    const line = defaultDialogueSegment('line', 'line-1');
    data.defaultSpeaker = dialogueCharacterRef('missing-character');
    data.blocks = [
      { ...defaultDialogueBlock('sequence', 'start', 'Start'), segments: [line, { ...line }] },
      defaultDialogueBlock('choice', 'decision', 'Decision'),
    ];
    data.edges = [
      { id: 'next', kind: 'next', fromBlockId: 'start', toBlockId: 'decision' },
      {
        id: 'choice',
        kind: 'choice',
        fromBlockId: 'decision',
        toBlockId: 'missing',
        label: inlineTextContent(''),
        effects: [],
        logged: true,
        autosaveSafePoint: true,
      },
    ];
    data.completion = { kind: 'room', id: 'missing-room' };
    project.dialogues.intro = { id: 'intro', label: 'Intro', data };

    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/dialogues/intro/data/defaultSpeaker',
          severity: 'error',
        }),
        expect.objectContaining({
          path: '/dialogues/intro/data/blocks/0/segments/1/id',
          severity: 'error',
        }),
        expect.objectContaining({
          path: '/dialogues/intro/data/edges/1/toBlockId',
          severity: 'error',
        }),
        expect.objectContaining({ path: '/dialogues/intro/data/edges/1/label', severity: 'error' }),
        expect.objectContaining({ path: '/dialogues/intro/data/completion/id', severity: 'error' }),
      ]),
    );
  });

  it('round-trips sparse Dialogue Spatial Bindings and reports missing targets', () => {
    const project = createAuthoringProject();
    const data = defaultDialogueData('Intro');
    const block = data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected default line.');
    const asset = { $ref: { collection: 'assets' as const, id: 'voice' } };
    const shared = {
      position: { start: 0, order: 0 },
      asset,
      pausePolicy: 'gameplay' as const,
      gain: 1,
      pan: 0,
    };
    const cues: DialogueLineCue[] = [
      {
        ...shared,
        id: 'voice',
        kind: 'voice',
        waitForCompletion: true,
        skipBehavior: 'stop',
        spatialBinding: {
          kind: 'character-presentation',
          actor: { kind: 'dialogue-slot', slotId: 'nobody' },
        },
      },
      {
        ...shared,
        id: 'sfx',
        kind: 'sound-effect',
        waitForCompletion: false,
        causality: 'disposable',
        synchronized: false,
        skipBehavior: 'suppress',
        spatialBinding: {
          kind: 'stage-node',
          slotId: 'default',
          address: { compositionInstances: [], terminal: ['radio'] },
          sampling: 'track',
        },
      },
    ];
    block.segments[0].cues = cues;
    const record = { id: 'intro', label: 'Intro', data };
    const source = encodeSparseRecordYaml('dialogues', record);
    expect(source).not.toContain('owner:');
    const decoded = dialogueDataSchema.parse(
      (decodeSparseRecordYaml('dialogues', source) as typeof record).data,
    );
    expect(decoded.blocks[0]).toMatchObject({ segments: [{ cues }] });

    project.dialogues.intro = record;
    expect(
      validateDialogueData(project, 'intro', record)
        .map((issue) => issue.path)
        .filter((path) => path.includes('spatialBinding')),
    ).toEqual(['/dialogues/intro/data/blocks/0/segments/0/cues/0/spatialBinding/actor/slotId']);
  });

  it('validates retained Stage and Media Slots plus sparse line cues', () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    const data = defaultDialogueData('Intro');
    data.defaultSpeaker = dialogueCharacterRef('iris');
    data.stageSlots = [
      {
        id: 'left-speaker',
        label: 'Left speaker',
        speakerSync: true,
        initial: {
          character: dialogueCharacterRef('iris'),
          profileId: 'stage',
          poseId: 'default',
          expressionId: 'neutral',
          appearanceId: null,
          position: 'left',
          offset: { x: 12, y: -4 },
          scale: 1,
          visible: true,
        },
      },
    ];
    data.mediaSlots = [
      {
        id: 'portrait',
        label: 'Portrait',
        visible: true,
        initial: {
          kind: 'character',
          character: dialogueCharacterRef('iris'),
          profileId: 'stage',
          poseId: 'default',
          expressionId: 'neutral',
          appearanceId: null,
        },
      },
    ];
    const start = data.blocks[0]!;
    if (start.type !== 'sequence' || start.segments[0]?.type !== 'line')
      throw new Error('Expected default line.');
    start.segments[0].text = inlineTextContent('Welcome.');
    start.segments[0].cues = [
      {
        id: 'speaker-expression',
        kind: 'speaker-expression',
        position: { start: 0, order: 0 },
        expressionId: 'neutral',
      },
      {
        id: 'stage-update',
        kind: 'stage',
        position: { start: 0, order: 1 },
        mutation: { slotId: 'left-speaker', action: 'update', position: 'center', scale: 1.1 },
      },
      {
        id: 'stage-show',
        kind: 'stage',
        position: { start: 0, order: 2 },
        mutation: { slotId: 'left-speaker', action: 'show' },
      },
      {
        id: 'media-hide',
        kind: 'media',
        position: { start: 0, order: 3 },
        mutation: { slotId: 'portrait', action: 'hide' },
      },
    ];
    project.dialogues.intro = { id: 'intro', label: 'Intro', data };

    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual([]);
    expect(buildDialoguePreviewDocumentData(project, 'intro')).toMatchObject({
      stageSlots: [expect.objectContaining({ id: 'left-speaker', speakerSync: true })],
      mediaSlots: [expect.objectContaining({ id: 'portrait', visible: true })],
      selectedSegment: expect.objectContaining({
        cues: expect.arrayContaining([
          expect.objectContaining({ kind: 'stage', id: 'stage-update' }),
          expect.objectContaining({ kind: 'media', id: 'media-hide' }),
        ]),
      }),
    });

    start.segments[0].cues = [
      {
        id: 'bad-stage',
        kind: 'stage',
        position: { start: 0, order: 0 },
        mutation: { slotId: 'missing-slot', action: 'hide' },
      },
    ];
    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/dialogues/intro/data/blocks/0/segments/0/cues/0/mutation/slotId',
          severity: 'error',
        }),
      ]),
    );
  });

  it('builds preview documents from editor-owned selection', () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    const data = defaultDialogueData('Intro');
    data.defaultSpeaker = dialogueCharacterRef('iris');
    const start = data.blocks[0]!;
    if (start.type !== 'sequence' || start.segments[0]?.type !== 'line')
      throw new Error('Expected default line.');
    start.segments[0].text = inlineTextContent('Welcome.');
    data.blocks.push(defaultDialogueBlock('choice', 'decision', 'Decision'));
    data.edges = [
      { id: 'next', kind: 'next', fromBlockId: 'start', toBlockId: 'decision' },
      {
        id: 'choice',
        kind: 'choice',
        fromBlockId: 'decision',
        toBlockId: 'start',
        label: inlineTextContent('Again'),
        effects: [],
        logged: true,
        autosaveSafePoint: false,
      },
    ];
    project.dialogues.intro = { id: 'intro', label: 'Intro', data };

    expect(dialoguePreviewRevision(project, 'intro')).toContain('iris');
    expect(
      buildDialoguePreviewDocumentData(project, 'intro', {
        selectedBlockId: 'decision',
        background: 'checker',
      }),
    ).toMatchObject({
      schema: 'noveltea.dialogue-preview',
      dialogueId: 'intro',
      selectedBlockId: 'decision',
      choices: [expect.objectContaining({ targetLabel: 'Sequence' })],
      preview: { background: 'checker' },
    });
  });

  it('validates and previews Dialogue child Scene and Handoff segments', () => {
    const project = createAuthoringProject();
    const scene = defaultSceneData('Child');
    scene.inputs = [
      { id: 'flag', label: 'Flag', type: 'boolean', nullable: false },
      { id: 'note', label: 'Note', type: 'string', nullable: true },
    ];
    project.scenes.child = { id: 'child', label: 'Child', data: scene };
    const data = defaultDialogueData('Intro');
    const block = data.blocks[0]!;
    if (block.type !== 'sequence') throw new Error('Expected default Sequence block.');
    block.segments = [
      {
        ...defaultDialogueSegment('call-scene', 'child-call'),
        scene: { $ref: { collection: 'scenes', id: 'child' } },
        inputs: [{ inputId: 'flag', value: true }],
        uiPolicy: 'preserve',
      },
      { ...defaultDialogueSegment('handoff', 'handoff'), payload: 'token' },
    ];
    project.dialogues.intro = { id: 'intro', label: 'Intro', data };

    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual([]);
    expect(
      buildDialoguePreviewDocumentData(project, 'intro', {
        selectedBlockId: block.id,
        selectedSegmentId: 'child-call',
      }),
    ).toMatchObject({
      selectedSegment: {
        id: 'child-call',
        type: 'call-scene',
        scene: { $ref: { collection: 'scenes', id: 'child' } },
        inputs: [{ inputId: 'flag', value: true }],
        uiPolicy: 'preserve',
      },
    });

    if (block.segments[0]?.type !== 'call-scene') throw new Error('Expected child Scene segment.');
    block.segments[0] = {
      ...block.segments[0],
      inputs: [
        { inputId: 'flag', value: 'wrong' },
        { inputId: 'missing', value: true },
      ],
    };
    expect(validateDialogueData(project, 'intro', project.dialogues.intro)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: expect.stringContaining('/inputs/0/value'),
          severity: 'error',
        }),
        expect.objectContaining({
          path: expect.stringContaining('/inputs/1/inputId'),
          severity: 'error',
        }),
      ]),
    );
  });
});
