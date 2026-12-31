import { z } from 'zod';
import { entityIdSchema, layoutContractIdSchema } from './authoring-common';
import { authoredRuntimeValueSchema } from './authoring-properties';
import { featureRefSchema, type FeatureRefData } from './authoring-features';
import { parseInteractableData } from './authoring-interactables';
import { layoutPersistableValueSchema } from './authoring-layouts';
import { parseRoomData } from './authoring-rooms';
import { parseDialogueData } from './authoring-dialogues';
import { parseSceneData } from './authoring-scenes';
import type { AuthoringProject, AuthoringRecordBase } from './authoring-project';
import { parseVerbData } from './authoring-verbs';
import { withSchemaDocumentation } from './schema-documentation';
import { compositionSchemas } from './authoring-composition-contract';
import { audioLoopRangeSchema } from './authoring-assets';
import { audioFilterBounds, audioFilterKindValues } from './authoring-audio';
import { nativeOperation } from './native-schema-operations';

export const testInputTypeValues = [
  'tick',
  'continue',
  'fast-forward',
  'dialogue-choice',
  'line-interrupt',
  'statement-navigation',
  'scene-choice',
  'stage-activity-outcome',
  'navigate',
  'select-subjects',
  'primary-activate',
  'open-verb-menu',
  'clear-subject-selection',
  'run-interaction',
  'save',
  'load',
  'rollback',
  'rollforward',
  'quick-save',
  'quick-load',
  'set-profile-state',
  'set-voice-locale',
  'set-text-locale',
  'ui-click',
] as const;
export type TestInputType = (typeof testInputTypeValues)[number];

export const testExpectationTypeValues = [
  'property',
  'current-room',
  'location',
  'quantity',
  'trait',
  'entity-state',
  'active-flow',
  'layout',
  'ui-element',
  'event',
  'diagnostic',
  'spatial-clickable',
  'expect-rollback-available',
  'expect-profile-unlocked',
  'expect-profile-property',
  'expect-seen',
  'expect-audio-filter',
  'expect-desired-audio',
] as const;
export const testExpectationOperatorValues = [
  'eq',
  'ne',
  'present',
  'absent',
  'gt',
  'gte',
  'lt',
  'lte',
] as const;
export type TestExpectationType = (typeof testExpectationTypeValues)[number];
export type TestExpectationOperator = (typeof testExpectationOperatorValues)[number];

export const testSeenTargetSchema = z.union([
  z
    .object({ kind: z.literal('dialogue-line'), recordId: entityIdSchema, itemId: entityIdSchema })
    .strict(),
  z
    .object({
      kind: z.literal('dialogue-line'),
      recordId: entityIdSchema,
      seenKey: z.string().min(1),
    })
    .strict(),
  z
    .object({
      kind: z.literal('dialogue-choice'),
      recordId: entityIdSchema,
      itemId: entityIdSchema,
    })
    .strict(),
  z
    .object({
      kind: z.literal('dialogue-choice'),
      recordId: entityIdSchema,
      seenKey: z.string().min(1),
    })
    .strict(),
  z
    .object({ kind: z.literal('scene-text'), recordId: entityIdSchema, itemId: entityIdSchema })
    .strict(),
  z
    .object({ kind: z.literal('scene-text'), recordId: entityIdSchema, seenKey: z.string().min(1) })
    .strict(),
  z
    .object({
      kind: z.literal('scene-choice'),
      recordId: entityIdSchema,
      stepId: entityIdSchema,
      optionId: entityIdSchema,
    })
    .strict(),
  z
    .object({
      kind: z.literal('scene-choice'),
      recordId: entityIdSchema,
      seenKey: z.string().min(1),
    })
    .strict(),
]);

const strictAudioTest = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();
const testAudioOwnerSchema = z.union([
  strictAudioTest({ kind: z.enum(['session', 'current-room']) }),
  strictAudioTest({ kind: z.literal('named-room'), room: entityIdSchema }),
  strictAudioTest({ kind: z.literal('scene'), scene: entityIdSchema }),
  strictAudioTest({ kind: z.literal('dialogue'), dialogue: entityIdSchema }),
]);
const testAudioFilterTargetSchema = z.union([
  strictAudioTest({
    kind: z.literal('bus'),
    purpose: z.enum(['music', 'ambience', 'voice', 'sound-effect']),
  }),
  strictAudioTest({
    kind: z.literal('instance'),
    instanceOwner: testAudioOwnerSchema,
    instanceId: entityIdSchema,
  }),
]);
const audioTestUnit = z.number().finite().min(0).max(1);
export const testAudioFilterSchema = z.union([
  strictAudioTest({
    target: testAudioFilterTargetSchema,
    filterKind: z.enum([...audioFilterKindValues, 'any']),
    absent: z.literal(true),
  }),
  strictAudioTest({
    target: testAudioFilterTargetSchema,
    filterKind: z.enum(['high-pass', 'low-pass']),
    absent: z.literal(false),
    cutoffHz: z
      .number()
      .finite()
      .min(audioFilterBounds.cutoffHz[0])
      .max(audioFilterBounds.cutoffHz[1]),
    order: z.union([z.literal(2), z.literal(4)]),
    wet: audioTestUnit,
    declaringOwner: testAudioOwnerSchema.optional(),
  }),
  strictAudioTest({
    target: testAudioFilterTargetSchema,
    filterKind: z.literal('reverb'),
    absent: z.literal(false),
    roomSize: audioTestUnit,
    damping: audioTestUnit,
    wet: audioTestUnit,
    width: audioTestUnit,
    declaringOwner: testAudioOwnerSchema.optional(),
  }),
]);
const testDesiredAudioIdentity = {
  instanceId: entityIdSchema,
  instanceOwner: testAudioOwnerSchema.optional(),
};
export const testDesiredAudioSchema = z.union([
  strictAudioTest({ ...testDesiredAudioIdentity, absent: z.literal(true) }),
  strictAudioTest({
    ...testDesiredAudioIdentity,
    absent: z.literal(false),
    asset: entityIdSchema,
    purpose: z.enum(['music', 'ambience']),
    loopRange: z
      .union([
        z.literal('full'),
        nativeOperation(
          'audio.loop-range',
          audioLoopRangeSchema.refine((range) => range.startMs < range.endMs),
        ),
      ])
      .optional(),
  }),
]);

