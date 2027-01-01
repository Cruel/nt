import { z } from 'zod';
import { authoringProjectSchema } from './authoring-project';
import { authoringLocalizationSchema, namedMessageKeySchema } from './authoring-localization';
import { authoringRecordSchemas } from './authoring-records';
import {
  layoutAssetRefSchema,
  layoutHudShapeSchema,
  layoutPersistableValueSchema,
  layoutStateShapeSchema,
} from './authoring-layouts';
import { interactableLocationSchema } from './authoring-interactables';
import { entityIdSchema, jsonValueSchema, layoutContractIdSchema } from './authoring-common';
import { visualSchema } from './authoring-animations';
import { animationRefSchema } from './authoring-flow';
import {
  archetypeRefSchema,
  assetRefSchema,
  characterRefSchema,
  conditionSchema,
  dialogueRefSchema,
  flowTargetSchema,
  gameplayCommandSchema,
  gameplayConfigurationSourceSchema,
  gameplayIdentityOperandSchema,
  interactableInstanceRefSchema,
  interactableMatcherSchema,
  interactableOperandSchema,
  interactableRefSchema,
  inventoryOperandSchema,
  inventoryOwnerOperandSchema,
  inventoryOwnerSchema,
  inventoryReferenceSchema,
  layoutRefSchema,
  locationOperandSchema,
  locationSubjectOperandSchema,
  materialRefSchema,
  roomOperandSchema,
  roomRefSchema,
  stageRefSchema,
  compositionRefSchema,
  motionTrackRefSchema,
  runtimeScalarSchema,
  sceneRefSchema,
  scriptRefSchema,
  textContentSchema,
  inlineTextContent,
  traitRefSchema,
  variableRefSchema,
  verbRefSchema,
} from './authoring-flow';
import {
  materialApplicationParameterOverrideSchema,
  materialApplicationParameterSourceSchema,
  materialApplicationSchema,
  materialApplicationSpecializationSchema,
  materialApplicationTextureOverrideSchema,
} from './authoring-material-applications';
import {
  luaExplicitDependenciesSchema,
  luaExplicitDependencyTargetSchema,
} from './authoring-lua-analysis';
import { shaderUniformValueSchema } from './authoring-shaders';
import { cursorNamedIdSchema, cursorTargetSchema } from './authoring-cursor-vocabulary';
import {
  editorChaptersStateSchema,
  editorRecordMetadataStateSchema,
  editorTagsStateSchema,
} from './editor-project-state';
import { PROJECT_WORKSPACE_SCHEMA_VERSION } from '../project-workspace/project-workspace-contracts';
import { workspaceManifestSchema } from '../project-workspace/workspace-manifest-schema';
import {
  decodeVariableYaml,
  encodeVariableYaml,
  variableYamlSourceSchema,
} from '../project-workspace/variable-yaml-source';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
  type RootSparseYamlFamily,
  type SparseRecordFamily,
} from '../project-workspace/sparse-record-yaml-source';
import { defaultRoomData } from './authoring-rooms';
import {
  defaultCompositionData,
  defaultStageData,
  stageNodeSchema,
  stageTextContentSchema,
} from './authoring-spatial';
import { defaultMotionTrackData, motionSegmentSchema } from './authoring-motion-tracks';
import { defaultMapData } from './authoring-maps';
import { defaultCharacterData } from './authoring-characters';
import { defaultInteractableData } from './authoring-interactables';
import { defaultVerbData } from './authoring-verbs';
import { defaultInteractionData } from './authoring-interactions';
import { defaultDialogueData } from './authoring-dialogues';
import { defaultSceneData } from './authoring-scenes';
import { defaultTestData } from './authoring-tests';
import { defaultMaterialData } from './authoring-materials';
import { defaultArchetypeData } from './authoring-archetypes';
import { defaultLayoutData } from './authoring-layouts';
import { decodeLayoutYaml, encodeLayoutYaml } from '../project-workspace/layout-yaml-source';
import {
  normalizeSchemaReference,
  renderSchemaDefinitions,
  renderSchemaNotation,
  schemaDocumentationEntries,
  type SchemaReferenceModel,
  type SchemaReferenceNode,
} from './schema-reference-model';
import { sourceSchemaReferenceJson } from './schema-reference-source';
import { contractReference, renderContractReferences } from './contract-reference';
import { withSchemaDocumentation } from './schema-documentation';

