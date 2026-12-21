import stageControllerApiRegistry from '../../../../engine/contracts/stage-controller-api.json';

interface StageControllerParam {
  readonly name: string;
  readonly type: string;
  readonly optional?: boolean;
}

interface StageControllerLifecycleExport {
  readonly name: string;
  readonly params: readonly StageControllerParam[];
  readonly consumes: boolean;
  readonly description: string;
}

interface StageControllerAuthorityProfile {
  readonly description: string;
  readonly mayYield: boolean;
  readonly queryGroups: readonly string[];
  readonly commandGroups: readonly string[];
  readonly durableHandleMethods: boolean;
  readonly finishAdmitted: boolean;
}

interface StageControllerMethod {
  readonly name: string;
  readonly params: readonly StageControllerParam[];
  readonly returnConvention: string;
  readonly authority: string;
  readonly facet?: string;
  readonly counterpart?: string;
  readonly description: string;
}

interface StageControllerDynamicMember {
  readonly name: string;
  readonly type: string;
  readonly description: string;
}

interface StageControllerHandle {
  readonly luaType: string;
  readonly global?: string;
  readonly description: string;
  readonly methods: readonly StageControllerMethod[];
  readonly dynamicMembers?: readonly StageControllerDynamicMember[];
}

interface StageControllerField {
  readonly name: string;
  readonly type: string;
  readonly presence?: string;
  readonly required?: boolean;
  readonly description: string;
}

interface StageControllerTableDef {
  readonly description: string;
  readonly fields: readonly StageControllerField[];
}

export interface StageControllerApiContract {
  readonly schema: string;
  readonly returnConventions: Readonly<Record<string, string>>;
  readonly execution: {
    readonly description: string;
    readonly coroutines: boolean;
    readonly faultQuarantine: string;
    readonly importIsolation: string;
  };
  readonly budgets: {
    readonly instructionsPerCall: number;
    readonly millisecondsPerCall: number;
    readonly transientNodesPerController: number;
    readonly transientNodesGlobal: number;
    readonly liveModelsPerController: number;
    readonly sfxVoicesPerController: number;
    readonly descriptions: Readonly<Record<string, string>>;
  };
  readonly authority: Readonly<Record<string, StageControllerAuthorityProfile>>;
  readonly lifecycle: {
    readonly dtUnit: string;
    readonly exports: readonly StageControllerLifecycleExport[];
    readonly consumption: string;
  };
  readonly handles: Readonly<Record<string, StageControllerHandle>>;
  readonly events: Readonly<Record<string, StageControllerTableDef>>;
  readonly options: Readonly<Record<string, StageControllerTableDef>>;
}

export const stageControllerApiContract =
  stageControllerApiRegistry as unknown as StageControllerApiContract;

function formatParams(params: readonly StageControllerParam[]): string {
  return params
    .map((param) => `${param.name}${param.optional ? '?' : ''}: ${param.type}`)
    .join(', ');
}

function escapeMarkdownCell(text: string): string {
  return text.replaceAll('|', '\\|');
}

function safeLuaParamName(name: string): string {
  return name.replace(/[^a-zA-Z0-9_]/g, '_');
}

function luaLsType(raw: string): string {
  return raw
    .trim()
    .replaceAll('Vec3', 'StageControllerVec3')
    .replaceAll('Vec2', 'StageControllerVec2')
    .replaceAll('Quaternion', 'StageControllerQuaternion')
    .replaceAll('Rect', 'StageControllerRect');
}

function luaLsReturnType(convention: string): string {
  switch (convention) {
    case 'mutation':
      return 'true|nil, string|nil';
    case 'override_write':
      return 'boolean, string|nil';
    case 'node':
      return 'ControllerNode|nil, string|nil';
    case 'model_node':
      return 'ControllerModelNode|nil, string|nil';
    case 'event':
      return 'boolean|nil';
    default:
      return 'any, string|nil';
  }
}

