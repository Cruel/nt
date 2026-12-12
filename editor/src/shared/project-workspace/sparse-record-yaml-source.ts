import type { ZodType } from 'zod';
import { authoringRecordSchemas } from '../project-schema/authoring-records';
import {
  testSourceStepPayloads,
  testSourceExpectationPayloads,
  testSourceValueExpectations,
} from '../project-schema/test-source-intent';
import { compactYamlText, expandYamlText, textYamlContract } from './text-content-yaml';
import { conditionSchema, type TextContent } from '../project-schema/authoring-flow';
import { defaultRoomData } from '../project-schema/authoring-rooms';
import { defaultMapData } from '../project-schema/authoring-maps';
import { characterDataSchema } from '../project-schema/authoring-characters';
import { defaultInteractionProgram } from '../project-schema/authoring-interaction-programs';
import { defaultDialogueData } from '../project-schema/authoring-dialogues';
import { decodeStructuredYaml, encodeStructuredYaml } from './structured-yaml-source';
import { annotatedYamlPaths } from './yaml-comment-impact';

export type SparseRecordFamily =
  | 'archetypes'
  | 'scripts'
  | 'assets'
  | 'animations'
  | 'materials'
  | 'rooms'
  | 'stages'
  | 'compositions'
  | 'motion-tracks'
  | 'maps'
  | 'characters'
  | 'interactables'
  | 'verbs'
  | 'interactions'
  | 'dialogues'
  | 'scenes'
  | 'tests';
type Family = SparseRecordFamily;
type ConversionFamily = Family | 'layouts' | 'variables' | 'root';
type Shape = Record<string, ZodType>;
type Dict = Record<string, unknown>;

const object = (value: unknown): value is Dict =>
  value !== null && typeof value === 'object' && !Array.isArray(value);
const same = (left: unknown, right: unknown): boolean =>
  JSON.stringify(left) === JSON.stringify(right);

const room = defaultRoomData();
const map = defaultMapData();

