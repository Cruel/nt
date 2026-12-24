import { markdownRow } from './markdown-table';
import materialRegistry from '../../../../engine/contracts/materials.json';
import rmluiDataModelRegistry from '../../../../engine/contracts/rmlui-data-model.json';
import stageAttachmentRegistry from '../../../../engine/contracts/stage-node-attachments.json';
import nativeCliHelp from '../../../../tools/editor_tool/native_cli_help.txt?raw';
import { luaApiContract, renderLuaApiMarkdown } from './lua-api-reference';
import {
  renderStageControllerApiMarkdown,
  stageControllerApiContract,
} from './stage-controller-api-reference';

const cliHelp = nativeCliHelp.replaceAll('\r\n', '\n').trimEnd();

interface RmlUiContractField {
  readonly kind: string;
  readonly type?: string;
  readonly ref?: string;
  readonly enum?: readonly (string | number)[];
  readonly items?: {
    readonly kind: string;
    readonly type?: string;
    readonly ref?: string;
  };
  readonly fields?: Readonly<Record<string, RmlUiContractField>>;
  readonly description?: string;
}

function formatRmlUiFieldType(field: RmlUiContractField): string {
  if (field.kind === 'scalar') {
    if (field.enum?.length) return field.enum.map((value) => JSON.stringify(value)).join(' | ');
    return field.type ?? 'scalar';
  }
  if (field.kind === 'object') return field.ref ?? 'object';
  if (field.kind === 'dynamic-object') return 'object (dynamic)';
  if (field.kind === 'array' && field.items) {
    return `${field.items.kind === 'scalar' ? field.items.type : field.items.ref}[]`;
  }
  return field.kind;
}

export const contractReference = {
  materials: {
    title: 'Material contracts',
    roles: materialRegistry.roles,
    presets: materialRegistry.presets.map(
      ({ id, label, role, defaultParameters, capabilities }) => ({
        id,
        label,
        role,
        parameters: defaultParameters,
        samplers: capabilities.samplers,
      }),
    ),
  },
  'stage-attachments': {
    title: 'Stage Node attachment contracts',
    ...stageAttachmentRegistry,
  },
  'rmlui-data-model': {
    title: 'RmlUi noveltea data model',
    ...rmluiDataModelRegistry,
  },
  'lua-api': {
    title: 'Runtime Lua API',
    ...luaApiContract,
  },
  'stage-controller-api': {
    title: 'Stage Controller API',
    ...stageControllerApiContract,
  },
  cli: {
    title: 'NovelTea CLI',
    help: cliHelp,
    sections: cliHelp
      .split('\n\n')
      .slice(1)
      .map((block) => {
        const [heading, ...lines] = block.split('\n');
        return { heading: heading!.replace(/:$/, ''), text: lines.join('\n') };
      }),
  },
} as const;