export const testExpectationDataSchema = z
  .object({
    id: entityIdSchema,
    type: z.enum(testExpectationTypeValues),
    operator: z.enum(testExpectationOperatorValues),
    property: z
      .object({
        scope: z.enum(['global', 'room', 'character', 'interactable']).default('global'),
        ownerId: z.string().default(''),
        propertyId: entityIdSchema.default('property'),
        value: authoredRuntimeValueSchema.default(null),
      })
      .strict()
      .default({ scope: 'global', ownerId: '', propertyId: 'property', value: null }),
    currentRoom: z
      .object({ roomId: z.string().default('') })
      .strict()
      .default({ roomId: '' }),
    location: z
      .object({
        entityKind: z.enum(['character', 'interactable']).default('interactable'),
        entityId: z.string().default(''),
        locationKind: z.enum(['unplaced', 'room', 'inventory']).default('unplaced'),
        roomId: z.string().default(''),
        inventoryOwnerKind: z.enum(['project', 'character', 'interactable']).default('project'),
        inventoryOwnerId: z.string().default(''),
        inventoryId: z.string().default(''),
      })
      .strict()
      .default({
        entityKind: 'interactable',
        entityId: '',
        locationKind: 'unplaced',
        roomId: '',
        inventoryOwnerKind: 'project',
        inventoryOwnerId: '',
        inventoryId: '',
      }),
    quantity: z
      .object({ interactableId: z.string().default(''), value: z.number().finite().default(0) })
      .strict()
      .default({ interactableId: '', value: 0 }),
    trait: z
      .object({
        ownerKind: z.enum(['room', 'character', 'interactable']).default('interactable'),
        ownerId: z.string().default(''),
        traitId: entityIdSchema.default('trait'),
      })
      .strict()
      .default({ ownerKind: 'interactable', ownerId: '', traitId: 'trait' }),
    entityState: z
      .object({
        entityKind: z.enum(['character', 'interactable']).default('interactable'),
        entityId: z.string().default(''),
        field: z.enum(['enabled', 'visible']).default('enabled'),
        value: z.boolean().default(true),
      })
      .strict()
      .default({ entityKind: 'interactable', entityId: '', field: 'enabled', value: true }),
    activeFlow: z
      .object({
        kind: z.enum(['scene', 'dialogue']).default('scene'),
        flowId: z.string().default(''),
      })
      .strict()
      .default({ kind: 'scene', flowId: '' }),
    layout: z
      .object({
        layoutId: withSchemaDocumentation(z.string().default(''), {
          description:
            'Layout definition ID observed by this expectation. Mounted presence is definition-wide; state observation requires exactly one live state Slot for this Layout definition.',
        }),
        field: withSchemaDocumentation(z.enum(['mounted', 'state']).default('mounted'), {
          description:
            'Use mounted for definition-wide presence. Use state only when exactly one live state Slot exists for the Layout; authored semantic expectations do not select a Slot by owner/scope/occurrence.',
        }),
        value: withSchemaDocumentation(layoutPersistableValueSchema.default(null), {
          description:
            'Expected complete state value when field is state. If several owner/scope Slots for the same Layout are live, verify the exact occurrence through ui-click.mountInstanceId and observable UI/events, or use a focused native runtime test.',
        }),
      })
      .strict()
      .default({ layoutId: '', field: 'mounted', value: null }),
    uiElement: z
      .object({
        documentId: z.string().nullable().default('runtime_game'),
        mountInstanceId: entityIdSchema.nullable().default(null),
        selector: z.string().default('#target'),
        field: z.enum(['present', 'visible']).default('present'),
        value: z.boolean().default(true),
      })
      .strict()
      .default({
        documentId: 'runtime_game',
        mountInstanceId: null,
        selector: '#target',
        field: 'present',
        value: true,
      }),
    event: z
      .object({
        kind: z.enum(['notification', 'save-outcome']).default('notification'),
        value: z.string().default(''),
      })
      .strict()
      .default({ kind: 'notification', value: '' }),
    diagnostic: z
      .object({ code: z.string().default('') })
      .strict()
      .default({ code: '' }),
    spatialClickable: z
      .object({
        targetKind: z.enum(['interactable', 'room-feature', 'exit']).default('interactable'),
        targetId: z.string().default(''),
        roomId: z.string().default(''),
        allowInconclusive: z.boolean().default(false),
      })
      .strict()
      .default({ targetKind: 'interactable', targetId: '', roomId: '', allowInconclusive: false }),
    rollbackAvailable: z
      .object({
        canRollback: z.boolean(),
        canRollforward: z.boolean(),
        rollbackDepth: z.number().int().nonnegative().optional(),
        rollforwardDepth: z.number().int().nonnegative().optional(),
      })
      .strict()
      .default({ canRollback: false, canRollforward: false }),
    profileUnlocked: z
      .object({ id: entityIdSchema, unlocked: z.boolean().default(true) })
      .strict()
      .default({ id: 'unlock', unlocked: true }),
    profileProperty: z
      .object({ id: entityIdSchema, value: layoutPersistableValueSchema })
      .strict()
      .default({ id: 'property', value: null }),
    seenContent: z
      .object({ target: testSeenTargetSchema, seen: z.boolean().default(true) })
      .strict()
      .default({
        target: { kind: 'dialogue-line', recordId: 'dialogue', itemId: 'line' },
        seen: true,
      }),
    audioFilter: testAudioFilterSchema.default({
      target: { kind: 'bus', purpose: 'music' },
      filterKind: 'any',
      absent: true,
    }),
    desiredAudio: testDesiredAudioSchema.default({ instanceId: 'background-music', absent: true }),
  })
  .strict();