const trackedEditorSchema = z
  .object({
    chapters: editorChaptersStateSchema,
    tags: editorTagsStateSchema,
    recordMetadata: editorRecordMetadataStateSchema,
  })
  .strict();

const persistedLayoutSourceSchema = withSchemaDocumentation(
  z.discriminatedUnion('sourceMode', [
    z.object({ sourceMode: z.literal('file') }).strict(),
    z.object({ sourceMode: z.literal('asset'), sourceAsset: layoutAssetRefSchema }).strict(),
    z.object({ sourceMode: z.literal('none') }).strict(),
  ]),
  {
    constraints: [
      "For RML/RCSS, sourceMode 'file' owns the companion records/layouts/<layout-id>/layout.rml or layout.rcss file respectively.",
      "When an RML/RCSS selector is not 'file', the corresponding companion file must be absent.",
    ],
  },
);
const persistedLayoutLuaSourceSchema = withSchemaDocumentation(
  z.discriminatedUnion('sourceMode', [
    z.object({ sourceMode: z.literal('file') }).strict(),
    z.object({ sourceMode: z.literal('none') }).strict(),
  ]),
  {
    constraints: [
      "For Lua, sourceMode 'file' owns records/layouts/<layout-id>/layout.lua; sourceMode 'none' requires that companion file to be absent.",
    ],
  },
);
const persistedLayoutRecordSchema = authoringRecordSchemas.layouts.extend({
  data: authoringRecordSchemas.layouts.shape.data.extend({
    rml: persistedLayoutSourceSchema,
    rcss: persistedLayoutSourceSchema,
    lua: persistedLayoutLuaSourceSchema,
  }),
});

export const schemaSources = {
  'project.schema.json': workspaceManifestSchema,
  'traits.schema.json': authoringProjectSchema.shape.traits,
  'typography.schema.json': authoringProjectSchema.shape.typography.unwrap(),
  'localization.schema.json': authoringLocalizationSchema,
  'editor.schema.json': trackedEditorSchema,
  'records/assets.schema.json': authoringRecordSchemas.assets,
  'records/animations.schema.json': authoringRecordSchemas.animations,
  'records/variables.schema.json': variableYamlSourceSchema,
  'records/materials.schema.json': authoringRecordSchemas.materials,
  'records/layouts.schema.json': persistedLayoutRecordSchema,
  'records/archetypes.schema.json': authoringRecordSchemas.archetypes,
  'records/characters.schema.json': authoringRecordSchemas.characters,
  'records/rooms.schema.json': authoringRecordSchemas.rooms,
  'records/stages.schema.json': authoringRecordSchemas.stages,
  'records/compositions.schema.json': authoringRecordSchemas.compositions,
  'records/motion-tracks.schema.json': authoringRecordSchemas['motion-tracks'],
  'records/interactables.schema.json': authoringRecordSchemas.interactables,
  'records/verbs.schema.json': authoringRecordSchemas.verbs,
  'records/interactions.schema.json': authoringRecordSchemas.interactions,
  'records/dialogues.schema.json': authoringRecordSchemas.dialogues,
  'records/scenes.schema.json': authoringRecordSchemas.scenes,
  'records/maps.schema.json': authoringRecordSchemas.maps,
  'records/scripts.schema.json': authoringRecordSchemas.scripts,
  'records/tests.schema.json': authoringRecordSchemas.tests,
} as const;