// Source omissions are semantic defaults, not UI initialization guesses. Paths are relative
// to the record and '*' matches a single array element. These are deliberately conservative:
// geometry, identities, presentation choices and union discriminators remain explicit.
const defaults: Record<ConversionFamily, Readonly<Record<string, unknown>>> = {
  root: {},
  variables: {},
  layouts: {},
  archetypes: { 'data.base': null, 'data.overrides': {} },
  scripts: {},
  // Resource metadata carries hashes, provenance and import/renderer settings.
  // No resource fields are presumed safe to omit without explicit schema defaults.
  assets: {},
  animations: {},
  materials: {},
  stages: {},
  compositions: {},
  'motion-tracks': {},
  rooms: {
    'data.description': room.description,
    'data.scriptHooks': [],
    'data.exits': [],
    'data.features': [],
    'data.lifecycle': room.lifecycle,
    'data.exits.*.condition': { kind: 'always' },
    'data.exits.*.onRejected': [],
  },
  maps: {
    'data.presentation': map.presentation,
    'data.locations': [],
    'data.connections': [],
    'data.locations.*.regions': [],
    'data.locations.*.label': null,
    'data.locations.*.icon': null,
    'data.locations.*.style': null,
    'data.locations.*.labelAnchor': null,
    'data.locations.*.connectionAnchor': null,
    'data.locations.*.visibility': { kind: 'always' },
    'data.locations.*.pickOrder': 0,
    'data.locations.*.logicalOrder': 0,
    'data.connections.*.label': null,
    'data.connections.*.icon': null,
    'data.connections.*.style': null,
    'data.connections.*.visibility': { kind: 'always' },
    'data.connections.*.logicalOrder': 0,
    'data.connections.*.path': [],
    'data.connections.*.hitRegions': [],
  },
  characters: {
    // Match the Character schema's defaults. The editor's starter Profile/Pose,
    // Expression and display-name placeholders are not source defaults.
    'data.displayName': '',
    'data.dialogue': characterDataSchema.parse({ inventories: [] }).dialogue,
    // Identity-bearing Profile and Expression choices must be authored. The
    // normalized Character initializer is not a source omission contract.
    'data.profiles': [],
    'data.expressions': [],
    'data.appearances': [],
    'data.gestures': [],
    'data.idles': [],
    'data.inventories': [],
    'data.initialWorldState': {
      location: { kind: 'unplaced' },
      enabled: true,
      visible: true,
    },
    'data.profiles.*.layers': [],
    'data.profiles.*.poses': [],
    'data.profiles.*.animationClips': [],
    'data.profiles.*.automaticAnimations': { blink: null, speaking: null },
    'data.profiles.*.automaticAnimations.blink': null,
    'data.profiles.*.automaticAnimations.speaking': null,
    'data.profiles.*.layers.*.role': null,
    'data.profiles.*.poses.*.layers': [],
    'data.profiles.*.poses.*.layers.*.visual': null,
    'data.profiles.*.poses.*.layers.*.materialApplication': null,
    'data.profiles.*.poses.*.layers.*.offset': { x: 0, y: 0 },
    'data.profiles.*.poses.*.layers.*.scale': 1,
    'data.profiles.*.poses.*.layers.*.anchor': { x: 0.5, y: 1 },
    'data.profiles.*.poses.*.layers.*.visible': true,
    'data.profiles.*.animationClips.*.frames.*.layers': [],
    'data.defaults.appearanceId': null,
    'data.defaults.idleId': null,
    'data.dialogue.name': '',
    'data.dialogue.nameColor': null,
    'data.dialogue.textColor': null,
    'data.dialogue.styleClass': '',
    'data.gestures.*.profiles': [],
    'data.gestures.*.profiles.*.cues': [],
    'data.gestures.*.profiles.*.cues.*.gain': 1,
    'data.gestures.*.profiles.*.cues.*.pan': 0,
    'data.appearances.*.profiles': [],
    'data.appearances.*.profiles.*.layers': [],
    'data.expressions.*.profiles': [],
    'data.expressions.*.profiles.*.layers': [],
    'data.initialWorldState.location': { kind: 'unplaced' },
    'data.initialWorldState.enabled': true,
    'data.initialWorldState.visible': true,
  },
  interactables: {
    // Definition gameplay policy (stackable/stackLimit) is NOT defaulted.
    // A lack of visual presentation, features or inventories is semantically inert.
    'data.presentation': {
      visual: null,
      materialApplication: null,
      inputRegions: [],
    },
    'data.presentation.visual': null,
    'data.presentation.materialApplication': null,
    'data.presentation.inputRegions': [],
    'data.features': [],
    'data.inventories': [],
    'data.features.*.traits': [],
    'data.features.*.localProperties': [],
    'data.features.*.defaultProperties': [],
    'data.features.*.inventories': [],
  },
  verbs: {
    'data.slots': [],
    'data.bindingOrder': [],
    'data.offers': [],
    'data.availability': { kind: 'always' },
    'data.defaultProgram': defaultInteractionProgram(),
    'data.defaultProgram.instructions': [],
    'data.defaultProgram.completion': { kind: 'return' },
    'data.defaultProgram.outcome': 'handled',
    'data.offers.*.rank': 0,
    'data.offers.*.primary': false,
  },
  interactions: {
    'data.rules': [],
    'data.rules.*.offer': null,
    'data.rules.*.guard': { kind: 'always' },
    'data.rules.*.priority': 0,
    'data.rules.*.program': defaultInteractionProgram(),
    'data.rules.*.program.instructions': [],
    'data.rules.*.program.completion': { kind: 'return' },
    'data.rules.*.program.outcome': 'handled',
    'data.rules.*.offer.rank': 0,
    'data.rules.*.offer.primary': false,
  },
  dialogues: {
    'data.displayName': '',
    'data.defaultSpeaker': null,
    'data.stageSlots': [],
    'data.mediaSlots': [],
    'data.settings': defaultDialogueData().settings,
    'data.settings.showDisabledChoices': true,
    'data.settings.logMode': 'everything',
    'data.edges': [],
    'data.completion': { kind: 'end' },
    'data.blocks.*.defaultSpeaker': null,
    'data.blocks.*.segments.*.speaker': null,
    'data.blocks.*.segments.*.cues': [],
    'data.blocks.*.segments.*.effects': [],
    'data.blocks.*.segments.*.showOnce': false,
    'data.blocks.*.segments.*.logged': true,
    'data.blocks.*.segments.*.autosaveSafePoint': false,
    'data.blocks.*.segments.*.mayYield': true,
    'data.blocks.*.segments.*.inputs': [],
    'data.blocks.*.segments.*.uiPolicy': 'conceal',
    'data.edges.*.effects': [],
    'data.edges.*.logged': true,
    'data.edges.*.autosaveSafePoint': false,
    'data.stageSlots.*.speakerSync': true,
    'data.stageSlots.*.initial': null,
    'data.mediaSlots.*.initial': null,
    'data.mediaSlots.*.visible': true,
    'data.blocks.*.segments.*.cues.*.waitForCompletion': false,
    'data.blocks.*.segments.*.cues.*.skippable': true,
  },
  scenes: {
    'data.displayName': '',
    'data.inputs': [],
    'data.outcomes': [],
    'data.events.*.enabled': true,
    'data.events.*.completionDependencies': [],
    'data.events.*.autosaveSafePoint': false,
    'data.events.*.inputs': [],
    'data.events.*.mayYield': true,
    'data.events.*.skippable': true,
    'data.events.*.waitForCompletion': false,
    'data.events.*.effects': [],
    'data.events.*.options.*.effects': [],
  },
  tests: {
    'data.displayName': '',
    'data.steps': [],
    'data.finalExpectations': [],
    'data.steps.*.enabled': true,
    'data.steps.*.expectations': [],
    // Inactive input payloads are retained in normalized data by Zod, but their
    // defaults are not meaningful commands or targets for the selected input.
    // Never infer a choice ID, selector, expectation operator or target.
    'data.steps.*.tick': { deltaSeconds: 0 },
    'data.steps.*.selectSubjects': { subjects: [] },
  },
};