export type TestExpectationData = z.infer<typeof testExpectationDataSchema>;

export const testRefSchema = <Collection extends string>(collection: Collection) =>
  z
    .object({
      $ref: z.object({ collection: z.literal(collection), id: z.string().min(1) }).strict(),
    })
    .strict();

export const testCharacterRefSchema = testRefSchema('characters');
export const testInteractableRefSchema = z
  .object({
    $ref: z
      .object({ registry: z.literal('interactableInstances'), id: z.string().min(1) })
      .strict(),
  })
  .strict();
export const testVerbRefSchema = testRefSchema('verbs');
const testRecordRefSchema = z.union([testCharacterRefSchema, testVerbRefSchema]);

export const testInteractionSubjectSchema = z.discriminatedUnion('kind', [
  z.object({ kind: z.literal('character'), character: testCharacterRefSchema }).strict(),
  z.object({ kind: z.literal('interactable'), interactable: testInteractableRefSchema }).strict(),
  z.object({ kind: z.literal('feature'), feature: featureRefSchema }).strict(),
]);

const testSaveSlotIdPattern = /^(?:autosave|slot-(?:0|[1-9][0-9]*))$/u;
export function isCanonicalTestSaveSlotId(value: string): boolean {
  return testSaveSlotIdPattern.test(value);
}
const testSaveSlotIdSchema = withSchemaDocumentation(z.string(), {
  description:
    "Authored Test save-slot identity. Use 'autosave' for the reserved autosave slot or 'slot-N' for manual slot N; bare numbers and runtime transport names such as 'manual-N' are not authored forms.",
});

export const testStepDataSchema = z
  .object({
    id: entityIdSchema,
    input: withSchemaDocumentation(z.enum(testInputTypeValues).default('tick'), {
      description:
        'Use semantic inputs for behavior: select-subjects changes selection, primary-activate uses Primary activation (or active Builder capture), open-verb-menu requests discovery without auto-selection, and run-interaction submits complete named bindings without proving Offer discovery. ui-click exercises real RuntimeUI presentation with exactly one stable document address: documentId for fixed/system documents or mountInstanceId for a uniquely realized custom Mount, plus a stable semantic selector; see technical/LAYOUTS.md. Runtime error diagnostics make playback an error even when a diagnostic expectation matches.',
    }),
    label: z.string().min(1, 'Step label is required.'),
    enabled: z.boolean().default(true),
    verifyClickable: z.boolean().default(false),
    expectations: z.array(testExpectationDataSchema).default([]),
    tick: z
      .object({ deltaSeconds: z.number().finite().nonnegative().default(0) })
      .strict()
      .default({ deltaSeconds: 0 }),
    dialogueChoice: z
      .object({ edgeId: entityIdSchema.default('choice') })
      .strict()
      .default({ edgeId: 'choice' }),
    sceneChoice: z
      .object({ optionId: entityIdSchema.default('choice') })
      .strict()
      .default({ optionId: 'choice' }),
    lineInterrupt: z
      .object({
        interruptId: entityIdSchema,
        payload: z
          .record(layoutContractIdSchema, z.union([z.boolean(), z.number().finite(), z.string()]))
          .optional(),
      })
      .strict()
      .optional(),
    statementNavigation: z
      .object({ direction: z.enum(['previous', 'next']) })
      .strict()
      .optional(),
    stageActivityOutcome: z
      .object({
        outcome: z.string().min(1),
        payload: z.union([z.boolean(), z.number().finite(), z.string()]).optional(),
        expectInputs: compositionSchemas.values.optional(),
      })
      .strict()
      .optional(),
    navigate: z
      .object({ exitId: entityIdSchema.default('exit') })
      .strict()
      .default({ exitId: 'exit' }),
    selectSubjects: z
      .object({ subjects: z.array(testInteractionSubjectSchema).default([]) })
      .strict()
      .default({ subjects: [] }),
    subjectAction: z
      .object({ subject: testInteractionSubjectSchema.nullable().default(null) })
      .strict()
      .default({ subject: null }),
    runInteraction: z
      .object({
        verb: testVerbRefSchema.nullable().default(null),
        bindings: z
          .array(
            z.object({ slotId: entityIdSchema, subject: testInteractionSubjectSchema }).strict(),
          )
          .default([]),
      })
      .strict()
      .default({ verb: null, bindings: [] }),
    saveSlot: z
      .object({ slotId: testSaveSlotIdSchema.default('autosave') })
      .strict()
      .default({ slotId: 'autosave' }),
    rollback: z
      .object({
        steps: z.number().int().positive().default(1),
        clamp: z.boolean().default(false),
      })
      .strict()
      .optional(),
    rollforward: z
      .object({
        steps: z.number().int().positive().default(1),
        clamp: z.boolean().default(false),
      })
      .strict()
      .optional(),
    setProfileState: z
      .object({
        unlocks: z.array(entityIdSchema).optional(),
        properties: z.record(entityIdSchema, layoutPersistableValueSchema).optional(),
        seen: z.array(testSeenTargetSchema).optional(),
      })
      .strict()
      .optional(),
    setVoiceLocale: z
      .object({ locale: z.string().min(1).nullable() })
      .strict()
      .optional(),
    setTextLocale: z
      .object({ locale: z.string().min(1) })
      .strict()
      .optional(),
    uiClick: z
      .object({
        documentId: withSchemaDocumentation(z.string().nullable().default('runtime_game'), {
          description:
            'Stable RmlUi document identity for built-in/system documents. Set null when mountInstanceId addresses a custom Mount.',
        }),
        mountInstanceId: withSchemaDocumentation(entityIdSchema.nullable().default(null), {
          description:
            'Semantic custom-Mount instance ID. The UI runner resolves its unique current realization, so generated realization document IDs must not be authored. Set documentId to null when using this field.',
        }),
        selector: z.string().default('#target'),
      })
      .strict()
      .default({ documentId: 'runtime_game', mountInstanceId: null, selector: '#target' }),
  })
  .strict();

