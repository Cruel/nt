import { markdownRow } from './markdown-table';
import luaApiRegistry from '../../../../engine/contracts/lua-api.json';

interface LuaApiParam {
  readonly name: string;
  readonly type: string;
  readonly optional?: boolean;
}

interface LuaApiReturn {
  readonly name: string;
  readonly type: string;
}

export interface LuaApiSymbol {
  readonly name: string;
  readonly kind: string;
  readonly vm: string;
  readonly binding: string;
  readonly access: string;
  readonly capabilityGroup?: string;
  readonly yields: boolean;
  readonly returnConvention: string;
  readonly params: readonly LuaApiParam[];
  readonly returns: readonly LuaApiReturn[];
  readonly profiles: readonly string[];
  readonly aliases?: readonly string[];
  readonly notes?: string;
  readonly description: string;
}

interface LuaApiNamespace {
  readonly title: string;
  readonly table: string;
  readonly vm: string;
  readonly description: string;
  readonly symbols: readonly LuaApiSymbol[];
}

interface LuaApiProfile {
  readonly visibility: string;
  readonly mayYield: boolean;
  readonly admitsRoomCompositionDraft: boolean;
  readonly queryGroups: readonly string[];
  readonly commandGroups: readonly string[];
  readonly profileCommandLease?: boolean;
  readonly notes: string;
}

interface LuaApiMethod {
  readonly name: string;
  readonly params: readonly LuaApiParam[];
  readonly returnConvention: string;
  readonly description: string;
}

interface LuaApiType {
  readonly description: string;
  readonly fields: Readonly<
    Record<
      string,
      { readonly type: string; readonly optional?: boolean; readonly description: string }
    >
  >;
  readonly methods: readonly LuaApiMethod[];
}

interface LuaApiInternalHelper {
  readonly name: string;
  readonly aliases?: readonly string[];
  readonly kind: string;
  readonly vm: string;
  readonly reason: string;
}

export interface LuaApiContract {
  readonly schema: string;
  readonly returnConventions: Readonly<Record<string, string>>;
  readonly profiles: Readonly<Record<string, LuaApiProfile>>;
  readonly types: Readonly<Record<string, LuaApiType>>;
  readonly namespaces: Readonly<Record<string, LuaApiNamespace>>;
  readonly internalHelpers: readonly LuaApiInternalHelper[];
}

export const luaApiContract = luaApiRegistry as unknown as LuaApiContract;

function formatParams(params: readonly LuaApiParam[]): string {
  return params
    .map((param) => `${param.name}${param.optional ? '?' : ''}: ${param.type}`)
    .join(', ');
}

function formatSignature(symbol: LuaApiSymbol): string {
  if (symbol.kind === 'field') return symbol.name;
  return `${symbol.name}(${formatParams(symbol.params)})`;
}

function luaLsType(raw: string): string {
  const trimmed = raw.trim();
  if (
    trimmed === 'integer' ||
    trimmed === 'number' ||
    trimmed === 'boolean' ||
    trimmed === 'string' ||
    trimmed === 'any' ||
    trimmed === 'nil' ||
    trimmed === 'userdata' ||
    trimmed === 'table'
  ) {
    return trimmed;
  }
  if (trimmed.includes('->')) return trimmed;
  return trimmed
    .replaceAll('osdateparam', 'table')
    .replaceAll('osdate', 'table')
    .replaceAll('RuntimeScalar', 'string|number|boolean|nil')
    .replaceAll('MessageRef', 'userdata')
    .replaceAll('InteractableLocation', 'table')
    .replaceAll('CharacterLocation', 'table')
    .replaceAll('QuantityMutation', 'table')
    .replaceAll('DefinitionSummary', 'table')
    .replaceAll('ShellState', 'table');
}

function safeLuaParamName(name: string): string {
  if (name === '...') return '...';
  return name.replace(/[^a-zA-Z0-9_]/g, '_');
}

function compareCodePoints(left: string, right: string): number {
  return left < right ? -1 : left > right ? 1 : 0;
}