export function renderStageControllerApiMarkdown(
  contract: StageControllerApiContract = stageControllerApiContract,
): string {
  const code = (value: string) => '`' + value + '`';
  const lines: string[] = [
    '# Stage Controller API Reference',
    '',
    'Generated from `engine/contracts/stage-controller-api.json`. Do not edit by hand.',
    '',
    'See `technical/STAGE_CONTROLLERS.md` for Ambient vs. Activity authority, atomic batch rollback, save/rollback teardown, and resource allowlist rules.',
    '',
    '## Execution {#execution}',
    '',
    contract.execution.description,
    '',
    `- **Coroutines:** ${contract.execution.coroutines ? 'enabled' : 'disabled'}`,
    `- **Import isolation:** ${contract.execution.importIsolation}`,
    `- **Fault quarantine:** ${contract.execution.faultQuarantine}`,
    '',
    '## Return conventions {#return-conventions}',
    '',
    '| Convention | Shape |',
    '| --- | --- |',
    ...Object.entries(contract.returnConventions).map(
      ([name, shape]) => `| ${code(name)} | ${escapeMarkdownCell(code(shape))} |`,
    ),
    '',
    '## Budgets {#budgets}',
    '',
    '| Budget | Value | Description |',
    '| --- | --- | --- |',
    ...Object.entries(contract.budgets)
      .filter(([key]) => key !== 'descriptions')
      .map(([key, value]) => {
        const description = contract.budgets.descriptions[key] ?? '';
        return `| ${code(key)} | ${code(String(value))} | ${escapeMarkdownCell(description)} |`;
      }),
    '',
    '## Authority profiles {#authority}',
    '',
    '| Profile | Yield? | Durable handle methods? | `finish`/`cancel`? | Query groups | Command groups | Description |',
    '| --- | --- | --- | --- | --- | --- | --- |',
    ...Object.entries(contract.authority).map(([name, profile]) => {
      const commands = profile.commandGroups.length ? profile.commandGroups.join(', ') : '—';
      return `| ${code(name)} | ${profile.mayYield ? 'Yes' : 'No'} | ${profile.durableHandleMethods ? 'Yes' : 'No'} | ${profile.finishAdmitted ? 'Yes' : 'No'} | ${profile.queryGroups.join(', ')} | ${commands} | ${escapeMarkdownCell(profile.description)} |`;
    }),
    '',
    '## Lifecycle exports {#lifecycle}',
    '',
    `Delta time unit: ${code(contract.lifecycle.dtUnit)}. ${contract.lifecycle.consumption}`,
    '',
    '| Export | Consumes? | Description |',
    '| --- | --- | --- |',
    ...contract.lifecycle.exports.map(
      (item) =>
        `| ${code(`${item.name}(${formatParams(item.params)})`)} | ${item.consumes ? 'Yes' : 'No'} | ${escapeMarkdownCell(item.description)} |`,
    ),
    '',
    '## Handles {#handles}',
    '',
    ...Object.entries(contract.handles).flatMap(([handleKey, handle]) => {
      const block = [`### ${code(handle.luaType)} {#handle-${handleKey}}`, '', handle.description];
      if (handle.global) block.push('', `Callback global: ${code(handle.global)}.`);
      block.push('');
      if (handle.dynamicMembers?.length) {
        block.push('| Member | Type | Description |', '| --- | --- | --- |');
        for (const member of handle.dynamicMembers) {
          block.push(
            `| ${code(member.name)} | ${escapeMarkdownCell(code(member.type))} | ${escapeMarkdownCell(member.description)} |`,
          );
        }
        block.push('');
      }
      block.push(
        '| Method | Return convention | Authority | Description |',
        '| --- | --- | --- | --- |',
      );
      for (const method of handle.methods) {
        const counterpart = method.counterpart ? ` Durable counterpart of ${code(method.counterpart)}.` : '';
        const facet = method.facet ? ` Facet: ${code(method.facet)}.` : '';
        block.push(
          `| ${escapeMarkdownCell(code(`:${method.name}(${formatParams(method.params)})`))} | ${code(method.returnConvention)} | ${code(method.authority)} | ${escapeMarkdownCell(method.description + facet + counterpart)} |`,
        );
      }
      block.push('');
      return block;
    }),
    '## Events {#events}',
    '',
    ...Object.entries(contract.events).flatMap(([eventName, eventDef]) => [
      `### ${code(eventName)} {#event-${eventName}}`,
      '',
      eventDef.description,
      '',
      '| Field | Type | Presence | Description |',
      '| --- | --- | --- | --- |',
      ...eventDef.fields.map(
        (field) =>
          `| ${code(field.name)} | ${escapeMarkdownCell(code(field.type))} | ${code(field.presence ?? 'always')} | ${escapeMarkdownCell(field.description)} |`,
      ),
      '',
    ]),
    '## Option tables {#options}',
    '',
    ...Object.entries(contract.options).flatMap(([optionName, optionDef]) => [
      `### ${code(optionName)} {#option-${optionName}}`,
      '',
      optionDef.description,
      '',
      '| Field | Type | Required? | Description |',
      '| --- | --- | --- | --- |',
      ...optionDef.fields.map(
        (field) =>
          `| ${code(field.name)} | ${escapeMarkdownCell(code(field.type))} | ${field.required ? 'Yes' : 'No'} | ${escapeMarkdownCell(field.description)} |`,
      ),
      '',
    ]),
  ];
  return lines.join('\n');
}