export const testDataSchema = z
  .object({
    kind: z.literal('test').default('test'),
    displayName: z.string().default(''),
    steps: z.array(testStepDataSchema).default([]),
    finalExpectations: z.array(testExpectationDataSchema).default([]),
    preview: z
      .object({
        selectedStepId: entityIdSchema.nullable().default(null),
        selectedObservationIndex: z.number().int().nonnegative().nullable().default(null),
        autoOpenReport: z.boolean().default(true),
      })
      .strict()
      .default({ selectedStepId: 'start', selectedObservationIndex: null, autoOpenReport: true }),
  })
  .strict();

export type TestCharacterRef = z.infer<typeof testCharacterRefSchema>;
export type TestInteractableRef = z.infer<typeof testInteractableRefSchema>;
export type TestVerbRef = z.infer<typeof testVerbRefSchema>;
type TestRecordRef = z.infer<typeof testRecordRefSchema>;
export type TestInteractionSubject = z.infer<typeof testInteractionSubjectSchema>;
export type TestStepData = z.infer<typeof testStepDataSchema>;
export type TestData = z.infer<typeof testDataSchema>;

export interface TestSchemaDiagnostic {
  severity: 'error' | 'warning' | 'info';
  path: string;
  message: string;
  category?: string;
}

function diagnostic(
  path: string,
  message: string,
  severity: 'error' | 'warning' | 'info' = 'error',
): TestSchemaDiagnostic {
  return { severity, path, message, category: 'Tests' };
}

function titleCase(value: string) {
  return value
    .split('-')
    .map((part) => part[0]?.toUpperCase() + part.slice(1))
    .join(' ');
}

export function parseTestData(value: unknown): TestData | null {
  const parsed = testDataSchema.safeParse(value);
  return parsed.success ? parsed.data : null;
}

export function testCharacterRef(id: string): TestCharacterRef {
  return { $ref: { collection: 'characters', id } };
}
export function testInteractableRef(id: string): TestInteractableRef {
  return { $ref: { registry: 'interactableInstances', id } };
}
export function testVerbRef(id: string): TestVerbRef {
  return { $ref: { collection: 'verbs', id } };
}
export function testCharacterSubject(id: string): TestInteractionSubject {
  return { kind: 'character', character: testCharacterRef(id) };
}
export function testInteractableSubject(id: string): TestInteractionSubject {
  return { kind: 'interactable', interactable: testInteractableRef(id) };
}
export function testFeatureSubject(feature: FeatureRefData): TestInteractionSubject {
  return { kind: 'feature', feature };
}

export function defaultTestExpectation(
  type: TestExpectationType = 'current-room',
  operator: TestExpectationOperator = type === 'trait' ||
  type === 'layout' ||
  type === 'ui-element' ||
  type === 'current-room' ||
  type === 'spatial-clickable'
    ? 'present'
    : 'eq',
): TestExpectationData {
  return testExpectationDataSchema.parse({ id: type, type, operator });
}

export function defaultTestStep(input: TestInputType = 'tick', label?: string): TestStepData {
  return testStepDataSchema.parse({
    id: input === 'tick' ? 'start' : input,
    input,
    label: label ?? titleCase(input),
    ...(input === 'stage-activity-outcome'
      ? { stageActivityOutcome: { outcome: 'complete' } }
      : {}),
    ...(input === 'line-interrupt' ? { lineInterrupt: { interruptId: 'interrupt' } } : {}),
    ...(input === 'statement-navigation' ? { statementNavigation: { direction: 'next' } } : {}),
    ...(input === 'set-voice-locale' ? { setVoiceLocale: { locale: null } } : {}),
    ...(input === 'set-text-locale' ? { setTextLocale: { locale: 'en' } } : {}),
  });
}

export function defaultTestData(label = 'Test'): TestData {
  return testDataSchema.parse({
    kind: 'test',
    displayName: label,
    steps: [defaultTestStep('tick', 'Start')],
    preview: { selectedStepId: 'start', selectedObservationIndex: null, autoOpenReport: true },
  });
}

export function isTestRecord(
  record: AuthoringRecordBase | undefined | null,
): record is AuthoringRecordBase & { data: TestData } {
  return !!record && parseTestData(record.data) !== null;
}

function validateUniqueIds(
  items: Array<{ id: string }>,
  path: string,
  label: string,
  diagnostics: TestSchemaDiagnostic[],
) {
  const seen = new Set<string>();
  items.forEach((item, index) => {
    if (seen.has(item.id))
      diagnostics.push(diagnostic(`${path}/${index}/id`, `Duplicate ${label} ID '${item.id}'.`));
    seen.add(item.id);
  });
}

function validateRef(
  project: AuthoringProject,
  ref: TestRecordRef | null,
  path: string,
  diagnostics: TestSchemaDiagnostic[],
) {
  if (!ref) return;
  const { collection, id } = ref.$ref;
  if (!project[collection][id])
    diagnostics.push(diagnostic(`${path}/$ref`, `Missing ${collection} record '${id}'.`));
}

