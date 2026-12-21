import materialRegistry from '../../../../engine/contracts/materials.json';
import stageAttachmentRegistry from '../../../../engine/contracts/stage-node-attachments.json';
import nativeCliHelp from '../../../../tools/editor_tool/native_cli_help.txt?raw';

const cliHelp = nativeCliHelp.replaceAll('\r\n', '\n').trimEnd();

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
  const { materials, 'stage-attachments': stage, cli } = contractReference;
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
      ...stage.attachments.map(
        (rule) =>
          `| ${code(rule.id)} | ${names(rule.fields)} | ${names(rule.spaces)} | ${rule.cardinality} | ${rule.group || '—'} | ${names(rule.conflicts)} | ${names(rule.requires)} | ${rule.billboard ? 'Yes' : 'No'} |`,
      ),
      '',
      ...stage.attachments.flatMap((rule) =>
        rule.pairing ? [`### ${code(rule.id)} overlay pairing`, '', ...json(rule.pairing)] : [],
      ),
      'See the [checked Canvas Stage example](records/stages.md#minimal-yaml-source) for a colored backdrop and text on sibling Nodes.',
      '',
    ].join('\n'),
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