export function renderLuaApiMarkdown(contract: LuaApiContract = luaApiContract): string {
  const code = (value: string) => '`' + value + '`';
  const lines: string[] = [
    '# Runtime Lua API Reference',
    '',
    'Generated from `engine/contracts/lua-api.json`. Do not edit by hand.',
    '',
    'See `technical/LUA.md` for sandbox, VM separation, lifecycle, yielding, and error-handling behavior.',
    '',
    '## Return conventions',
    '',
    '| Convention | Shape |',
    '| --- | --- |',
    ...Object.entries(contract.returnConventions).map(([name, shape]) =>
      markdownRow(code(name), code(shape)),
    ),
    '',
    '## Invocation capability profiles',
    '',
    '| Profile | Visibility | Yield? | Room draft? | Query groups | Command groups | Notes |',
    '| --- | --- | --- | --- | --- | --- | --- |',
    ...Object.entries(contract.profiles).map(([name, profile]) => {
      const commands = profile.commandGroups.length
        ? profile.commandGroups.join(', ') +
          (profile.profileCommandLease ? ' (+ Profile via lease)' : '')
        : '—';
      return markdownRow(
        code(name),
        profile.visibility,
        profile.mayYield ? 'Yes' : 'No',
        profile.admitsRoomCompositionDraft ? 'Yes' : 'No',
        profile.queryGroups.join(', '),
        commands,
        profile.notes,
      );
    }),
    '',
    '## Argument and handle types',
    '',
    ...Object.entries(contract.types).flatMap(([typeName, typeDef]) => {
      const block = [`### ${code(typeName)}`, '', typeDef.description, ''];
      const fieldEntries = Object.entries(typeDef.fields);
      if (fieldEntries.length) {
        block.push('| Field | Type | Description |', '| --- | --- | --- |');
        for (const [fieldName, field] of fieldEntries) {
          block.push(
            markdownRow(
              code(fieldName + (field.optional ? '?' : '')),
              code(field.type),
              field.description,
            ),
          );
        }
        block.push('');
      }
      if (typeDef.methods.length) {
        block.push('| Method | Return convention | Description |', '| --- | --- | --- |');
        for (const method of typeDef.methods) {
          block.push(
            markdownRow(
              code(`:${method.name}(${formatParams(method.params)})`),
              code(method.returnConvention),
              method.description,
            ),
          );
        }
        block.push('');
      }
      return block;
    }),
    '## Namespaces',
    '',
    ...Object.entries(contract.namespaces).flatMap(([nsKey, ns]) => {
      const block = [
        `### ${ns.title} {#${nsKey}}`,
        '',
        `VM: ${code(ns.vm)}. ${ns.description}`,
        '',
        '| Symbol | Return | Access | Yield | Profiles | Description |',
        '| --- | --- | --- | --- | --- | --- |',
      ];
      for (const symbol of ns.symbols) {
        const sig = formatSignature(symbol);
        const aliasNote = symbol.aliases?.length
          ? ` (alias: ${symbol.aliases.map(code).join(', ')})`
          : '';
        const access = symbol.capabilityGroup
          ? `${symbol.access}(${symbol.capabilityGroup})`
          : symbol.access;
        const bindingNote = symbol.binding === 'compile-time' ? ' [compile-time]' : '';
        const ret =
          symbol.returns.length > 0
            ? symbol.returns.map((r) => `${r.name}: ${r.type}`).join(', ')
            : 'none';
        const profiles =
          symbol.profiles.length === Object.keys(contract.profiles).length
            ? 'all'
            : symbol.profiles.join(', ') || '—';
        const extraNote = symbol.notes ? ` ${symbol.notes}` : '';
        block.push(
          markdownRow(
            `${code(sig)}${aliasNote}${bindingNote}`,
            code(ret),
            code(access),
            symbol.yields ? 'Yes' : 'No',
            profiles,
            symbol.description + extraNote,
          ),
        );
      }
      block.push('');
      return block;
    }),
    '## Internal helpers',
    '',
    'These symbols exist for engine/compiler/bootstrap internals and are not public authoring APIs.',
    '',
    '| Symbol | Kind | VM | Reason |',
    '| --- | --- | --- | --- |',
    ...contract.internalHelpers.map((helper) => {
      const aliasNote = helper.aliases?.length
        ? ` (alias: ${helper.aliases.map(code).join(', ')})`
        : '';
      return markdownRow(
        `${code(helper.name)}${aliasNote}`,
        code(helper.kind),
        code(helper.vm),
        helper.reason,
      );
    }),
    '',
  ];
  return lines.join('\n');
}