function validateInteractionSubject(
  project: AuthoringProject,
  subject: TestInteractionSubject,
  path: string,
  diagnostics: TestSchemaDiagnostic[],
) {
  if (subject.kind === 'character') {
    validateRef(project, subject.character, `${path}/character`, diagnostics);
    return;
  }
  if (subject.kind === 'interactable') {
    const id = subject.interactable.$ref.id;
    if (!project.interactableInstances[id])
      diagnostics.push(
        diagnostic(`${path}/interactable/$ref`, `Missing Interactable Instance '${id}'.`),
      );
    return;
  }
  if (subject.feature.ownerKind === 'room') {
    const roomId = subject.feature.room.$ref.id;
    const room = parseRoomData(project.rooms[roomId]?.data);
    if (!room)
      diagnostics.push(diagnostic(`${path}/feature/room/$ref`, `Missing Room '${roomId}'.`));
    else if (!room.features.some((feature) => feature.id === subject.feature.featureId))
      diagnostics.push(
        diagnostic(
          `${path}/feature/featureId`,
          `Missing Feature '${subject.feature.featureId}' on Room '${roomId}'.`,
        ),
      );
    return;
  }
  const interactableId = subject.feature.interactable.$ref.id;
  const instance = project.interactableInstances[interactableId];
  const interactable = instance
    ? parseInteractableData(project.interactables[instance.definition.$ref.id]?.data)
    : null;
  if (!interactable)
    diagnostics.push(
      diagnostic(
        `${path}/feature/interactable/$ref`,
        `Missing Interactable Instance '${interactableId}'.`,
      ),
    );
  else if (!interactable.features.some((feature) => feature.id === subject.feature.featureId))
    diagnostics.push(
      diagnostic(
        `${path}/feature/featureId`,
        `Missing Feature '${subject.feature.featureId}' on Interactable Instance '${interactableId}'.`,
      ),
    );
}

function validateSeenTarget(
  project: AuthoringProject,
  target: z.infer<typeof testSeenTargetSchema>,
  path: string,
  diagnostics: TestSchemaDiagnostic[],
) {
  const tracked = (item: { seenTracking?: string }) => item.seenTracking !== 'never';
  const matches = (item: { id: string; seenTracking?: string; seenKey?: string }) =>
    tracked(item) &&
    ('seenKey' in target
      ? item.seenKey === target.seenKey
      : 'itemId' in target && item.id === target.itemId);
  let found = false;
  if (target.kind === 'dialogue-line' || target.kind === 'dialogue-choice') {
    const dialogue = parseDialogueData(project.dialogues[target.recordId]?.data);
    if (!dialogue) {
      diagnostics.push(diagnostic(`${path}/recordId`, `Missing Dialogue '${target.recordId}'.`));
      return;
    }
    if (target.kind === 'dialogue-line')
      found = dialogue.blocks.some(
        (block) =>
          block.type === 'sequence' &&
          block.segments.some((segment) => segment.type === 'line' && matches(segment)),
      );
    else found = dialogue.edges.some((edge) => edge.kind === 'choice' && matches(edge));
  } else {
    const scene = parseSceneData(project.scenes[target.recordId]?.data);
    if (!scene) {
      diagnostics.push(diagnostic(`${path}/recordId`, `Missing Scene '${target.recordId}'.`));
      return;
    }
    if (target.kind === 'scene-text')
      found = scene.events.some(
        (event) => event.type === 'show-text' && event.enabled && matches(event),
      );
    else
      found = scene.events.some(
        (event) =>
          event.type === 'choice' &&
          event.enabled &&
          ('seenKey' in target
            ? event.options.some((option) => tracked(option) && option.seenKey === target.seenKey)
            : event.id === target.stepId &&
              event.options.some((option) => option.id === target.optionId && tracked(option))),
      );
  }
  if (!found)
    diagnostics.push(
      diagnostic(path, 'Seen target is missing or is not tracked by its authored record.'),
    );
}