export function renderStageControllerApiStubs(
  contract: StageControllerApiContract = stageControllerApiContract,
): string {
  const lines: string[] = [
    '-- Stage Controller API (generated from engine/contracts/stage-controller-api.json)',
    '',
    '---@class StageControllerVec2',
    '---@field x number',
    '---@field y number',
    '',
    '---@class StageControllerVec3',
    '---@field x number',
    '---@field y number',
    '---@field z number',
    '',
    '---@class StageControllerQuaternion',
    '---@field x number',
    '---@field y number',
    '---@field z number',
    '---@field w number',
    '',
    '---@class StageControllerRect',
    '---@field x number',
    '---@field y number',
    '---@field width number',
    '---@field height number',
    '',
  ];

  for (const [eventName, eventDef] of Object.entries(contract.events)) {
    lines.push(`---@class ${eventName}`);
    lines.push(`--- ${eventDef.description}`);
    for (const field of eventDef.fields) {
      const suffix = field.presence === 'always' ? '' : '?';
      lines.push(`---@field ${field.name}${suffix} ${luaLsType(field.type)} ${field.description}`);
    }
    lines.push('');
  }

  for (const [optionName, optionDef] of Object.entries(contract.options)) {
    lines.push(`---@class ${optionName}`);
    lines.push(`--- ${optionDef.description}`);
    for (const field of optionDef.fields) {
      const suffix = field.required ? '' : '?';
      lines.push(`---@field ${field.name}${suffix} ${luaLsType(field.type)} ${field.description}`);
    }
    lines.push('');
  }

  for (const handle of Object.values(contract.handles)) {
    lines.push(`---@class ${handle.luaType}`);
    lines.push(`--- ${handle.description}`);
    for (const member of handle.dynamicMembers ?? []) {
      lines.push(`---@field ${member.name} ${luaLsType(member.type)} ${member.description}`);
    }
    lines.push(`local ${handle.luaType} = {}`);
    for (const method of handle.methods) {
      lines.push(`--- ${method.description}`);
      if (method.authority !== 'any') {
        lines.push(`--- Authority: ${method.authority}`);
      }
      for (const param of method.params) {
        const pName = safeLuaParamName(param.name);
        lines.push(`---@param ${pName}${param.optional ? '?' : ''} ${luaLsType(param.type)}`);
      }
      const convention = contract.returnConventions[method.returnConvention];
      if (convention) lines.push(`--- Returns: ${convention}`);
      lines.push(`---@return ${luaLsReturnType(method.returnConvention)}`);
      const paramList = method.params.map((param) => safeLuaParamName(param.name)).join(', ');
      lines.push(`function ${handle.luaType}:${method.name}(${paramList}) end`);
    }
    lines.push('');
  }

  lines.push('---@class StageControllerModule');
  lines.push('--- Optional lifecycle and input callbacks exported by a Stage Controller module.');
  for (const item of contract.lifecycle.exports) {
    const params = item.params
      .map(
        (param) =>
          `${safeLuaParamName(param.name)}${param.optional ? '?' : ''}: ${luaLsType(param.type)}`,
      )
      .join(', ');
    const ret = item.consumes ? ': boolean|nil' : '';
    lines.push(`---@field ${item.name}? fun(${params})${ret} ${item.description}`);
  }
  lines.push('');

  return lines.join('\n');
}