/** Source omission values, indexed by normalized record path; '*' is one sequence item. */
export function sparseRecordYamlSourceDefaults(family: Family): Readonly<Record<string, unknown>> {
  return defaults[family];
}

function sourceDefault(family: ConversionFamily, path: readonly string[]): unknown {
  const table = defaults[family];
  for (let length = path.length; length > 0; length -= 1) {
    const key = path.slice(0, length).join('.');
    if (!Object.hasOwn(table, key)) continue;
    let value = table[key];
    for (const segment of path.slice(length)) {
      if (!object(value) || !Object.hasOwn(value, segment)) return undefined;
      value = value[segment];
    }
    return value;
  }
  return undefined;
}

function definition(schema: ZodType): Dict {
  return schema._zod.def as unknown as Dict;
}

function unwrap(schema: ZodType): ZodType {
  for (;;) {
    const def = definition(schema);
    if (['optional', 'nullable', 'default', 'readonly', 'nonoptional'].includes(String(def.type))) {
      schema = def.innerType as ZodType;
    } else if (def.type === 'lazy') {
      schema = (def.getter as () => ZodType)();
    } else if (def.type === 'pipe') {
      schema = def.in as ZodType;
    } else return schema;
  }
}

function conditionType(schema: ZodType): boolean {
  for (;;) {
    if (schema === conditionSchema) return true;
    const def = definition(schema);
    if (['optional', 'nullable', 'default', 'readonly', 'nonoptional'].includes(String(def.type)))
      schema = def.innerType as ZodType;
    else return false;
  }
}