function validateExpectation(
  project: AuthoringProject,
  expectation: TestExpectationData,
  path: string,
  diagnostics: TestSchemaDiagnostic[],
) {
  const numeric = new Set<TestExpectationOperator>(['gt', 'gte', 'lt', 'lte']);
  const presence = new Set<TestExpectationOperator>(['present', 'absent']);
  const equality = new Set<TestExpectationOperator>(['eq', 'ne']);
  if (expectation.type === 'expect-rollback-available' && expectation.operator !== 'eq')
    diagnostics.push(
      diagnostic(`${path}/operator`, 'Rollback availability expectations require eq.'),
    );
  if (
    ['expect-profile-unlocked', 'expect-profile-property', 'expect-seen'].includes(
      expectation.type,
    ) &&
    expectation.operator !== 'eq'
  )
    diagnostics.push(diagnostic(`${path}/operator`, 'Profile expectations require eq.'));
  if (expectation.type === 'expect-audio-filter' || expectation.type === 'expect-desired-audio') {
    if (expectation.operator !== 'eq')
      diagnostics.push(diagnostic(`${path}/operator`, 'Audio expectations require eq.'));
    const validateOwner = (owner: z.infer<typeof testAudioOwnerSchema>, ownerPath: string) => {
      if (owner.kind === 'named-room' && !project.rooms[owner.room])
        diagnostics.push(diagnostic(ownerPath, 'Missing Room.'));
      if (owner.kind === 'scene' && !project.scenes[owner.scene])
        diagnostics.push(diagnostic(ownerPath, 'Missing Scene.'));
      if (owner.kind === 'dialogue' && !project.dialogues[owner.dialogue])
        diagnostics.push(diagnostic(ownerPath, 'Missing Dialogue.'));
    };
    if (expectation.type === 'expect-audio-filter') {
      const filter = expectation.audioFilter;
      if (filter.target.kind === 'instance')
        validateOwner(filter.target.instanceOwner, `${path}/audioFilter/target/instanceOwner`);
      if (!filter.absent && filter.declaringOwner)
        validateOwner(filter.declaringOwner, `${path}/audioFilter/declaringOwner`);
    } else {
      const audio = expectation.desiredAudio;
      if (audio.instanceOwner)
        validateOwner(audio.instanceOwner, `${path}/desiredAudio/instanceOwner`);
      else if (audio.instanceId !== 'background-music')
        diagnostics.push(
          diagnostic(
            `${path}/desiredAudio/instanceOwner`,
            'Audio instance requires an explicit owner.',
          ),
        );
      if (!audio.absent && !project.assets[audio.asset])
        diagnostics.push(diagnostic(`${path}/desiredAudio/asset`, 'Missing Asset.'));
    }
  }
  if (
    expectation.type === 'expect-profile-unlocked' &&
    expectation.profileUnlocked &&
    !project.unlocks?.[expectation.profileUnlocked.id]
  )
    diagnostics.push(diagnostic(`${path}/profileUnlocked/id`, 'Missing Profile Unlock.'));
  if (
    expectation.type === 'expect-profile-property' &&
    expectation.profileProperty &&
    !project.profileProperties?.[expectation.profileProperty.id]
  )
    diagnostics.push(diagnostic(`${path}/profileProperty/id`, 'Missing Profile Property.'));
  if (expectation.type === 'expect-seen' && expectation.seenContent)
    validateSeenTarget(
      project,
      expectation.seenContent.target,
      `${path}/seenContent/target`,
      diagnostics,
    );
  if (expectation.type === 'spatial-clickable') {
    const { targetKind, targetId, roomId } = expectation.spatialClickable;
    if (expectation.operator !== 'present')
      diagnostics.push(diagnostic(`${path}/operator`, 'Spatial clickability requires present.'));
    if (targetKind === 'interactable') {
      if (!project.interactableInstances[targetId])
        diagnostics.push(
          diagnostic(`${path}/spatialClickable/targetId`, 'Missing Interactable Instance.'),
        );
    } else {
      const room = parseRoomData(project.rooms[roomId]?.data);
      if (!room) diagnostics.push(diagnostic(`${path}/spatialClickable/roomId`, 'Missing Room.'));
      else if (
        !(targetKind === 'room-feature' ? room.features : room.exits).some(
          (item) => item.id === targetId,
        )
      )
        diagnostics.push(
          diagnostic(`${path}/spatialClickable/targetId`, 'Missing Room spatial target.'),
        );
    }
  }
  if (
    expectation.type === 'quantity' &&
    !numeric.has(expectation.operator) &&
    !equality.has(expectation.operator)
  )
    diagnostics.push(
      diagnostic(
        `${path}/operator`,
        'Quantity expectations require a numeric or equality operator.',
      ),
    );
  if (
    (expectation.type === 'trait' ||
      expectation.type === 'event' ||
      expectation.type === 'diagnostic') &&
    !presence.has(expectation.operator)
  )
    diagnostics.push(
      diagnostic(
        `${path}/operator`,
        `${titleCase(expectation.type)} expectations require present or absent.`,
      ),
    );
  if (
    expectation.type === 'layout' &&
    expectation.layout.field === 'mounted' &&
    !presence.has(expectation.operator)
  )
    diagnostics.push(
      diagnostic(`${path}/operator`, 'Mounted Layout expectations require present or absent.'),
    );
  if (
    expectation.type === 'layout' &&
    expectation.layout.field === 'state' &&
    presence.has(expectation.operator)
  )
    diagnostics.push(
      diagnostic(
        `${path}/operator`,
        'Layout state expectations require equality or numeric comparison.',
      ),
    );
  if (
    expectation.type === 'layout' &&
    expectation.layout.field === 'state' &&
    numeric.has(expectation.operator) &&
    typeof expectation.layout.value !== 'number'
  )
    diagnostics.push(
      diagnostic(
        `${path}/layout/value`,
        'Numeric Layout state comparisons require a numeric expected value.',
      ),
    );
  if (expectation.type === 'entity-state' && !equality.has(expectation.operator))
    diagnostics.push(diagnostic(`${path}/operator`, 'Entity-state expectations require eq or ne.'));
  if (expectation.type === 'ui-element') {
    const documentId = expectation.uiElement.documentId?.trim() ?? '';
    const mountInstanceId = expectation.uiElement.mountInstanceId?.trim() ?? '';
    if (documentId.length > 0 === mountInstanceId.length > 0)
      diagnostics.push(
        diagnostic(
          `${path}/uiElement`,
          'UI element expectation requires exactly one address: documentId or mountInstanceId.',
        ),
      );
    if (!expectation.uiElement.selector.trim())
      diagnostics.push(
        diagnostic(`${path}/uiElement/selector`, 'UI element expectation selector is required.'),
      );
    if (expectation.uiElement.field === 'present' && !presence.has(expectation.operator))
      diagnostics.push(
        diagnostic(
          `${path}/operator`,
          'UI element presence expectations require present or absent.',
        ),
      );
    if (expectation.uiElement.field === 'visible' && !equality.has(expectation.operator))
      diagnostics.push(
        diagnostic(`${path}/operator`, 'UI element visibility expectations require eq or ne.'),
      );
  }
  if (
    (expectation.type === 'current-room' || expectation.type === 'active-flow') &&
    !equality.has(expectation.operator) &&
    !presence.has(expectation.operator)
  )
    diagnostics.push(
      diagnostic(
        `${path}/operator`,
        `${titleCase(expectation.type)} expectations require equality or presence operators.`,
      ),
    );
  if (
    expectation.type === 'location' &&
    !equality.has(expectation.operator) &&
    !presence.has(expectation.operator)
  )
    diagnostics.push(
      diagnostic(
        `${path}/operator`,
        'Location expectations require equality or presence operators.',
      ),
    );
  if (
    expectation.type === 'property' &&
    numeric.has(expectation.operator) &&
    typeof expectation.property.value !== 'number'
  )
    diagnostics.push(
      diagnostic(
        `${path}/property/value`,
        'Numeric property comparisons require a numeric expected value.',
      ),
    );

  if (expectation.type === 'current-room' && equality.has(expectation.operator)) {
    if (!expectation.currentRoom.roomId)
      diagnostics.push(diagnostic(`${path}/currentRoom/roomId`, 'Room ID is required.'));
    else if (!project.rooms[expectation.currentRoom.roomId])
      diagnostics.push(
        diagnostic(
          `${path}/currentRoom/roomId`,
          `Missing Room '${expectation.currentRoom.roomId}'.`,
        ),
      );
  }

  if (expectation.type === 'location') {
    const collection =
      expectation.location.entityKind === 'character'
        ? project.characters
        : project.interactableInstances;
    if (!expectation.location.entityId)
      diagnostics.push(diagnostic(`${path}/location/entityId`, 'Entity ID is required.'));
    else if (!collection[expectation.location.entityId])
      diagnostics.push(
        diagnostic(
          `${path}/location/entityId`,
          `Missing ${titleCase(expectation.location.entityKind)} '${expectation.location.entityId}'.`,
        ),
      );
    if (expectation.location.locationKind === 'room' && !project.rooms[expectation.location.roomId])
      diagnostics.push(
        diagnostic(`${path}/location/roomId`, `Missing Room '${expectation.location.roomId}'.`),
      );
    if (
      expectation.location.locationKind === 'inventory' &&
      !expectation.location.inventoryId.trim()
    )
      diagnostics.push(diagnostic(`${path}/location/inventoryId`, 'Inventory ID is required.'));
  }

  if (
    expectation.type === 'quantity' &&
    !project.interactableInstances[expectation.quantity.interactableId]
  )
    diagnostics.push(
      diagnostic(
        `${path}/quantity/interactableId`,
        `Missing Interactable Instance '${expectation.quantity.interactableId}'.`,
      ),
    );

  if (expectation.type === 'trait') {
    const ownerExists =
      expectation.trait.ownerKind === 'room'
        ? !!project.rooms[expectation.trait.ownerId]
        : expectation.trait.ownerKind === 'character'
          ? !!project.characters[expectation.trait.ownerId]
          : !!project.interactableInstances[expectation.trait.ownerId];
    if (!ownerExists)
      diagnostics.push(
        diagnostic(
          `${path}/trait/ownerId`,
          `Missing ${titleCase(expectation.trait.ownerKind)} '${expectation.trait.ownerId}'.`,
        ),
      );
    if (!project.traits[expectation.trait.traitId])
      diagnostics.push(
        diagnostic(`${path}/trait/traitId`, `Missing Trait '${expectation.trait.traitId}'.`),
      );
  }

  if (expectation.type === 'entity-state') {
    const collection =
      expectation.entityState.entityKind === 'character'
        ? project.characters
        : project.interactableInstances;
    if (!collection[expectation.entityState.entityId])
      diagnostics.push(
        diagnostic(
          `${path}/entityState/entityId`,
          `Missing ${titleCase(expectation.entityState.entityKind)} '${expectation.entityState.entityId}'.`,
        ),
      );
  }

  if (expectation.type === 'active-flow' && equality.has(expectation.operator)) {
    const collection = expectation.activeFlow.kind === 'scene' ? project.scenes : project.dialogues;
    if (!expectation.activeFlow.flowId)
      diagnostics.push(diagnostic(`${path}/activeFlow/flowId`, 'Flow ID is required.'));
    else if (!collection[expectation.activeFlow.flowId])
      diagnostics.push(
        diagnostic(
          `${path}/activeFlow/flowId`,
          `Missing ${titleCase(expectation.activeFlow.kind)} '${expectation.activeFlow.flowId}'.`,
        ),
      );
  }

  if (expectation.type === 'layout' && !project.layouts[expectation.layout.layoutId])
    diagnostics.push(
      diagnostic(`${path}/layout/layoutId`, `Missing Layout '${expectation.layout.layoutId}'.`),
    );

  if (expectation.type === 'property') {
    if (expectation.property.scope === 'global') {
      if (!project.variables[expectation.property.propertyId])
        diagnostics.push(
          diagnostic(
            `${path}/property/propertyId`,
            `Missing global Property '${expectation.property.propertyId}'.`,
          ),
        );
    } else {
      const ownerExists =
        expectation.property.scope === 'room'
          ? !!project.rooms[expectation.property.ownerId]
          : expectation.property.scope === 'character'
            ? !!project.characters[expectation.property.ownerId]
            : !!project.interactableInstances[expectation.property.ownerId];
      if (!ownerExists)
        diagnostics.push(
          diagnostic(
            `${path}/property/ownerId`,
            `Missing ${titleCase(expectation.property.scope)} '${expectation.property.ownerId}'.`,
          ),
        );
    }
  }
}