function collectTablePaths(names: readonly string[]): string[] {
  const tables = new Set<string>();
  for (const name of names) {
    const parts = name.split('.');
    for (let i = 1; i < parts.length; i += 1) {
      tables.add(parts.slice(0, i).join('.'));
    }
  }
  return [...tables].sort((left, right) => {
    const depthDiff = left.split('.').length - right.split('.').length;
    return depthDiff !== 0 ? depthDiff : compareCodePoints(left, right);
  });
}

function emitLuaLsFunction(lines: string[], name: string, symbol: LuaApiSymbol): void {
  const descLines = [symbol.description];
  if (symbol.notes) descLines.push(symbol.notes);
  if (symbol.binding === 'compile-time') descLines.push('Compile-time managed localization call.');
  if (symbol.yields) descLines.push('May yield when called in a yield-capable GameplayScript.');
  for (const line of descLines) {
    lines.push(`--- ${line}`);
  }
  for (const param of symbol.params) {
    const pName = safeLuaParamName(param.name);
    lines.push(`---@param ${pName}${param.optional ? '?' : ''} ${luaLsType(param.type)}`);
  }
  for (const ret of symbol.returns) {
    lines.push(`---@return ${luaLsType(ret.type)} ${safeLuaParamName(ret.name)}`);
  }
  const paramList = symbol.params.map((p) => safeLuaParamName(p.name)).join(', ');
  lines.push(`function ${name}(${paramList}) end`);
  lines.push('');
}

export function renderLuaApiStubs(
  contract: LuaApiContract = luaApiContract,
  extraSections: readonly string[] = [],
): string {
  const lines: string[] = [
    '---@meta',
    '-- Generated from engine/contracts/lua-api.json. Do not edit by hand.',
    '',
  ];

  // Argument tables and handles
  for (const [typeName, typeDef] of Object.entries(contract.types)) {
    lines.push(`---@class ${typeName}`);
    lines.push(`--- ${typeDef.description}`);
    for (const [fieldName, field] of Object.entries(typeDef.fields)) {
      lines.push(
        `---@field ${fieldName}${field.optional ? '?' : ''} ${luaLsType(field.type)} ${field.description}`,
      );
    }
    lines.push(`local ${typeName} = {}`);
    for (const method of typeDef.methods) {
      lines.push(`--- ${method.description}`);
      for (const param of method.params) {
        const pName = safeLuaParamName(param.name);
        lines.push(`---@param ${pName}${param.optional ? '?' : ''} ${luaLsType(param.type)}`);
      }
      const convention = contract.returnConventions[method.returnConvention];
      if (convention) lines.push(`--- Returns: ${convention}`);
      const paramList = method.params.map((p) => safeLuaParamName(p.name)).join(', ');
      lines.push(`function ${typeName}:${method.name}(${paramList}) end`);
    }
    lines.push('');
  }

  // Declare all global/nested tables before defining members.
  const allSymbolNames: string[] = [];
  for (const ns of Object.values(contract.namespaces)) {
    for (const symbol of ns.symbols) {
      allSymbolNames.push(symbol.name);
      if (symbol.aliases) allSymbolNames.push(...symbol.aliases);
    }
  }
  for (const tablePath of collectTablePaths(allSymbolNames)) {
    lines.push(`${tablePath} = {}`);
  }
  lines.push('');

  for (const [nsKey, ns] of Object.entries(contract.namespaces)) {
    lines.push(`-- Namespace: ${nsKey} (${ns.title})`);
    for (const symbol of ns.symbols) {
      const names = [symbol.name, ...(symbol.aliases ?? [])];
      if (symbol.kind === 'field') {
        for (const name of names) {
          lines.push(`--- ${symbol.description}`);
          lines.push(`---@type ${luaLsType(symbol.returns[0]?.type ?? 'any')}`);
          lines.push(`${name} = nil`);
          lines.push('');
        }
        continue;
      }
      for (const name of names) {
        // LuaLS ships standard print/os definitions; keep declarations explicit inside NovelTea meta.
        emitLuaLsFunction(lines, name, symbol);
      }
    }
  }

  for (const section of extraSections) {
    lines.push(section.trimEnd(), '');
  }

  return lines.join('\n');
}