function variant(schema: ZodType, value: unknown): ZodType {
  const def = definition(schema);
  if (def.type !== 'union') return schema;
  const options = def.options as ZodType[];
  if (object(value)) {
    // Zod unions may discriminate on 'kind', 'ownerKind', or another literal
    // field. Choose that variant before transforming its typed references;
    // source YAML bare IDs would otherwise fail safeParse against the normalized
    // alternative and leave opaque $ref wrappers unconverted.
    const matches = options.filter((option) => {
      const candidate = unwrap(option);
      if (definition(candidate).type !== 'object') return false;
      const shape = definition(candidate).shape as Shape;
      return Object.entries(shape).some(([key, field]) => {
        const literals = definition(unwrap(field)).values;
        return (
          Object.hasOwn(value, key) && Array.isArray(literals) && literals.includes(value[key])
        );
      });
    });
    if (matches.length === 1) return matches[0]!;
  }
  // Non-discriminated unions (e.g. placement presentation) are selected only by
  // their validated contract, never by guessing a gameplay kind from property names.
  return options.find((option) => option.safeParse(value).success) ?? schema;
}

export type SingleTargetReference = { key: 'collection' | 'registry'; target: string };

export function typedReference(schema: ZodType): SingleTargetReference | undefined {
  const shape = definition(schema).shape as Shape | undefined;
  if (definition(schema).type !== 'object' || !shape?.$ref) return undefined;
  const refShape = definition(unwrap(shape.$ref)).shape as Shape | undefined;
  if (!refShape || Object.keys(shape).length !== 1) return undefined;
  for (const key of ['collection', 'registry'] as const) {
    if (!refShape[key]) continue;
    const target = definition(unwrap(refShape[key]));
    const literals = target.values;
    if (
      target.type === 'literal' &&
      Array.isArray(literals) &&
      literals.length === 1 &&
      typeof literals[0] === 'string'
    )
      return { key, target: literals[0] };
  }
  return undefined;
}

export class BareYamlReferenceError extends Error {
  readonly code = 'authoring.yaml.single_target_ref_wrapper';
  constructor(
    readonly path: string,
    target: string,
  ) {
    super(`Expected a bare ${target} reference at ${path}.`);
    this.name = 'BareYamlReferenceError';
  }
}

/** The normalized Test schema contains editor-form placeholders; none are authored commands. */
function assertTestSourceIntent(source: unknown): void {
  if (!object(source) || !object(source.data)) return;
  const requireKey = (owner: Dict, key: string, path: string) => {
    if (!Object.hasOwn(owner, key))
      throw new Error(`Required Test YAML field ${path}/${key} must be authored explicitly.`);
  };
  const requireKeys = (owner: Dict, keys: readonly string[], path: string) =>
    keys.forEach((key) => requireKey(owner, key, path));
  const requireDocumentAddress = (owner: Dict, path: string) => {
    if (!Object.hasOwn(owner, 'documentId') && !Object.hasOwn(owner, 'mountInstanceId'))
      throw new Error(
        `Required Test YAML field ${path}/documentId or mountInstanceId must be authored explicitly.`,
      );
  };
  const inspectExpectations = (items: unknown, path: string) => {
    if (!Array.isArray(items)) return;
    items.forEach((item, index) => {
      if (!object(item)) return;
      const location = `${path}/${index}`;
      requireKey(item, 'type', location);
      requireKey(item, 'operator', location);
      const required =
        testSourceExpectationPayloads[
          String(item.type) as keyof typeof testSourceExpectationPayloads
        ];
      if (!required) return;
      const { key: payload, fields } = required;
      requireKey(item, payload, location);
      const detail = item[payload];
      if (!object(detail)) return; // The normalized schema reports non-object payloads.
      const nestedPath = `${location}/${payload}`;
      requireKeys(detail, fields, nestedPath);
      const comparison = !['present', 'absent'].includes(String(item.operator));
      if (
        comparison &&
        testSourceValueExpectations.includes(
          item.type as (typeof testSourceValueExpectations)[number],
        )
      )
        requireKey(detail, 'value', nestedPath);
      if (item.type === 'property' && detail.scope !== 'global')
        requireKey(detail, 'ownerId', nestedPath);
      if (item.type === 'location') {
        if (detail.locationKind === 'room') requireKey(detail, 'roomId', nestedPath);
        if (detail.locationKind === 'inventory') {
          requireKeys(detail, ['inventoryOwnerKind', 'inventoryId'], nestedPath);
          if (detail.inventoryOwnerKind !== 'project')
            requireKey(detail, 'inventoryOwnerId', nestedPath);
        }
      }
      if (item.type === 'layout' && detail.field === 'state' && comparison)
        requireKey(detail, 'value', nestedPath);
      if (item.type === 'ui-element') {
        requireDocumentAddress(detail, nestedPath);
        if (detail.field === 'visible' && comparison) requireKey(detail, 'value', nestedPath);
      }
    });
  };
  if (Array.isArray(source.data.steps))
    source.data.steps.forEach((step, index) => {
      if (!object(step)) return;
      const location = `/data/steps/${index}`;
      requireKey(step, 'input', location);
      const required =
        testSourceStepPayloads[String(step.input) as keyof typeof testSourceStepPayloads];
      if (required) {
        requireKey(step, required.key, location);
        const detail = step[required.key];
        if (object(detail)) requireKeys(detail, required.fields, `${location}/${required.key}`);
      }
      if (step.input === 'ui-click' && object(step.uiClick)) {
        requireDocumentAddress(step.uiClick, `${location}/uiClick`);
      }
      inspectExpectations(step.expectations, `${location}/expectations`);
    });
  inspectExpectations(source.data.finalExpectations, '/data/finalExpectations');
}