export function renderContractReferences(): Readonly<Record<string, string>> {
  const {
    materials,
    'stage-attachments': stage,
    'rmlui-data-model': rmlui,
    'lua-api': luaApi,
    'stage-controller-api': stageControllerApi,
    cli,
  } = contractReference;
  const code = (value: string) => '`' + value + '`';
  const names = (values: readonly string[]) => values.map(code).join(', ') || '—';
  const json = (value: unknown) => ['```json', JSON.stringify(value, null, 2), '```', ''];

  return {
    'materials.md': [
      `# ${materials.title}`,
      '',
      'Generated from the engine Material registry.',
      '',
      '## Shader roles and reserved renderer inputs',
      '',
      ...materials.roles.flatMap((role) => [
        `### ${code(role.id)}`,
        '',
        ...json(role.reservedInterface),
      ]),
      '## Built-in presets',
      '',
      ...materials.presets.flatMap((preset) => [
        `### ${code(preset.id)}`,
        '',
        `${preset.label} (${code(preset.role)})`,
        '',
        'Parameters with their types and defaults, and the preset’s sampler policies.',
        '',
        ...json({ parameters: preset.parameters, samplers: preset.samplers }),
      ]),
    ].join('\n'),
    'stage-attachments.md': [
      `# ${stage.title}`,
      '',
      'Generated from the engine Stage Node attachment registry.',
      '',
      '## Coordinate spaces and billboards',
      '',
      ...Object.entries(stage.spaceRules).map(
        ([space, rule]) =>
          `- ${code(space)} ${rule.billboard ? 'supports' : 'disallows'} billboards.`,
      ),
      '',
      '## Attachment rules',
      '',
      'Choose at most one attachment in each exclusivity group. Explicit conflicts apply in both directions.',
      '',
      '| Attachment | YAML fields | Spaces | Cardinality | Group | Conflicts | Requires | Billboard |',
      '| --- | --- | --- | --- | --- | --- | --- | --- |',
      ...stage.attachments.map((rule) =>
        markdownRow(
          code(rule.id),
          names(rule.fields),
          names(rule.spaces),
          rule.cardinality,
          rule.group || '—',
          names(rule.conflicts),
          rule.requiresAny ? `Any of ${names(rule.requiresAny)}` : names(rule.requires),
          rule.billboard ? 'Yes' : 'No',
        ),
      ),
      '',
      ...stage.attachments.flatMap((rule) =>
        rule.pairing ? [`### ${code(rule.id)} overlay pairing`, '', ...json(rule.pairing)] : [],
      ),
      ...stage.attachments.flatMap((rule) =>
        rule.blendModes ? [`### ${code(rule.id)} Blend Modes`, '', ...json(rule.blendModes)] : [],
      ),
      ...stage.attachments.flatMap((rule) =>
        rule.childClip
          ? [
              `### ${code(rule.id)} child clip`,
              '',
              'A clip on its own needs no drawable or flattened group.',
              '',
              ...json({ ...rule.childClip, maximumLocalEdge: rule.maximumLocalEdge }),
            ]
          : [],
      ),
      'See the [checked Canvas Stage example](records/stages.md#minimal-yaml-source) for a colored backdrop and text on sibling Nodes.',
      '',
    ].join('\n'),
    'rmlui-data-model.md': [
      `# ${rmlui.title}`,
      '',
      'Generated from `engine/contracts/rmlui-data-model.json`. Do not edit by hand.',
      '',
      'Every RuntimeUI-owned RmlUi context exposes a read-only model named `noveltea`. Opt in with `data-model="noveltea"`.',
      '',
      '## `data-rml` allowlist',
      '',
      ...rmlui.dataRmlAllowlist.map((path) => `- ${code(path)}`),
      '',
      '## Model roots',
      '',
      '| Root | Type | Visibility | Description |',
      '| --- | --- | --- | --- |',
      ...Object.entries(rmlui.roots).map(([name, root]) =>
        markdownRow(
          code(name),
          code(formatRmlUiFieldType(root as RmlUiContractField)),
          root.visibility,
          root.description,
        ),
      ),
      '',
      ...((rmlui.roots.profile as unknown as RmlUiContractField).fields
        ? [
            '### `profile` fields',
            '',
            '| Field | Type | Description |',
            '| --- | --- | --- |',
            ...Object.entries((rmlui.roots.profile as unknown as RmlUiContractField).fields!).map(
              ([name, field]) =>
                markdownRow(
                  code(`profile.${name}`),
                  code(formatRmlUiFieldType(field)),
                  field.description ?? '',
                ),
            ),
            '',
          ]
        : []),
      '## Projection types',
      '',
      ...Object.entries(rmlui.types).flatMap(([typeName, typeDef]) => [
        `### ${code(typeName)}`,
        '',
        typeDef.description,
        '',
        '| Field | Type | Description |',
        '| --- | --- | --- |',
        ...Object.entries(typeDef.fields as Readonly<Record<string, RmlUiContractField>>).map(
          ([fieldName, field]) =>
            markdownRow(
              code(fieldName),
              code(formatRmlUiFieldType(field)),
              field.description ?? '',
            ),
        ),
        '',
      ]),
      '## Callbacks',
      '',
      '| Callback | Domain | Description | Prerequisites / Disallowed contexts |',
      '| --- | --- | --- | --- |',
      ...rmlui.callbacks.map((cb) => {
        const sig = `${cb.name}(${cb.arguments
          .map((arg) => {
            const optional = 'optional' in arg && arg.optional ? '?' : '';
            const domain =
              'enum' in arg && arg.enum
                ? arg.enum.map((value) => JSON.stringify(value)).join(' | ')
                : arg.type;
            return `${arg.name}${optional}: ${domain}`;
          })
          .join(', ')})`;
        return markdownRow(
          code(sig),
          cb.domain,
          cb.description,
          `${cb.prerequisites} Disallowed: ${cb.disallowedContexts}`,
        );
      }),
      '',
      '## Custom components',
      '',
      ...rmlui.components.flatMap((component) => [
        `### ${code(`<${component.tag}>`)}`,
        '',
        component.description,
        '',
        ...(component.attributes.length
          ? [
              '| Attribute | Visibility | Description |',
              '| --- | --- | --- |',
              ...component.attributes.map((attr) =>
                markdownRow(
                  code(attr.name),
                  'internal' in attr && attr.internal ? 'internal' : 'public',
                  attr.description,
                ),
              ),
              '',
            ]
          : []),
        ...component.rules.map((rule) => `- ${rule}`),
        '',
      ]),
      '## Internal bindings',
      '',
      '| Name | Kind | Description |',
      '| --- | --- | --- |',
      ...rmlui.internalBindings.map((binding) =>
        markdownRow(code(binding.name), binding.kind, binding.description),
      ),
      '',
    ].join('\n'),
    'lua-api.md': renderLuaApiMarkdown(luaApi),
    'stage-controller-api.md': renderStageControllerApiMarkdown(stageControllerApi),
    'cli.md': [
      `# ${cli.title}`,
      '',
      'Generated from the native CLI help.',
      '',
      '```text',
      cli.help,
      '```',
      '',
    ].join('\n'),
  };
}