function validateStep(
  project: AuthoringProject,
  step: TestStepData,
  path: string,
  diagnostics: TestSchemaDiagnostic[],
) {
  if (!step.label.trim()) diagnostics.push(diagnostic(`${path}/label`, 'Step label is required.'));
  validateUniqueIds(step.expectations, `${path}/expectations`, 'expectation', diagnostics);
  step.expectations.forEach((expectation, index) =>
    validateExpectation(project, expectation, `${path}/expectations/${index}`, diagnostics),
  );
  if (!step.enabled) return;
  if (step.input === 'set-profile-state' && step.setProfileState) {
    step.setProfileState.unlocks?.forEach((id, index) => {
      if (!project.unlocks?.[id])
        diagnostics.push(
          diagnostic(`${path}/setProfileState/unlocks/${index}`, 'Missing Profile Unlock.'),
        );
    });
    for (const id of Object.keys(step.setProfileState.properties ?? {}))
      if (!project.profileProperties?.[id])
        diagnostics.push(
          diagnostic(`${path}/setProfileState/properties/${id}`, 'Missing Profile Property.'),
        );
    step.setProfileState.seen?.forEach((target, index) =>
      validateSeenTarget(project, target, `${path}/setProfileState/seen/${index}`, diagnostics),
    );
  }
  if (step.input === 'line-interrupt' && !step.lineInterrupt)
    diagnostics.push(diagnostic(`${path}/lineInterrupt`, 'Line Interrupt payload is required.'));
  if (step.input === 'statement-navigation' && !step.statementNavigation)
    diagnostics.push(
      diagnostic(`${path}/statementNavigation`, 'Statement Navigation direction is required.'),
    );
  if (step.input === 'set-voice-locale' && !step.setVoiceLocale)
    diagnostics.push(diagnostic(`${path}/setVoiceLocale`, 'Voice locale payload is required.'));
  if (step.input === 'set-text-locale' && !step.setTextLocale)
    diagnostics.push(diagnostic(`${path}/setTextLocale`, 'Text locale payload is required.'));
  if (step.verifyClickable && step.input !== 'primary-activate' && step.input !== 'open-verb-menu')
    diagnostics.push(
      diagnostic(
        `${path}/verifyClickable`,
        'verifyClickable requires primary-activate or open-verb-menu.',
      ),
    );
  if (step.input === 'select-subjects')
    step.selectSubjects.subjects.forEach((subject, index) =>
      validateInteractionSubject(
        project,
        subject,
        `${path}/selectSubjects/subjects/${index}`,
        diagnostics,
      ),
    );
  if (step.input === 'primary-activate' || step.input === 'open-verb-menu') {
    if (!step.subjectAction.subject)
      diagnostics.push(diagnostic(`${path}/subjectAction/subject`, 'A subject is required.'));
    else
      validateInteractionSubject(
        project,
        step.subjectAction.subject,
        `${path}/subjectAction/subject`,
        diagnostics,
      );
  }
  if (step.input === 'run-interaction') {
    validateRef(project, step.runInteraction.verb, `${path}/runInteraction/verb`, diagnostics);
    const verbRecord = step.runInteraction.verb
      ? project.verbs[step.runInteraction.verb.$ref.id]
      : undefined;
    const verb = verbRecord ? parseVerbData(verbRecord.data) : null;
    const expectedSlots = new Set(verb?.bindingOrder ?? []);
    const actualSlots = step.runInteraction.bindings.map((binding) => binding.slotId);
    if (
      verb &&
      (actualSlots.length !== expectedSlots.size ||
        new Set(actualSlots).size !== actualSlots.length ||
        actualSlots.some((slotId) => !expectedSlots.has(slotId)))
    )
      diagnostics.push(
        diagnostic(
          `${path}/runInteraction/bindings`,
          'Run Interaction must bind every named Verb slot exactly once.',
        ),
      );
    step.runInteraction.bindings.forEach((binding, index) =>
      validateInteractionSubject(
        project,
        binding.subject,
        `${path}/runInteraction/bindings/${index}/subject`,
        diagnostics,
      ),
    );
  }
  if (
    (step.input === 'save' || step.input === 'load') &&
    !isCanonicalTestSaveSlotId(step.saveSlot.slotId)
  )
    diagnostics.push(
      diagnostic(
        `${path}/saveSlot/slotId`,
        "Save slot must be 'autosave' or 'slot-N' for a non-negative integer N.",
      ),
    );
  if (step.input === 'ui-click') {
    const documentId = step.uiClick.documentId?.trim() ?? '';
    const mountInstanceId = step.uiClick.mountInstanceId?.trim() ?? '';
    if (documentId.length > 0 === mountInstanceId.length > 0)
      diagnostics.push(
        diagnostic(
          `${path}/uiClick`,
          'UI click requires exactly one address: documentId or mountInstanceId.',
        ),
      );
    if (!step.uiClick.selector.trim())
      diagnostics.push(diagnostic(`${path}/uiClick/selector`, 'UI click selector is required.'));
  }
}