const sharedReferenceSchemaSources = {
  MotionSegment: motionSegmentSchema,
  Visual: visualSchema,
  AnimationRef: animationRefSchema,
  EntityId: entityIdSchema,
  LayoutContractId: layoutContractIdSchema,
  JsonValue: jsonValueSchema,
  NamedMessageKey: namedMessageKeySchema,
  CursorId: cursorNamedIdSchema,
  CursorTarget: cursorTargetSchema,
  AssetRef: assetRefSchema,
  ArchetypeRef: archetypeRefSchema,
  MaterialRef: materialRefSchema,
  CharacterRef: characterRefSchema,
  DialogueRef: dialogueRefSchema,
  LayoutRef: layoutRefSchema,
  VariableRef: variableRefSchema,
  RoomRef: roomRefSchema,
  SceneRef: sceneRefSchema,
  ScriptRef: scriptRefSchema,
  InteractableRef: interactableRefSchema,
  VerbRef: verbRefSchema,
  TraitRef: traitRefSchema,
  InteractableInstanceRef: interactableInstanceRefSchema,
  InventoryOwner: inventoryOwnerSchema,
  InventoryRef: inventoryReferenceSchema,
  RuntimeScalar: runtimeScalarSchema,
  TextContent: textContentSchema,
  GameplayIdentityOperand: gameplayIdentityOperandSchema,
  InteractableOperand: interactableOperandSchema,
  LocationSubjectOperand: locationSubjectOperandSchema,
  RoomOperand: roomOperandSchema,
  InventoryOwnerOperand: inventoryOwnerOperandSchema,
  InventoryOperand: inventoryOperandSchema,
  LocationOperand: locationOperandSchema,
  InteractableMatcher: interactableMatcherSchema,
  Condition: conditionSchema,
  FlowTarget: flowTargetSchema,
  GameplayConfigurationSource: gameplayConfigurationSourceSchema,
  GameplayCommand: gameplayCommandSchema,
  InteractableLocation: interactableLocationSchema,
  LayoutPersistableValue: layoutPersistableValueSchema,
  LayoutStateShape: layoutStateShapeSchema,
  LayoutHudShape: layoutHudShapeSchema,
  LuaDependencyTarget: luaExplicitDependencyTargetSchema,
  LuaExplicitDependencies: luaExplicitDependenciesSchema,
  ShaderUniformValue: shaderUniformValueSchema,
  MaterialParameterSource: materialApplicationParameterSourceSchema,
  MaterialParameterOverride: materialApplicationParameterOverrideSchema,
  MaterialTextureOverride: materialApplicationTextureOverrideSchema,
  MaterialApplication: materialApplicationSchema,
  MaterialApplicationSpecialization: materialApplicationSpecializationSchema,
  StageRef: stageRefSchema,
  CompositionRef: compositionRefSchema,
  MotionTrackRef: motionTrackRefSchema,
  StageTextContent: stageTextContentSchema,
  StageNode: stageNodeSchema,
} as const satisfies Readonly<Record<string, z.ZodType>>;

function canonicalizeJson(value: unknown): unknown {
  if (Array.isArray(value)) return value.map(canonicalizeJson);
  if (!value || typeof value !== 'object') return value;
  return Object.fromEntries(
    Object.entries(value)
      .sort(([left], [right]) => (left < right ? -1 : left > right ? 1 : 0))
      .map(([key, nested]) => [key, canonicalizeJson(nested)]),
  );
}

export interface NovelTeaSchemaReferenceDocument {
  readonly id: string;
  readonly title: string;
  readonly rawSchemaPath: string;
  readonly yamlExamples: readonly CheckedYamlExample[];
  readonly model: SchemaReferenceModel;
}

export interface NovelTeaWebsiteSchemaReference {
  readonly schema: 'noveltea.website.schema-reference';
  readonly channel: 'dev';
  readonly unreleased: true;
  readonly projectWorkspaceVersion: number;
  readonly documents: readonly NovelTeaSchemaReferenceDocument[];
  readonly contracts: typeof contractReference;
}

let schemaReferenceDocumentsCache: readonly NovelTeaSchemaReferenceDocument[] | undefined;
let sharedReferenceModelsCache: readonly SchemaReferenceModel[] | undefined;
let sharedReferenceDefinitionsCache: Readonly<Record<string, SchemaReferenceNode>> | undefined;
let compactReferenceFilesCache: Readonly<Record<string, string>> | undefined;
let rawSchemaFilesCache: Readonly<Record<string, string>> | undefined;
const sourceReferenceJsonCache = new Map<string, Record<string, unknown>>();