function convert(
  family: ConversionFamily,
  schemaInput: ZodType,
  value: unknown,
  path: string[],
  direction: 'read' | 'write',
  previous?: unknown,
  previousEffective?: unknown,
  keepPaths?: ReadonlySet<string>,
  stripDefaults = false,
  actualPath: string[] = path,
): unknown {
  const fallback = sourceDefault(family, path);
  if (direction === 'read' && value === undefined) return structuredClone(fallback);
  if (direction === 'write') {
    if (!stripDefaults && previous !== undefined && same(value, previousEffective)) return previous;
    // A default value does not make a union's identity optional. Only data.kind,
    // which is statically fixed by the record family, is omitted.
    const sourcePath = path.join('.');
    const annotated =
      previous !== undefined &&
      keepPaths !== undefined &&
      [...keepPaths].some(
        (notePath) => notePath === sourcePath || notePath.startsWith(`${sourcePath}.`),
      );
    if (path.at(-1) !== 'kind' && fallback !== undefined && same(value, fallback) && !annotated)
      return undefined;
  }
  if (value === null || value === undefined) return value;
  let schema = unwrap(schemaInput);
  if (conditionType(schemaInput)) {
    if (direction === 'read' && value === 'always') return { kind: 'always' };
    if (direction === 'write' && same(value, { kind: 'always' })) return 'always';
  }
  const selected = variant(schema, value);
  if (selected === schema && definition(schema).type === 'union') {
    let referenceError: BareYamlReferenceError | undefined;
    const matches = (definition(schema).options as ZodType[]).flatMap((option) => {
      try {
        const candidate = convert(
          family,
          option,
          value,
          path,
          direction,
          undefined,
          undefined,
          keepPaths,
          stripDefaults,
          actualPath,
        );
        return option.safeParse(candidate).success ? [candidate] : [];
      } catch (error) {
        if (!(error instanceof BareYamlReferenceError)) throw error;
        referenceError ??= error;
        return [];
      }
    });
    if (matches.length === 1) return matches[0];
    if (matches.length > 1) throw new Error(`Ambiguous YAML union variant at ${path.join('/')}.`);
    if (referenceError) throw referenceError;
    return value;
  }
  schema = unwrap(selected);
  const text = textYamlContract(schema);
  if (text) {
    if (direction === 'write') return compactYamlText(value as TextContent);
    const parsed = text.safeParse(value);
    if (!parsed.success) throw new Error(`Invalid YAML text content at /${actualPath.join('/')}.`);
    return expandYamlText(parsed.data);
  }
  const reference = typedReference(schema);
  if (reference) {
    if (direction === 'read') {
      if (typeof value !== 'string')
        throw new BareYamlReferenceError(
          '/' + actualPath.map((key) => key.replaceAll('~', '~0').replaceAll('/', '~1')).join('/'),
          reference.target,
        );
      return { $ref: { [reference.key]: reference.target, id: value } };
    }
    const ref = (value as { $ref?: Record<string, unknown> })?.$ref;
    if (ref?.[reference.key] !== reference.target || typeof ref.id !== 'string')
      throw new Error(`Invalid normalized ${reference.target} reference at ${path.join('/')}.`);
    return ref.id;
  }
  const def = definition(schema);
  if (def.type === 'array' && Array.isArray(value)) {
    const element = def.element as ZodType;
    const prior = Array.isArray(previous) ? previous : [];
    const priorEffective = Array.isArray(previousEffective) ? previousEffective : [];
    return value.map((entry, index) => {
      const identity = (item: unknown) =>
        object(item) && typeof item.id === 'string' ? item.id : undefined;
      const id = identity(entry);
      const formerIndex = id ? priorEffective.findIndex((item) => identity(item) === id) : index;
      return convert(
        family,
        element,
        entry,
        [...path, '*'],
        direction,
        formerIndex >= 0 ? prior[formerIndex] : undefined,
        formerIndex >= 0 ? priorEffective[formerIndex] : undefined,
        keepPaths,
        stripDefaults,
        [...actualPath, String(index)],
      );
    });
  }
  if (def.type === 'record' && object(value)) {
    return Object.fromEntries(
      Object.entries(value).map(([key, entry]) => [
        key,
        convert(
          family,
          def.valueType as ZodType,
          entry,
          [...path, '*'],
          direction,
          object(previous) ? previous[key] : undefined,
          object(previousEffective) ? previousEffective[key] : undefined,
          keepPaths,
          stripDefaults,
          [...actualPath, key],
        ),
      ]),
    );
  }
  if (def.type !== 'object' || !object(value)) return value;
  const shape = def.shape as Shape;
  const result: Dict = {};
  for (const [key, childSchema] of Object.entries(shape)) {
    const child = convert(
      family,
      childSchema,
      value[key],
      [...path, key],
      direction,
      object(previous) ? previous[key] : undefined,
      object(previousEffective) ? previousEffective[key] : undefined,
      keepPaths,
      stripDefaults,
      [...actualPath, key],
    );
    if (child !== undefined) result[key] = child;
  }
  // Let the strict normalized Zod schema diagnose unknown keys, rather than losing them.
  for (const [key, child] of Object.entries(value))
    if (!Object.hasOwn(shape, key)) result[key] = child;
  return result;
}

