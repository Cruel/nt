import './native-schema/register-typescript.mjs';
import { mkdir, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import path from 'node:path';

const { generateNativeContracts, canonicalJson } = await import('./native-schema/generate.ts');
const { nativeSchemaSources } = await import('./native-schema/sources.ts');
const { runtimeUserSettingsWireSchema } =
  await import('../src/shared/project-schema/runtime-user-settings.ts');
const { sparseRecordYamlSourceDefaults } =
  await import('../src/shared/project-workspace/sparse-record-yaml-source.ts');
const { encodeSparseRecordYaml } =
  await import('../src/shared/project-workspace/sparse-record-yaml-source.ts');
const { encodeLayoutYaml } = await import('../src/shared/project-workspace/layout-yaml-source.ts');
const { encodeVariableYaml } =
  await import('../src/shared/project-workspace/variable-yaml-source.ts');
const { createAuthoringProject } =
  await import('../src/shared/project-schema/authoring-project.ts');
const { encodeNativeCreationTemplate } =
  await import('./native-schema/project-creation-template.ts');
const { NOVELTEA_PROJECT_AGENTS_BOOTSTRAP, NOVELTEA_LOCAL_STATE_GITIGNORE_RULE } =
  await import('../src/shared/project-workspace/agent-bootstrap.ts');
const nativeCreateTemplate = createAuthoringProject({
  id: 'noveltea-native-create-template',
  name: 'NovelTea Native Creation Template',
});
const { layoutDataSchema } = await import('../src/shared/project-schema/authoring-layouts.ts');
const { authoringCollectionKeys, authoringCollectionMetadata } =
  await import('../src/shared/project-schema/authoring-collections.ts');
const defaultData = Object.fromEntries(
  await Promise.all(
    [
      ['archetypes', 'authoring-archetypes.ts', 'defaultArchetypeData'],
      ['characters', 'authoring-characters.ts', 'defaultCharacterData'],
      ['dialogues', 'authoring-dialogues.ts', 'defaultDialogueData'],
      ['interactables', 'authoring-interactables.ts', 'defaultInteractableData'],
      ['interactions', 'authoring-interactions.ts', 'defaultInteractionData'],
      ['layouts', 'authoring-layouts.ts', 'defaultLayoutData'],
      ['maps', 'authoring-maps.ts', 'defaultMapData'],
      ['materials', 'authoring-materials.ts', 'defaultMaterialData'],
      ['motion-tracks', 'authoring-motion-tracks.ts', 'defaultMotionTrackData'],
      ['rooms', 'authoring-rooms.ts', 'defaultRoomData'],
      ['stages', 'authoring-spatial.ts', 'defaultStageData'],
      ['compositions', 'authoring-spatial.ts', 'defaultCompositionData'],
      ['scenes', 'authoring-scenes.ts', 'defaultSceneData'],
      ['scripts', 'authoring-script-modules.ts', 'defaultScriptModuleData'],
      ['tests', 'authoring-tests.ts', 'defaultTestData'],
      ['variables', 'authoring-variables.ts', 'defaultVariableData'],
      ['verbs', 'authoring-verbs.ts', 'defaultVerbData'],
    ].map(async ([family, source, named]) => {
      const module = await import(`../src/shared/project-schema/${source}`);
      return [family, module[named]];
    }),
  ),
);
const canonicalEntitySources = Object.fromEntries(
  Object.entries(defaultData)
    .concat([
      [
        'animations',
        () => ({
          kind: 'animation',
          canvas: { width: 256, height: 256 },
          defaultMotionId: 'default',
          motions: [{ id: 'default', kind: 'sprite-sequence', frames: [], markers: [] }],
        }),
      ],
    ])
    .map(([family, makeData]) => {
      const record = {
        id: 'nt-template-id',
        label: 'NovelTeaTemplateLabel',
        data: makeData(
          ['archetypes', 'variables', 'stages', 'compositions'].includes(family)
            ? undefined
            : family === 'scripts'
              ? 'nt-template-id'
              : 'NovelTeaTemplateLabel',
        ),
      };
      if (['characters', 'rooms', 'interactables'].includes(family)) {
        record.archetype = null;
        record.archetypeOverrides = {};
        record.traits = [];
        if (family === 'interactables') record.defaultProperties = [];
        else record.localProperties = [];
      }
      const companions = {};
      if (family === 'layouts') {
        for (const channel of ['rml', 'rcss', 'lua']) {
          if (record.data[channel].sourceMode !== 'inline') continue;
          companions[`layout.${channel}`] = record.data[channel].sourceText;
          record.data[channel] = { sourceMode: 'file' };
        }
      }
      const source =
        family === 'variables'
          ? encodeVariableYaml(record)
          : family === 'layouts'
            ? encodeLayoutYaml(record)
            : encodeSparseRecordYaml(family, record);
      return [
        family,
        { labelPrefix: authoringCollectionMetadata[family].singularLabel, source, companions },
      ];
    }),
);
// Assets use their own import/creation path. All other record collections
// must support native structural entity operations.
const missingEntitySources = authoringCollectionKeys.filter(
  (family) => family !== 'assets' && !Object.hasOwn(canonicalEntitySources, family),
);
if (missingEntitySources.length)
  throw new Error(`Missing native entity source templates: ${missingEntitySources.join(', ')}`);
const { testSourceStepPayloads, testSourceExpectationPayloads, testSourceValueExpectations } =
  await import('../src/shared/project-schema/test-source-intent.ts');
const { defaultArchetypeConfiguration } =
  await import('../src/shared/project-schema/authoring-archetypes.ts');
const { materialContractRegistry } =
  await import('../src/shared/project-schema/material-contract-registry.generated.ts');
const { nativeStructuralReferenceRules } =
  await import('./native-schema/structural-reference-rules.ts');
const { resolveAssetMemoryPolicy } =
  await import('../src/shared/project-schema/platform-export-contracts.ts');
const unicodeLowercase = {};
const casedRanges = [];
const caseIgnorableRanges = [];
const appendUnicodeRange = (ranges, point) => {
  const last = ranges.at(-1);
  if (last && last[1] === point - 1) last[1] = point;
  else ranges.push([point, point]);
};
const cased = /\p{Cased}/u;
const caseIgnorable = /\p{Case_Ignorable}/u;
for (let point = 0; point <= 0x10ffff; point += 1) {
  const source = String.fromCodePoint(point);
  if (cased.test(source)) {
    appendUnicodeRange(casedRanges, point);
    // Only cased code points have a lowercase mapping; avoid a million
    // locale conversions for code points that cannot participate in casing.
    const lower = source.toLocaleLowerCase('en-US');
    if (source !== lower) unicodeLowercase[point] = lower;
  }
  if (caseIgnorable.test(source)) appendUnicodeRange(caseIgnorableRanges, point);
}
const scopedExportValidation = {
  memoryDefaults: Object.fromEntries(
    ['linux', 'android', 'web'].map((target) => [
      target,
      Object.fromEntries(
        ['low', 'balanced', 'high'].map((preset) => [
          preset,
          resolveAssetMemoryPolicy(target, { kind: 'builtin', preset }),
        ]),
      ),
    ]),
  ),
  unicodeLowercase,
  casedRanges,
  caseIgnorableRanges,
};
const contracts = generateNativeContracts(nativeSchemaSources);
// Projection is keyed by schema node, not by field name. A resource value with
// a polymorphic collection enum deliberately has no single-target entry.
function unwrapProjectionNode(id) {
  for (;;) {
    const node = contracts.nodes[id];
    if (['lazy', 'optional', 'nullable', 'default'].includes(node.type)) id = node.children.inner;
    else if (node.type === 'pipe') id = node.children.in;
    else return node;
  }
}
const singleTargetReferences = Object.fromEntries(
  Object.entries(contracts.nodes).flatMap(([id, node]) => {
    if (node.type !== 'object' || !node.children.$ref) return [];
    if (Object.keys(node.children).some((key) => !['$ref', '$catchall'].includes(key))) return [];
    const ref = unwrapProjectionNode(node.children.$ref);
    if (ref.type !== 'object') return [];
    for (const key of ['collection', 'registry']) {
      if (!ref.children[key]) continue;
      const target = unwrapProjectionNode(ref.children[key]);
      if (
        target.type === 'literal' &&
        target.values.length === 1 &&
        typeof target.values[0] === 'string'
      )
        return [[id, { key, target: target.values[0] }]];
    }
    return [];
  }),
);
// Restrict text-only walks of sparse records to schema branches that can reach
// TextContent, including recursive commands and Stage Nodes.
const textContentNodes = new Set([contracts.roots.TextContent, contracts.roots.StageTextContent]);
const parents = new Map();
for (const [id, node] of Object.entries(contracts.nodes)) {
  for (const child of Object.values(node.children)) {
    if (!parents.has(child)) parents.set(child, []);
    parents.get(child).push(id);
  }
}
for (const id of textContentNodes)
  for (const parent of parents.get(id) ?? []) textContentNodes.add(parent);
const outputIndex = process.argv.indexOf('--output');
if (outputIndex !== -1 && !process.argv[outputIndex + 1])
  throw new Error('--output requires a directory');
const root =
  outputIndex === -1
    ? fileURLToPath(new URL('../../build/native-schema/generated/', import.meta.url))
    : path.resolve(process.argv[outputIndex + 1]);
const files = new Map([
  ['runtime-user-settings.schema.json', canonicalJson(runtimeUserSettingsWireSchema)],
  [
    'contracts.json',
    canonicalJson({
      schema: 'noveltea.native-authoring-contracts',
      ...contracts,
      singleTargetReferences,
      textContentNodes: Object.fromEntries([...textContentNodes].map((id) => [id, true])),
      sourceDefaults: {
        assets: sparseRecordYamlSourceDefaults('assets'),
        scripts: sparseRecordYamlSourceDefaults('scripts'),
        rooms: sparseRecordYamlSourceDefaults('rooms'),
        stages: sparseRecordYamlSourceDefaults('stages'),
        compositions: sparseRecordYamlSourceDefaults('compositions'),
        'motion-tracks': sparseRecordYamlSourceDefaults('motion-tracks'),
        maps: sparseRecordYamlSourceDefaults('maps'),
        characters: sparseRecordYamlSourceDefaults('characters'),
        archetypes: sparseRecordYamlSourceDefaults('archetypes'),
        animations: sparseRecordYamlSourceDefaults('animations'),
        materials: sparseRecordYamlSourceDefaults('materials'),
        interactables: sparseRecordYamlSourceDefaults('interactables'),
        verbs: sparseRecordYamlSourceDefaults('verbs'),
        interactions: sparseRecordYamlSourceDefaults('interactions'),
        dialogues: sparseRecordYamlSourceDefaults('dialogues'),
        scenes: sparseRecordYamlSourceDefaults('scenes'),
        tests: sparseRecordYamlSourceDefaults('tests'),
        layouts: Object.fromEntries(
          Object.entries(layoutDataSchema.parse({}))
            .filter(([key]) => !['rml', 'rcss', 'lua'].includes(key))
            .map(([key, value]) => [`data.${key}`, value]),
        ),
        variables: { 'data.nullable': false, 'data.scope': 'global' },
        'project.yaml': sparseRecordYamlSourceDefaults('project.yaml'),
        'typography.yaml': sparseRecordYamlSourceDefaults('typography.yaml'),
        'i18n/assets/*.yaml': sparseRecordYamlSourceDefaults('i18n/assets/*.yaml'),
        'i18n/project.yaml': { sourceLocaleLock: null },
        'editor.yaml': {
          'chapters.records': {},
          'chapters.assignments': {},
          'tags.records': {},
          'recordMetadata.*.*.tags': [],
          'recordMetadata.*': {},
        },
      },
      projectCreationFiles: {
        ...encodeNativeCreationTemplate(nativeCreateTemplate),
        'AGENTS.md': NOVELTEA_PROJECT_AGENTS_BOOTSTRAP,
        '.gitignore': `${NOVELTEA_LOCAL_STATE_GITIGNORE_RULE}\n`,
      },
      entityRecordSources: canonicalEntitySources,
      scopedExportValidation,
      structuralReferenceRules: nativeStructuralReferenceRules,
      testSourceIntent: {
        steps: testSourceStepPayloads,
        expectations: testSourceExpectationPayloads,
        valueTypes: testSourceValueExpectations,
      },
      archetypeTemplates: Object.fromEntries(
        ['room', 'character', 'interactable'].map((kind) => [
          kind,
          defaultArchetypeConfiguration(kind),
        ]),
      ),
      materialPresets: Object.fromEntries(
        materialContractRegistry.presets.map((preset) => [
          preset.id,
          {
            role: preset.role,
            hotspotImage: preset.capabilities.samplers.s_hotspotImage ?? null,
            hotspotMask: preset.capabilities.samplers.s_hotspotMask ?? null,
          },
        ]),
      ),
    }),
  ],
  [
    'operations.hpp',
    [
      '// Generated by editor/scripts/generate-native-schema.mjs. Do not edit.',
      '// clang-format off',
      '#pragma once',
      '#include <array>',
      '#include <string_view>',
      'namespace noveltea::authoring::generated {',
      'struct Operation { std::string_view id; std::string_view kind; };',
      `inline constexpr std::array<Operation, ${contracts.operations.length}> operations{{`,
      ...contracts.operations.map(({ id, kind }) => `  {"${id}", "${kind}"},`),
      '}};',
      '}',
      '// clang-format on',
      '',
    ].join('\n'),
  ],
]);
let stale = false;
await mkdir(root, { recursive: true });
// Regeneration replaces the retired, disposable C++ type artifact in existing build trees.
// Check-only mode still rejects unexpected artifacts and never modifies the output.
if (!process.argv.includes('--check'))
  await rm(path.join(root, 'project_types.hpp'), { force: true });
for (const [name, content] of files) {
  const target = path.join(root, name);
  if (process.argv.includes('--check')) {
    if ((await readFile(target, 'utf8').catch(() => '')) !== content) {
      console.error(`Stale native schema artifact: ${target}`);
      stale = true;
    }
  } else if ((await readFile(target, 'utf8').catch(() => null)) !== content) {
    await writeFile(target, content);
  }
}
for (const name of await readdir(root))
  if (!files.has(name)) {
    console.error(`Unexpected generated artifact: ${name}`);
    stale = true;
  }
if (stale) process.exitCode = 1;
else
  console.log(
    `Native contracts: ${Object.keys(contracts.roots).length} roots, ${Object.keys(contracts.nodes).length} nodes, ${contracts.operations.length} operations.`,
  );