export function validateTestData(
  project: AuthoringProject,
  testId: string,
  record: AuthoringRecordBase,
): TestSchemaDiagnostic[] {
  const diagnostics: TestSchemaDiagnostic[] = [];
  const parsed = testDataSchema.safeParse(record.data);
  const base = `/tests/${testId}/data`;
  if (!parsed.success) {
    for (const issue of parsed.error.issues)
      diagnostics.push(diagnostic(`${base}/${issue.path.map(String).join('/')}`, issue.message));
    return diagnostics;
  }
  const data = parsed.data;
  if (!data.displayName.trim())
    diagnostics.push(diagnostic(`${base}/displayName`, 'Display name is required.', 'warning'));
  if (data.steps.length === 0)
    diagnostics.push(diagnostic(`${base}/steps`, 'Test requires at least one step.'));
  validateUniqueIds(data.steps, `${base}/steps`, 'step', diagnostics);
  const stepIds = new Set(data.steps.map((step) => step.id));
  if (data.preview.selectedStepId && !stepIds.has(data.preview.selectedStepId))
    diagnostics.push(
      diagnostic(
        `${base}/preview/selectedStepId`,
        `Missing preview step '${data.preview.selectedStepId}'.`,
        'warning',
      ),
    );
  data.steps.forEach((step, index) =>
    validateStep(project, step, `${base}/steps/${index}`, diagnostics),
  );
  validateUniqueIds(
    data.finalExpectations,
    `${base}/finalExpectations`,
    'expectation',
    diagnostics,
  );
  data.finalExpectations.forEach((expectation, index) =>
    validateExpectation(project, expectation, `${base}/finalExpectations/${index}`, diagnostics),
  );
  return diagnostics;
}