// Root and specialized record codecs share the reference projection without
// inheriting sparse-record defaults or implicit data.kind handling.
export function convertYamlReferences(
  schema: ZodType,
  value: unknown,
  direction: 'read' | 'write',
): unknown {
  return convert('root', schema, value, [], direction);
}

function projectRecordKind(family: Family, value: unknown, direction: 'read' | 'write'): unknown {
  if (family === 'assets' || !object(value) || !object(value.data)) return value;
  const data = { ...value.data };
  if (direction === 'read') {
    if (Object.hasOwn(data, 'kind'))
      throw new Error(`Redundant data.kind is not supported in ${family} YAML.`);
    data.kind = {
      archetypes: 'archetype',
      scripts: 'script-module',
      animations: 'animation',
      materials: 'material',
      rooms: 'room',
      stages: 'stage',
      compositions: 'composition',
      'motion-tracks': 'motion-track',
      maps: 'map',
      characters: 'character',
      interactables: 'interactable',
      verbs: 'verb',
      interactions: 'interaction',
      dialogues: 'dialogue',
      scenes: 'scene',
      tests: 'test',
    }[family];
  } else delete data.kind;
  return { ...value, data };
}

/** Layout source metadata uses file/none selectors, but shares typed reference source spelling. */
export function convertLayoutYamlReferences(value: unknown, direction: 'read' | 'write'): unknown {
  return convert('layouts', authoringRecordSchemas.layouts, value, [], direction);
}