function schemaTitle(relativePath: string): string {
  const base = relativePath.replace(/^records\//, '').replace(/\.schema\.json$/, '');
  if (base === 'project') return 'Project workspace manifest';
  if (base === 'traits') return 'Traits';
  if (base === 'typography') return 'Typography';
  if (base === 'localization') return 'Localization';
  if (base === 'editor') return 'Tracked editor metadata';
  const words = base.replaceAll('-', ' ');
  return `${words.charAt(0).toUpperCase()}${words.slice(1)} record`;
}

function sourceFamily(
  relativePath: string,
): SparseRecordFamily | 'layouts' | RootSparseYamlFamily | undefined {
  if (relativePath === 'project.schema.json') return 'project.yaml';
  if (relativePath === 'typography.schema.json') return 'typography.yaml';
  if (!relativePath.startsWith('records/') || relativePath === 'records/variables.schema.json')
    return undefined;
  return relativePath.slice('records/'.length).replace('.schema.json', '') as
    | SparseRecordFamily
    | 'layouts';
}

function referenceSourceJson(relativePath: string, schema: z.ZodType): Record<string, unknown> {
  const cached = sourceReferenceJsonCache.get(relativePath);
  if (cached) return cached;
  const source = sourceSchemaReferenceJson(schema, {
    family: sourceFamily(relativePath),
    rootSource: true,
  });
  sourceReferenceJsonCache.set(relativePath, source);
  return source;
}

export function createNovelTeaRawSchemaFiles(): Readonly<Record<string, string>> {
  rawSchemaFilesCache ??= Object.freeze(
    Object.fromEntries(
      Object.entries(schemaSources).map(([relativePath, schema]) => [
        relativePath,
        `${JSON.stringify(canonicalizeJson(referenceSourceJson(relativePath, schema)), null, 2)}\n`,
      ]),
    ),
  );
  return rawSchemaFilesCache;
}

interface CheckedYamlExample {
  readonly title: string;
  readonly description: string;
  readonly yaml: string;
}

function checkedYamlExamples(id: string): readonly CheckedYamlExample[] {
  const examples: CheckedYamlExample[] = [];
  if (id === 'records/variables') {
    const example = encodeVariableYaml({
      id: 'story-flag',
      label: 'Story Flag',
      data: { type: 'boolean', value: false },
    });
    // Keep the human-readable example checked against the exact admitted source contract.
    decodeVariableYaml(example);
    examples.push({
      title: 'Minimal YAML source',
      description:
        'Variables use `records/variables/<id>.yaml`. The `data.kind` field is determined by the record family and must be omitted; the notation above gives the omission defaults for `nullable` and `scope`. `data.value` remains required.',
      yaml: example.trimEnd(),
    });
  }
  if (['assets', 'animations', 'materials'].some((family) => id === `records/${family}`)) {
    const family = id.slice('records/'.length) as 'assets' | 'animations' | 'materials';
    const records = {
      assets: {
        id: 'example-image',
        label: 'Example Image',
        data: {
          kind: 'image',
          source: { type: 'project-file', path: 'assets/example.png' },
          aliases: [],
          imageMetadata: { width: 64, height: 64, hasAlpha: true, orientation: 1 },
        },
      },
      animations: {
        id: 'example-animation',
        label: 'Example Animation',
        data: {
          kind: 'animation',
          canvas: { width: 64, height: 64 },
          defaultMotionId: 'idle',
          motions: [{ id: 'idle', kind: 'sprite-sequence', frames: [], markers: [] }],
        },
      },
      materials: {
        id: 'example-material',
        label: 'Example Material',
        data: defaultMaterialData('Example Material'),
      },
    };
    const exampleRecord = authoringRecordSchemas[family].parse(records[family]);
    const example = encodeSparseRecordYaml(family, exampleRecord);
    const decoded = decodeSparseRecordYaml(family, example);
    if (!authoringRecordSchemas[family].safeParse(decoded).success)
      throw new Error(`Generated ${family} YAML source violates its normalized schema.`);
    examples.push({
      title: 'Minimal YAML source',
      description: `A ${family} record uses \`records/${family}/<id>.yaml\`; new records always use YAML. The record ID matches the filename. Asset \`data.kind\` is required because it identifies the asset type; Animation and Material kinds are implicit. Resource identity, import provenance, content hashes, animation timing, and material/shader settings are not discarded. Structured source uses restricted YAML; referenced media and shader files keep their original paths.`,
      yaml: example.trimEnd(),
    });
  }
  if (['records/layouts', 'records/archetypes', 'records/scripts'].includes(id)) {
    const label = 'Example';
    let example: string;
    if (id === 'records/layouts') {
      const layout = defaultLayoutData(label);
      const normalized = {
        id: 'example-layout',
        label,
        data: {
          ...layout,
          rml: { sourceMode: 'file' },
          rcss: { sourceMode: 'file' },
          lua: { sourceMode: 'file' },
        },
      };
      if (!persistedLayoutRecordSchema.safeParse(normalized).success)
        throw new Error('Generated Layout YAML source violates the persisted source schema.');
      example = encodeLayoutYaml(normalized);
      if (!persistedLayoutRecordSchema.safeParse(decodeLayoutYaml(example)).success)
        throw new Error('Generated Layout YAML example cannot be decoded.');
    } else {
      const family = id.slice('records/'.length) as 'archetypes' | 'scripts';
      const record =
        family === 'archetypes'
          ? { id: 'example-archetype', label, data: defaultArchetypeData('room') }
          : {
              id: 'example-script',
              label,
              data: {
                kind: 'script-module',
                source: { kind: 'project-file', path: 'scripts/example-script.lua' },
              },
            };
      const normalized = authoringRecordSchemas[family].parse(record);
      example = encodeSparseRecordYaml(family, normalized);
      if (
        !authoringRecordSchemas[family].safeParse(decodeSparseRecordYaml(family, example)).success
      )
        throw new Error(`Generated ${family} YAML source is invalid.`);
    }
    examples.push({
      title: 'Minimal YAML source',
      description:
        'These records use restricted YAML with stable record identities and comments. Layout metadata lives in `records/layouts/<id>/layout.yaml`; RML, RCSS, and Lua remain separate companion files with explicit ownership selectors. Script Module YAML references canonical `scripts/*.lua` project files, never embeds Lua. Archetype overrides remain JSON Pointers, and inheritance and default-property semantics are unchanged.',
      yaml: example.trimEnd(),
    });
  }
  if (
    [
      'rooms',
      'maps',
      'characters',
      'interactables',
      'verbs',
      'interactions',
      'dialogues',
      'scenes',
      'tests',
      'stages',
      'compositions',
      'motion-tracks',
    ].some((family) => id === `records/${family}`)
  ) {
    const family = id.slice('records/'.length) as Exclude<
      SparseRecordFamily,
      'assets' | 'animations' | 'materials' | 'archetypes' | 'scripts'
    >;
    const label = {
      rooms: 'Example Room',
      maps: 'Example Map',
      characters: 'Example Character',
      interactables: 'Example Interactable',
      verbs: 'Example Verb',
      interactions: 'Example Interaction',
      dialogues: 'Example Dialogue',
      scenes: 'Example Scene',
      tests: 'Example Test',
      stages: 'Example Stage',
      compositions: 'Example Composition',
      'motion-tracks': 'Example Motion Track',
    }[family];
    const data = {
      rooms: () => defaultRoomData(label),
      maps: () => defaultMapData(),
      characters: () => defaultCharacterData(label),
      interactables: () => defaultInteractableData(label),
      verbs: () => defaultVerbData(label),
      interactions: () => defaultInteractionData(),
      dialogues: () => defaultDialogueData(label),
      scenes: () => defaultSceneData(label),
      tests: () => defaultTestData(label),
      stages: () => {
        const stage = defaultStageData();
        stage.nodes.push(
          {
            id: 'backdrop',
            visualColor: '#263548',
            bounds: { x: 0, y: 0, width: 1920, height: 1080 },
          },
          {
            id: 'caption',
            text: {
              content: { markup: 'plain', source: { kind: 'inline', text: 'Welcome' } },
              bounds: { x: 48, y: 48, width: 400, height: 100 },
            },
          },
        );
        return stage;
      },
      compositions: () => defaultCompositionData(),
      'motion-tracks': () => defaultMotionTrackData(),
    }[family]();
    const example = encodeSparseRecordYaml(family, {
      id: `example-${family.slice(0, -1)}`,
      label,
      data,
    });
    const decoded = decodeSparseRecordYaml(family, example);
    if (!schemaSources[`records/${family}.schema.json`].safeParse(decoded).success)
      throw new Error(`Generated ${family} YAML example violates its normalized schema.`);
    examples.push({
      title: 'Minimal YAML source',
      description: `A ${family} YAML owner uses \`records/${family}/<id>.yaml\`. This checked example expands to the strict normalized record. The record ID must match the filename; \`data.kind\` is implicit. Single-target collection and registry references use bare IDs; polymorphic Composition resource values remain qualified. A scalar \`always\` is accepted only for typed Conditions. The shape above shows source omissions and defaults, without UI starter placeholders. Identity, discriminators, typed Property values, and Character-local versus Interactable definition-default Properties remain explicit when required. For Verbs and Interactions, named slots, priority tiers and rule/Command order are semantic; Offer discovery is independent of direct execution and Guards, and \`unhandled\` must remain explicit to preserve fallback.`,
      yaml: example.trimEnd(),
    });
    if (family === 'verbs') {
      const detailed = defaultVerbData('Inspect');
      const inline = (text: string) => inlineTextContent(text, 'plain');
      detailed.slots = [
        {
          id: 'object',
          label: inline('Object'),
          prompt: inline('Select {object}'),
          selectors: [{ kind: 'any-subject' }],
        },
      ];
      detailed.bindingOrder = ['object'];
      detailed.completedCommandText = inline('Inspect {object}');
      detailed.offers = [
        {
          id: 'inspect-objects',
          slotId: 'object',
          selectors: [{ kind: 'family', family: 'interactable' }],
          rank: 0,
          primary: false,
        },
      ];
      detailed.defaultProgram.outcome = 'unhandled';
      const authored = encodeSparseRecordYaml('verbs', {
        id: 'inspect',
        label: 'Inspect',
        data: detailed,
      });
      authoringRecordSchemas.verbs.parse(decodeSparseRecordYaml('verbs', authored));
      examples.push({
        title: 'Authored discovery and direct-run example',
        description:
          'The Offer publishes Inspect in subject-first discovery for interactables. Named slots and binding order also allow a completed Inspect command to be submitted directly without finding an Offer. `defaultProgram: { outcome: unhandled }` passes an unhandled result onward to the Project and engine fallback; it must not be erased. A more specific matching Offer with a false Condition suppresses publication rather than falling back to this broader Offer. The rule below defines execution independently of discovery.',
        yaml: authored.trimEnd(),
      });
    }
    if (family === 'interactions') {
      const detailed = defaultInteractionData();
      const exact = {
        kind: 'exact' as const,
        subject: {
          kind: 'interactable' as const,
          interactable: {
            $ref: { registry: 'interactableInstances' as const, id: 'sealed-box' },
          },
        },
      };
      detailed.rules = [
        {
          id: 'narrow',
          verb: { $ref: { collection: 'verbs', id: 'inspect' } },
          slots: [{ slotId: 'object', selectors: [exact] }],
          offer: null,
          guard: { kind: 'not', condition: { kind: 'always' } },
          priority: 10,
          program: { instructions: [], completion: { kind: 'return' }, outcome: 'unhandled' },
        },
        {
          id: 'broad',
          verb: { $ref: { collection: 'verbs', id: 'inspect' } },
          slots: [{ slotId: 'object', selectors: [{ kind: 'any-subject' }] }],
          offer: { slotId: 'object', rank: 0, primary: false },
          guard: { kind: 'always' },
          priority: 0,
          program: {
            instructions: [
              {
                id: 'show',
                kind: 'set-visible',
                subject: { kind: 'interaction-slot', slotId: 'object' },
                visible: true,
              },
              {
                id: 'enable',
                kind: 'set-enabled',
                subject: { kind: 'interaction-slot', slotId: 'object' },
                enabled: true,
              },
            ],
            completion: { kind: 'return' },
            outcome: 'handled',
          },
        },
      ];
      const authored = encodeSparseRecordYaml('interactions', {
        id: 'inspect-rules',
        label: 'Inspect Rules',
        data: detailed,
      });
      authoringRecordSchemas.interactions.parse(decodeSparseRecordYaml('interactions', authored));
      examples.push({
        title: 'Authored resolution, fallback, and command-order example',
        description:
          'Both Rules refer to the `inspect` Verb example above. A false narrow Guard makes execution continue to the broad structural tier; its `offer: null` disables discovery for that Rule without disabling direct execution. Broad Offer discovery remains independent of the Guard. Commands run in their sequence order (`show` then `enable`). Nonzero priority survives encoding, and only priority within the same structural tier is comparable. Equal passing highest-priority Rules produce an analyzer ambiguity diagnostic rather than resolving by declaration order. `unhandled` continues the rule → Verb → Project → engine fallback chain.',
        yaml: authored.trimEnd(),
      });
    }
  }
  return examples;
}

export function createNovelTeaSchemaReferenceDocuments(): readonly NovelTeaSchemaReferenceDocument[] {
  schemaReferenceDocumentsCache ??= Object.freeze(
    Object.entries(schemaSources).map(([relativePath, schema]) => ({
      id: relativePath.replace(/\.schema\.json$/, ''),
      title: schemaTitle(relativePath),
      rawSchemaPath: relativePath,
      yamlExamples: checkedYamlExamples(relativePath.replace(/\.schema\.json$/, '')),
      model: normalizeSchemaReference(
        schema,
        schemaTitle(relativePath)
          .split(' ')
          .map((word) => word.charAt(0).toUpperCase() + word.slice(1))
          .join(''),
        referenceSourceJson(relativePath, schema),
      ),
    })),
  );
  return schemaReferenceDocumentsCache;
}

export function createNovelTeaSharedReference() {
  const definitions = sharedReferenceDefinitions();
  return {
    definitions,
    definitionNames: new Set(Object.keys(definitions)),
    documentationEntries: sharedReferenceDocumentationEntries(),
  };
}

export function createNovelTeaWebsiteSchemaReference(): NovelTeaWebsiteSchemaReference {
  return {
    schema: 'noveltea.website.schema-reference',
    channel: 'dev',
    unreleased: true,
    projectWorkspaceVersion: PROJECT_WORKSPACE_SCHEMA_VERSION,
    documents: createNovelTeaSchemaReferenceDocuments(),
    contracts: contractReference,
  };
}

function sharedReferenceModels(): readonly SchemaReferenceModel[] {
  sharedReferenceModelsCache ??= Object.freeze(
    Object.entries(sharedReferenceSchemaSources).map(([name, schema]) =>
      normalizeSchemaReference(
        schema,
        name,
        sourceSchemaReferenceJson(schema, { sharedType: true }),
      ),
    ),
  );
  return sharedReferenceModelsCache;
}

function sharedReferenceDefinitions(): Readonly<Record<string, SchemaReferenceNode>> {
  if (sharedReferenceDefinitionsCache) return sharedReferenceDefinitionsCache;
  const models = sharedReferenceModels();
  const entries = new Map<string, SchemaReferenceNode>(
    models.map((model) => [model.name, model.root]),
  );
  for (const model of models)
    for (const [name, node] of Object.entries(model.definitions))
      if (!entries.has(name)) entries.set(name, node);
  sharedReferenceDefinitionsCache = Object.freeze(
    Object.fromEntries([...entries.entries()].sort(([left], [right]) => left.localeCompare(right))),
  );
  return sharedReferenceDefinitionsCache;
}

function sharedReferenceDocumentationEntries(): ReturnType<typeof schemaDocumentationEntries> {
  const entries = new Map<
    string,
    ReturnType<typeof schemaDocumentationEntries>[number]['documentation']
  >();
  for (const model of sharedReferenceModels()) {
    for (const { path, documentation } of schemaDocumentationEntries(model)) {
      const existing = entries.get(path);
      if (existing && JSON.stringify(existing) !== JSON.stringify(documentation))
        throw new Error(`Conflicting shared schema documentation for '${path}'.`);
      entries.set(path, documentation);
    }
  }
  return [...entries.entries()]
    .sort(([left], [right]) => left.localeCompare(right))
    .map(([path, documentation]) => ({ path, documentation }));
}

function appendDocumentationSections(
  lines: string[],
  entries: ReturnType<typeof schemaDocumentationEntries>,
): void {
  for (const { path, documentation } of entries) {
    lines.push(`## ${path}`, '');
    if (documentation.description) lines.push(documentation.description, '');
    for (const [label, notes] of [
      ['Note', documentation.notes],
      ['Constraint', documentation.constraints],
      ['Lifecycle', documentation.lifecycle],
    ] as const)
      for (const note of notes ?? []) lines.push(`- ${label}: ${note}`);
    if (documentation.status) lines.push(`- Status: ${documentation.status}`);
    if (documentation.related?.length) lines.push(`- Related: ${documentation.related.join(', ')}`);
    lines.push('');
    for (const example of documentation.examples ?? []) {
      lines.push(`### ${example.title}`, '');
      if (example.source) lines.push(`Source: ${example.source}`, '');
      lines.push('```json', JSON.stringify(canonicalizeJson(example.value), null, 2), '```', '');
    }
  }
}

export function createNovelTeaCompactReferenceFiles(): Readonly<Record<string, string>> {
  if (compactReferenceFilesCache) return compactReferenceFilesCache;
  const documents = createNovelTeaSchemaReferenceDocuments();
  const sharedDefinitions = sharedReferenceDefinitions();
  const sharedDefinitionNames = new Set(Object.keys(sharedDefinitions));
  const commonLines = [
    '# Shared authoring types',
    '',
    'Generated; do not edit. These named structures are used by multiple domain references and are defined once here to keep those files compact.',
    '',
  ];
  appendDocumentationSections(commonLines, sharedReferenceDocumentationEntries());
  commonLines.push(
    '## Shape and constraints',
    '',
    '```text',
    renderSchemaDefinitions(sharedDefinitions),
    '```',
    '',
  );
  const files: Record<string, string> = {
    ...renderContractReferences(),
    'index.md': [
      '# Project reference',
      '',
      'Generated from the canonical Project schemas. Read the relevant domain below before consulting raw JSON Schema.',
      '',
      'Notation describes tracked YAML source, not TypeScript or normalized runtime JSON. `?` permits omission; `?` without `= value` means absent, while `?` with `= value` uses that typed source default. Unmarked keys are required. Numbers are finite; objects reject unknown keys unless an index signature is shown. Source codecs expand declared defaults into the effective record during project reads, including validation, without writing them into authored YAML.',
      '',
      'Copy the checked YAML source examples, not the annotated normalized JSON fragments (which illustrate semantics but are not source templates). Single-target collection and registry references in Project YAML are bare IDs; polymorphic Composition resource values remain qualified. Typed Conditions may use the scalar `always`. Referenced IDs still require matching Project declarations. Run read-only `noveltea validate` for cross-record and contextual constraints that structural schemas cannot express.',
      '',
      '- [Shared authoring types](common.md) — reusable IDs, references, conditions, commands, and other vocabulary used by multiple domains',
      ...Object.entries(contractReference).map(
        ([id, contract]) => `- [${contract.title}](${id}.md)`,
      ),
      ...documents.map((document) => `- [${document.title}](${document.id}.md)`),
      '',
    ].join('\n'),
    'common.md': commonLines.join('\n'),
  };
  for (const document of documents) {
    const root = document.id.includes('/') ? '../' : '';
    const lines = [
      `# ${document.title}`,
      '',
      `Generated; do not edit. See [notation](${root}index.md) and [shared types](${root}common.md). Raw fallback: [JSON Schema](${root}../schemas/${document.rawSchemaPath}).`,
      '',
    ];
    appendDocumentationSections(
      lines,
      schemaDocumentationEntries(document.model, { omitDefinitions: sharedDefinitionNames }),
    );
    lines.push(
      '## Shape and constraints',
      '',
      '```text',
      renderSchemaNotation(document.model, { omitDefinitions: sharedDefinitionNames }),
      '```',
      '',
    );
    for (const example of document.yamlExamples) {
      lines.push(
        `## ${example.title}`,
        '',
        example.description,
        '',
        '```yaml',
        example.yaml,
        '```',
        '',
      );
    }
    files[`${document.id}.md`] = lines.join('\n');
  }
  compactReferenceFilesCache = Object.freeze(files);
  return compactReferenceFilesCache;
}
