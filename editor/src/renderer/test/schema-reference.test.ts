import { describe, expect, it } from 'vite-plus/test';
import { z } from 'zod';
import { authoringRecordSchemas } from '../../shared/project-schema/authoring-records';
import { createNovelTeaAgentKitPayload } from '../../shared/agent-kit/agent-kit';
import {
  loadAgentKitProvenance,
  loadAgentKitSourceFiles,
  loadAgentKitSystemLayoutSourceFiles,
} from '../../shared/agent-kit/source';
import {
  normalizeSchemaReference,
  renderSchemaNotation,
  schemaDocumentationEntries,
} from '../../shared/project-schema/schema-reference-model';
import { withSchemaDocumentation } from '../../shared/project-schema/schema-documentation';
import {
  createNovelTeaCompactReferenceFiles,
  createNovelTeaSchemaReferenceDocuments,
  createNovelTeaWebsiteSchemaReference,
  createNovelTeaRawSchemaFiles,
  schemaSources,
} from '../../shared/project-schema/schema-reference';

describe('compact schema reference', () => {
  it('documents only project-file sources for Script Module records', () => {
    const raw = createNovelTeaRawSchemaFiles()['records/scripts.schema.json'];
    const reference = createNovelTeaCompactReferenceFiles()['records/scripts.md'];
    for (const output of [raw, reference]) {
      expect(output).toContain('project-file');
      expect(output).toContain('scripts');
      expect(output).not.toContain('inline-lua');
    }
  }, 20_000);

  it('keeps workspace and reference collections aligned', () => {
    const authoringCollections = Object.keys(authoringRecordSchemas).sort();
    expect(
      Object.keys(schemaSources)
        .filter((path) => path.startsWith('records/'))
        .map((path) => path.slice('records/'.length, -'.schema.json'.length))
        .sort(),
    ).toEqual(authoringCollections);
  });

  it('fails Agent Kit generation for an unindexed system UI file', () => {
    expect(() =>
      createNovelTeaAgentKitPayload(loadAgentKitSourceFiles(), loadAgentKitProvenance(), {
        ...loadAgentKitSystemLayoutSourceFiles(),
        'ui/runtime/unindexed.rml': '<rml/>',
      }),
    ).toThrow("Unindexed built-in Layout source 'ui/runtime/unindexed.rml'.");
  });

  it('shares checked spatial source and engine contract references with the website', () => {
    const website = createNovelTeaWebsiteSchemaReference();
    const files = createNovelTeaCompactReferenceFiles();
    const example = website.documents.find(({ id }) => id === 'records/stages')!.yamlExamples[0]!;
    expect(example.yaml).toContain('"y":');
    expect(files['records/stages.md']).toContain(example.yaml);
    for (const name of ['StageRef', 'CompositionRef', 'MotionTrackRef', 'StageTextContent']) {
      expect(files['common.md']).toContain(`\n${name} =`);
    }
    expect(
      website.contracts.materials.presets.find(({ id }) => id === 'postprocess-tint')?.parameters,
    ).toMatchObject({ u_tint: { type: 'color', default: [1, 1, 1, 1] } });
    expect(
      website.contracts['stage-attachments'].attachments.find(({ id }) => id === 'text')?.group,
    ).toBe('primary');
    expect(Object.keys(website.contracts['rmlui-data-model'].roots).sort()).toEqual([
      'activity_bounds',
      'gameplay',
      'hud',
      'hud_connected',
      'profile',
      'project',
      'shell',
    ]);
    expect(files['rmlui-data-model.md']).toContain('shell_set_subtitle_scale');
    expect(files['rmlui-data-model.md']).toContain('gameplay.dialogue.previous_line.body_rml');
    expect(files['rmlui-data-model.md']).toContain('`<nt-active-text>`');
    expect(Object.keys(website.contracts['lua-api'].profiles)).toHaveLength(9);
    expect(files['lua-api.md']).toContain('noveltea.presentation.play_video');
    expect(files['lua-api.md']).toContain('### Audio Playback, Desired Loops & Filters');
    expect(files['lua-api.md']).toContain('`audio._play`');
    expect(Object.keys(website.contracts['stage-controller-api'].authority).sort()).toEqual([
      'StageControllerActivity',
      'StageControllerAmbient',
    ]);
    expect(files['stage-controller-api.md']).toContain('## Budgets {#budgets}');
    expect(files['stage-controller-api.md']).toContain(
      '`on_pointer_down(ctx: ControllerContext, event: PointerEvent)`',
    );
    expect(files['stage-controller-api.md']).toContain('`:finish(outcome: string, payload?: any)`');
    const agentKit = createNovelTeaAgentKitPayload();
    expect(agentKit.files['technical/STAGE_CONTROLLERS.md']).toContain('StageControllerAmbient');
    expect(agentKit.files['types/noveltea.lua']).toContain('---@class ControllerContext');
    expect(agentKit.files['types/noveltea.lua']).toContain('---@class StageControllerModule');
    const stubs = agentKit.files['types/noveltea.lua'];
    expect(stubs).toContain('---@field composition_instances? string[][]');
    expect(stubs).toContain('---@param options ModelCommand');
    expect(stubs).toContain('---@param options? AudioPlayOptions');
    expect(stubs).toContain('function hooks.register(');
    expect(stubs).toContain('function import(');
    for (const file of ['lua-api.md', 'rmlui-data-model.md', 'stage-controller-api.md']) {
      let width = 0;
      for (const line of files[file]!.split('\n')) {
        if (!line.startsWith('|')) {
          width = 0;
          continue;
        }
        const columns = line.split(/(?<!\\)\|/).length;
        width ||= columns;
        expect(columns, file + ' ' + line).toBe(width);
      }
    }
    expect(
      website.contracts.cli.sections.find(({ heading }) => heading === 'Commands')?.text,
    ).toContain('repair project');
  });

  it('preserves input requirements, defaults and scalar/array constraints', () => {
    const model = normalizeSchemaReference(
      z
        .object({
          quantity: z.number().int().min(1).max(20),
          enabled: z.boolean().default(true),
          alignment: z.enum(['left', 'center', 'right']),
          traits: z.array(z.string().min(1)).max(3).default([]),
          label: z.string().min(2).max(8).optional(),
        })
        .strict(),
      'Instance',
    );
    const text = renderSchemaNotation(model);
    expect(text).toContain('quantity: integer >= 1 <= 20');
    expect(text).toContain('enabled?: boolean = true');
    expect(text).toContain('alignment: "left" | "center" | "right"');
    expect(text).toContain('traits?: (string length >= 1)[] items <= 3 = []');
    expect(text).toContain('label?: string length >= 2 length <= 8');
    expect(text).not.toContain('no extra keys');
  });

  it('keeps intersection precedence and refuses to silently omit new schema keywords', () => {
    const schema = z.intersection(z.union([z.literal('a'), z.literal('b')]), z.string());
    expect(renderSchemaNotation(normalizeSchemaReference(schema, 'Choice'))).toContain(
      '("a" | "b") & string',
    );
    expect(() =>
      normalizeSchemaReference(z.string().meta({ not: { const: 'forbidden' } }), 'Value'),
    ).toThrow(/Unsupported.*not/);
  });

  it('retains constrained record keys, tuples, nullable values and numeric steps', () => {
    const model = normalizeSchemaReference(
      z.object({
        weights: z.record(z.string().regex(/^[a-z]+$/), z.number().gt(0).multipleOf(0.5)),
        point: z.tuple([z.number(), z.number()]),
        choice: z.literal(null),
        caption: z.string().nullable(),
      }),
      'Constraints',
    );
    const text = renderSchemaNotation(model);
    expect(text).toContain('[key: string pattern "^[a-z]+$"]: number > 0 multiple of 0.5');
    expect(text).toContain('point: [number, number] items >= 2 items <= 2');
    expect(text).toContain('choice: null');
    expect(text).toContain('caption: string | null');
    const optionalTuple = normalizeSchemaReference(
      z.tuple([z.number(), z.string().optional()]),
      'Tuple',
    );
    expect(renderSchemaNotation(optionalTuple)).toContain('items >= 1 items <= 2');
  });

  it('publishes surprising quantity semantics and checked examples for agents and the website', () => {
    const files = createNovelTeaCompactReferenceFiles();
    const website = createNovelTeaWebsiteSchemaReference();
    expect(website.documents.map((document) => document.rawSchemaPath)).toEqual(
      Object.keys(schemaSources),
    );
    expect(Object.keys(createNovelTeaRawSchemaFiles())).toEqual(Object.keys(schemaSources));
    const semantics =
      'When false, aggregate creation of quantity N creates N distinct quantity-one Instances rather than rejecting the creation.';
    expect(files['records/interactables.md']).toContain(semantics);
    const interactables = website.documents.find(
      (document) => document.id === 'records/interactables',
    )!;
    expect(
      schemaDocumentationEntries(interactables.model).flatMap(
        (entry) => entry.documentation.notes ?? [],
      ),
    ).toContain(semantics);
    expect(files['project.md']).toContain('quantity: integer >= 1');
    expect(files['project.md']).toContain('```json');
    expect(files['project.md']).toContain('"definition": {');
    expect(files['common.md']).toContain(
      'Location is authoritative semantic membership. Room visual occurrences do not change it; Unplaced Instances still exist.',
    );
    expect(files['common.md']).toContain('### In a Room');
    const traits = website.documents.find((document) => document.id === 'traits')!;
    const traitDocumentation = schemaDocumentationEntries(traits.model).flatMap((entry) => [
      ...(entry.documentation.notes ?? []),
      ...(entry.documentation.constraints ?? []),
    ]);
    expect(traitDocumentation).toContain(
      'When multiple attached Traits provide a Default for the same Property ID, those Defaults must agree exactly.',
    );
    expect(traitDocumentation).toContain(
      'Omitting defaultValue leaves a Property requirement. Reusable configuration may leave that requirement unresolved, but a concrete gameplay owner or Interactable Instance must resolve an effective compatible value before publication.',
    );
    const localization = website.documents.find((document) => document.id === 'localization')!;
    const localizationDocumentation = schemaDocumentationEntries(localization.model).flatMap(
      (entry) => [
        ...(entry.documentation.constraints ?? []),
        ...(entry.documentation.examples ?? []).map((example) => example.title),
      ],
    );
    expect(localizationDocumentation).toContain(
      "Every plural pattern must contain an 'other' case.",
    );
    expect(localizationDocumentation).toContain(
      "Every select pattern must contain an 'other' fallback case.",
    );
    expect(localizationDocumentation).toContain('Plural with nested select fallback');
    for (const [id, examples] of [
      [
        'records/rooms',
        [
          'Inline Canvas with background, camera and Interactable slot',
          'Mount a continuous Stage and select its camera',
          'Bind a scenic door region to a Room Exit',
        ],
      ],
      ['records/stages', ['Shared 3D Stage with two camera poses']],
    ] as const) {
      const document = website.documents.find((entry) => entry.id === id)!;
      const titles = schemaDocumentationEntries(document.model).flatMap((entry) =>
        (entry.documentation.examples ?? []).map((example) => example.title),
      );
      for (const title of examples) {
        expect(files[`${id}.md`]).toContain(title);
        expect(titles).toContain(title);
      }
    }
    expect(createNovelTeaCompactReferenceFiles()).toEqual(files);
  });

  it('retains semantic documentation and validates exact JSON examples against the canonical schema', () => {
    const docs = {
      description: 'A live identity.',
      notes: ['Aggregate creation can produce multiple identities.'],
      constraints: ['Non-stackable Instances have quantity one.'],
      lifecycle: ['Applied at creation.'],
      status: 'Current',
      related: ['Interactable Definition'],
      examples: [
        { title: 'One Instance', value: { quantity: 1 }, source: 'fixtures/instance.json' },
      ],
    };
    const schema = withSchemaDocumentation(
      z.object({ quantity: z.number().int().min(1) }).strict(),
      docs,
    );
    const model = normalizeSchemaReference(schema, 'Instance');
    expect(schemaDocumentationEntries(model)).toEqual([{ path: 'Instance', documentation: docs }]);
    expect(() =>
      normalizeSchemaReference(
        withSchemaDocumentation(schema, {
          examples: [{ title: 'Invalid quantity', value: { quantity: 0 } }],
        }),
        'Instance',
      ),
    ).toThrow(/Invalid quantity/);
    expect(() =>
      normalizeSchemaReference(
        withSchemaDocumentation(z.number(), {
          examples: [{ title: 'Not JSON', value: Infinity }],
        }),
        'Number',
      ),
    ).toThrow(/Not JSON/);
  });

  it('keeps discriminators, shared names and recursive references without flattening', () => {
    const room = z.object({ id: z.string() }).strict().meta({ title: 'RoomRef' });
    const location = z.discriminatedUnion('kind', [
      z.object({ kind: z.literal('unplaced') }).strict(),
      z.object({ kind: z.literal('room'), room }).strict(),
    ]);
    const tree: z.ZodType = z
      .lazy(() => z.object({ children: z.array(tree) }))
      .meta({ title: 'Tree' });
    const model = normalizeSchemaReference(z.object({ location, origin: room, tree }), 'Example');
    const text = renderSchemaNotation(model);
    expect(text).toContain('kind: "unplaced"');
    expect(text).toContain('kind: "room"');
    expect(text).toContain('room: RoomRef');
    expect(text).toContain('origin: RoomRef');
    expect(text.match(/RoomRef =/g)).toHaveLength(1);
    expect(text).toContain('children: Tree[]');
    expect(text.length).toBeLessThan(1000);
    expect(normalizeSchemaReference(z.object({ location, origin: room, tree }), 'Example')).toEqual(
      model,
    );
  });

  it('keeps production references compact, shared, and free of generated implementation names', () => {
    const files = createNovelTeaCompactReferenceFiles();
    const rooms = files['records/rooms.md']!;
    const interactables = files['records/interactables.md']!;
    const common = files['common.md']!;
    const generatedName = /(?:^|\n)(?:\$ref\d*|\w+(?:Variant|Value)\d+) =/;

    for (const [path, text] of Object.entries(files)) {
      if (!path.endsWith('.md')) continue;
      expect(text).not.toMatch(generatedName);
      expect(text).not.toContain('(no extra keys)');
      expect(text).not.toContain('Condition = Condition');
      expect(text).not.toContain('GameplayCommand = GameplayCommand');
    }

    expect(rooms).toContain('condition: Condition');
    expect(rooms).toContain('beforeEnter?: GameplayCommand[] = []');
    expect(rooms).not.toContain('\nCondition =');
    expect(rooms).not.toContain('\nGameplayCommand =');
    expect(common).toContain('\nCondition =');
    expect(common).toContain('\nGameplayCommand =');
    expect(common).toContain('\nEntityId = string pattern');
    expect(common).toContain('\nFlowTarget =');
    expect(common).toContain('\nInteractableLocation =');
    expect(common).toContain('\nLayoutPersistableValue =');
    expect(common).toContain(
      'Location is authoritative semantic membership. Room visual occurrences do not change it; Unplaced Instances still exist.',
    );
    expect(common).toContain('### In a Room');
    expect(common).toContain('"collection": "rooms"');
    expect(rooms.match(/\^\[a-z\]\[a-z0-9\]\*/g) ?? []).toHaveLength(0);

    const definitionLocations = new Map<string, string[]>();
    const sharedDefinitions = new Set(
      [...common.matchAll(/^([A-Za-z_$][A-Za-z0-9_$]*) = /gm)].map((match) => match[1]!),
    );
    for (const [path, text] of Object.entries(files)) {
      if (!Object.hasOwn(schemaSources, path.replace(/\.md$/, '.schema.json'))) continue;
      for (const match of text.matchAll(/^([A-Za-z_$][A-Za-z0-9_$]*) = /gm)) {
        const name = match[1]!;
        definitionLocations.set(name, [...(definitionLocations.get(name) ?? []), path]);
      }

      const notation = [...text.matchAll(/```text\n([\s\S]*?)```/g)]
        .map((match) => match[1]!)
        .join('\n');
      const localDefinitions = new Set(
        [...notation.matchAll(/^([A-Za-z_$][A-Za-z0-9_$]*) = /gm)].map((match) => match[1]!),
      );
      const unquotedNotation = notation.replace(/"(?:\\.|[^"\\])*"/g, '');
      const referencedTypes = new Set(
        [...unquotedNotation.matchAll(/\b[A-Z][A-Za-z0-9_$]*\b(?!\??:)/g)].map((match) => match[0]),
      );
      const unresolved = [...referencedTypes].filter(
        (name) => name !== 'JSON' && !localDefinitions.has(name) && !sharedDefinitions.has(name),
      );
      expect(unresolved, path).toEqual([]);
    }
    expect([...definitionLocations.entries()].filter(([, paths]) => paths.length > 1)).toEqual([]);

    const conditionStart = common.indexOf('\nCondition =');
    const conditionEnd = common.indexOf('\nCursorId =', conditionStart);
    const condition = common.slice(conditionStart, conditionEnd);
    expect(condition).toContain('quantity: integer >= 0 <= 9007199254740991');
    expect(condition).not.toContain('quantity: integer >= -9007199254740991');

    const semantics = interactables.indexOf('## InteractablesRecord.data.stackable');
    const shape = interactables.indexOf('## Shape and constraints');
    expect(semantics).toBeGreaterThanOrEqual(0);
    expect(shape).toBeGreaterThan(semantics);

    const traits = files['traits.md']!;
    expect(traits).toContain(
      'When multiple attached Traits provide a Default for the same Property ID, those Defaults must agree exactly.',
    );
    expect(traits).toContain(
      'a concrete gameplay owner or Interactable Instance must resolve an effective compatible value before publication.',
    );

    for (const text of [rooms, interactables]) {
      expect(text).toContain(
        'Room Features are concrete gameplay identities: defaultProperties must be empty and Property values belong in localProperties.',
      );
      expect(text).toContain(
        'Interactable-definition Features are reusable configuration: localProperties must be empty and Property defaults belong in defaultProperties.',
      );
    }

    const localization = files['localization.md']!;
    expect(localization).toContain("Every plural pattern must contain an 'other' case.");
    expect(localization).toContain("Every select pattern must contain an 'other' fallback case.");
    expect(localization).toContain('### Plural with nested select fallback');
    expect(localization).toContain('MessageId =');
    expect(localization).toContain('MessageArgumentName =');
    expect(localization).toContain('MessageSelectorArgumentName =');
    expect(localization).toContain('LocalizationWorkflowFingerprint =');
    expect(localization).toContain('LocalizationSourceTrackingFingerprint =');
    expect(localization.match(/format uuid/g) ?? []).toHaveLength(1);
    expect(localization.match(/pattern "\^fnv1a:\[0-9a-f\]\{32\}\$"/g) ?? []).toHaveLength(2);
    expect(localization.match(/pattern "\^\[A-Za-z_\]\[A-Za-z0-9_-\]\*\$"/g) ?? []).toHaveLength(2);

    const archetypes = files['records/archetypes.md']!;
    expect(archetypes).toContain('Each overrides key is a JSON Pointer');
    expect(archetypes).toContain('Character /data/initialWorldState');
    expect(archetypes).toContain('### Override inherited Room configuration');

    const scenes = files['records/scenes.md']!;
    expect(scenes).toContain(
      'Scene Event completionDependencies may name only earlier enabled non-comment Events.',
    );
    expect(scenes).toContain('gameplay-effect-batch operations use GameplayCommand shape');
    expect(scenes).toContain('Choice option effects use GameplayCommand shape');

    const dialogues = files['records/dialogues.md']!;
    expect(dialogues).toContain('start and end count displayed graphemes from zero');
    expect(dialogues).toContain('Cues at one start need distinct order values');
    expect(dialogues).toContain('Sequence blocks admit at most one outgoing next edge');

    const verbs = files['records/verbs.md']!;
    expect(verbs).toContain('qualified-pattern selectors require exactly one wildcard');
    expect(verbs).toContain('bindingOrder must contain every declared Verb slot exactly once');
    expect(verbs).toContain('{slot-id}');

    const interactions = files['records/interactions.md']!;
    expect(interactions).toContain('structurally most-specific matching Rule tier');
    expect(interactions).toContain('ambiguity error');

    const layouts = files['records/layouts.md']!;
    expect(layouts).toContain(
      "sourceMode 'file' owns the companion records/layouts/<layout-id>/layout.rml",
    );
    expect(layouts).toContain('records/layouts/<layout-id>/layout.lua');
    expect(layouts).toContain(
      'Layout input defaultValue must match the declared type and nullability.',
    );
    expect(common).toContain('Every State Shape defaultValue must recursively match');
    expect(layouts).toContain('LayoutStateShape');

    const project = files['project.md']!;
    expect(project).toContain('LayoutStateShape');
    expect(project).toContain('worldRasterPolicy?: "capped" | "native" = "capped"');
    expect(project).toContain('width: integer >= 1');
    expect(project).toContain(
      'inclusive range [minimum, maximum] must contain the default scale 1',
    );

    const assets = files['records/assets.md']!;
    expect(assets).toContain('Image Assets require a non-null imageMetadata object.');
    expect(assets).toContain('Every non-image Asset requires imageMetadata to be null.');

    const characters = files['records/characters.md']!;
    expect(characters).toContain(
      'must contain at least one presentation Profile and at least one Expression',
    );
    expect(characters).toContain(
      'presentation Profile must contain at least one layer and at least one pose',
    );

    const materials = files['records/materials.md']!;
    expect(materials).toContain('custom shader override must set at least one');
    expect(materials).toContain('parameter override must set at least one');
    expect(materials).toContain('texture override must set at least one');

    const variables = files['records/variables.md']!;
    expect(variables).toContain('## Minimal YAML source');
    expect(variables).toContain('id: story-flag');
    expect(variables).toContain('nullable?: boolean = false');
    expect(variables).not.toContain('kind: "variable"');
    expect(variables).toContain('value must match the declared type and nullability.');
    expect(variables).toContain('Enum Variables require at least one non-empty enumValues entry');
    expect(variables).toContain(
      'Non-null values must equal one declared entry; null is permitted when nullable is true.',
    );

    const maps = files['records/maps.md']!;
    expect(maps).toContain('two-exit Map Connection must reference reciprocal Room Exits');
  });

  it('keeps every generated raw schema internally resolvable and free of synthetic titles', () => {
    const files = createNovelTeaRawSchemaFiles();
    const conditionQuantityMinimums: number[] = [];

    const resolvePointer = (document: unknown, pointer: string): unknown => {
      if (pointer === '#') return document;
      expect(pointer.startsWith('#/')).toBe(true);
      return pointer
        .slice(2)
        .split('/')
        .reduce<unknown>((value, token) => {
          const key = token.replaceAll('~1', '/').replaceAll('~0', '~');
          expect(value).toBeTypeOf('object');
          expect(value).not.toBeNull();
          expect(Object.hasOwn(value as object, key)).toBe(true);
          return (value as Record<string, unknown>)[key];
        }, document);
    };

    for (const [path, text] of Object.entries(files)) {
      const document = JSON.parse(text) as unknown;
      const visit = (value: unknown): void => {
        if (Array.isArray(value)) {
          value.forEach(visit);
          return;
        }
        if (!value || typeof value !== 'object') return;
        const record = value as Record<string, unknown>;
        if (typeof record.$ref === 'string') resolvePointer(document, record.$ref);
        if (typeof record.title === 'string') {
          expect(record.title, path).not.toMatch(
            /^(?:__schema\d+|\$ref\d+|\w+(?:Variant|Value|Owner|Source|Binding|Ref|Condition|Command)\d+)$/,
          );
          if (record.title === 'Condition') {
            const resolved =
              typeof record.$ref === 'string'
                ? (resolvePointer(document, record.$ref) as Record<string, unknown>)
                : record;
            const structured = Array.isArray(resolved.anyOf)
              ? resolved.anyOf.find((branch) => Array.isArray(branch?.oneOf))
              : resolved;
            const variants = Array.isArray(structured?.oneOf) ? structured.oneOf : [];
            const quantityBranch = variants.find((branch: unknown) => {
              if (!branch || typeof branch !== 'object') return false;
              const properties = (branch as Record<string, unknown>).properties;
              if (!properties || typeof properties !== 'object') return false;
              const kind = (properties as Record<string, unknown>).kind;
              return (
                !!kind &&
                typeof kind === 'object' &&
                (kind as Record<string, unknown>).const === 'inventory-quantity-comparison'
              );
            }) as Record<string, unknown> | undefined;
            const quantity = (quantityBranch?.properties as Record<string, unknown> | undefined)
              ?.quantity as Record<string, unknown> | undefined;
            if (typeof quantity?.minimum === 'number')
              conditionQuantityMinimums.push(quantity.minimum);
          }
        }
        Object.values(record).forEach(visit);
      };
      visit(document);
    }
    expect(conditionQuantityMinimums.length).toBeGreaterThan(0);
    expect(new Set(conditionQuantityMinimums)).toEqual(new Set([0]));
  });

  it('describes YAML source omissions and static references identically in raw and compact output', () => {
    const raw = createNovelTeaRawSchemaFiles();
    const compact = createNovelTeaCompactReferenceFiles();
    const website = createNovelTeaWebsiteSchemaReference();
    const rooms = JSON.parse(raw['records/rooms.schema.json']!) as {
      properties: { data: { properties: Record<string, unknown>; required: string[] } };
    };
    const data = rooms.properties.data;
    expect(data.properties.description).toMatchObject({
      default: { text: '', markup: 'active-text' },
    });
    expect(raw['records/rooms.schema.json']).not.toContain('"TextSource"');
    expect(compact['common.md']).toContain('localized: NamedMessageKey');
    expect(compact['common.md']).not.toContain('source: TextSource');
    expect(compact['records/verbs.md']).toContain('prompt: Select {object}');
    expect(data.required).toContain('stages');
    expect(data.properties).not.toHaveProperty('anchors');
    expect(data.properties).not.toHaveProperty('background');
    expect(data.properties).not.toHaveProperty('presentationSpace');
    expect(data.required).not.toContain('kind');
    expect(data.required).not.toContain('lifecycle');
    expect(data.properties).not.toHaveProperty('kind');
    expect(data.properties.lifecycle).toMatchObject({ default: expect.any(Object) });
    expect(compact['records/rooms.md']).toContain('lifecycle?: {');
    expect(compact['records/rooms.md']).toContain('condition?: Condition = "always"');
    expect(compact['records/rooms.md']).toContain('stage: EntityId');
    expect(compact['records/rooms.md']).toContain('slotClaims?:');
    expect(compact['records/rooms.md']).toContain('interactable: EntityId');
    expect(compact['common.md']).toMatch(/InteractableInstanceRef = (?:EntityId|string)/);

    const variables = JSON.parse(raw['records/variables.schema.json']!) as {
      properties: { data: { properties: Record<string, unknown>; required: string[] } };
    };
    expect(variables.properties.data.properties).not.toHaveProperty('kind');
    const resolved = (value: unknown): Record<string, unknown> => {
      const node = value as Record<string, unknown>;
      if (typeof node.$ref !== 'string') return node;
      return node.$ref
        .slice(2)
        .split('/')
        .reduce<unknown>(
          (parent, key) => (parent as Record<string, unknown>)[key],
          JSON.parse(raw['records/variables.schema.json']!),
        ) as Record<string, unknown>;
    };
    expect(resolved(variables.properties.data.properties.nullable)).toMatchObject({
      default: false,
    });
    expect(resolved(variables.properties.data.properties.scope)).toMatchObject({
      default: 'global',
    });
    expect(variables.properties.data.required).toContain('value');
    expect(variables.properties.data.required).not.toContain('nullable');

    const material = JSON.parse(raw['records/materials.schema.json']!) as {
      properties: { data: { properties: Record<string, unknown> } };
    };
    expect(material.properties.data.properties).not.toHaveProperty('kind');
    const asset = compact['records/assets.md']!;
    expect(asset).toContain('kind: "image"');
    expect(compact['common.md']).toContain('RoomRef = string pattern');
    expect(compact['common.md']).toContain('Condition = "always" | (');
    expect(website.documents.find((item) => item.id === 'records/rooms')?.model).toEqual(
      createNovelTeaSchemaReferenceDocuments().find((item) => item.id === 'records/rooms')?.model,
    );
  });
});