// The normalized editor model still projects empty compatibility fields for
// gameplay consumers. None is an admitted physical Room source field.
const retiredRoomSourceFields = [
  'background',
  'presentationSpace',
  'anchors',
  'overlays',
  'cast',
  'interactables',
  'fallbackInteractablePlacementId',
  'fallbackInteractablePlacement',
  'props',
  'environments',
  'placements',
  'hotspots',
] as const;

function assertCanonicalRoomSource(source: unknown): void {
  const data = object(source) ? source.data : undefined;
  if (!object(data)) return;
  const retired = retiredRoomSourceFields.filter((field) => Object.hasOwn(data, field));
  if (retired.length)
    throw new Error(
      `Room YAML contains retired spatial fields: ${retired.map((field) => '/data/' + field).join(', ')}. Use stages and Room claims.`,
    );
  if (!Array.isArray(data.stages))
    throw new Error('Room YAML requires /data/stages (ordered Stage stack).');
}

export function decodeSparseRecordYaml(family: Family, text: string): unknown {
  const schema = authoringRecordSchemas[family];
  const source = decodeStructuredYaml(text);
  if (family === 'rooms') assertCanonicalRoomSource(source);
  if (family === 'characters') {
    const data = object(source) ? source.data : undefined;
    const defaults = object(data) ? data.defaults : undefined;
    if (
      !object(defaults) ||
      !Object.hasOwn(defaults, 'profileId') ||
      !Object.hasOwn(defaults, 'expressionId')
    )
      throw new Error('Character YAML requires explicit data.defaults.profileId and expressionId.');
  }
  if (family === 'tests') assertTestSourceIntent(source);
  // Admission belongs to the workspace projection so Zod errors retain their
  // normalized owner pointers, rather than becoming an opaque source-read error.
  return convert(family, schema, projectRecordKind(family, source, 'read'), [], 'read');
}

export function encodeSparseRecordYaml(
  family: Family,
  value: unknown,
  previousText?: string,
  keepCommentedDefaults = false,
): string {
  const schema = authoringRecordSchemas[family];
  const normalized = schema.parse(value);
  const previousSource =
    previousText === undefined ? undefined : decodeStructuredYaml(previousText);
  const previousEffective =
    previousText === undefined
      ? undefined
      : schema.parse(decodeSparseRecordYaml(family, previousText));
  const source = projectRecordKind(
    family,
    convert(
      family,
      schema,
      normalized,
      [],
      'write',
      previousSource,
      previousEffective,
      keepCommentedDefaults && previousText ? annotatedYamlPaths(previousText) : undefined,
    ),
    'write',
  );
  if (family === 'rooms') assertCanonicalRoomSource(source);
  return encodeStructuredYaml(source, previousText);
}

/** Explicit CLI-only compaction, with a normalized record proof rather than a source-text guess. */
export function stripSparseRecordYamlDefaults(family: Family, text: string): string {
  const schema = authoringRecordSchemas[family];
  const before = schema.parse(decodeSparseRecordYaml(family, text));
  const source = decodeStructuredYaml(text);
  const stripped = projectRecordKind(
    family,
    convert(family, schema, before, [], 'write', source, before, annotatedYamlPaths(text), true),
    'write',
  );
  const result = encodeStructuredYaml(stripped, text);
  const after = schema.parse(decodeSparseRecordYaml(family, result));
  if (!same(before, after)) throw new Error('Default compaction changed normalized record data.');
  return result;
}
