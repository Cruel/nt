import { parseRoomData } from './project-schema/authoring-rooms';
import { parseScriptModuleData } from './project-schema/authoring-script-modules';
import type { AuthoringProject } from './project-schema/authoring-project';

export const roomHookKindValues = [
  'can-enter',
  'can-leave',
  'reject-enter',
  'reject-leave',
  'before-enter',
  'after-enter',
  'before-leave',
  'after-leave',
  'resolve',
] as const;

export type RoomHookKind = (typeof roomHookKindValues)[number];
export type HookSelectorKind = 'exact' | 'qualified-prefix' | 'catchall';
export type HookCapabilityProfile =
  | 'synchronous-expression'
  | 'gameplay-effect'
  | 'room-composition';

export interface TypedHookSelector {
  semanticKind: 'room';
  kind: HookSelectorKind;
  value: string;
  authored: string;
}

export interface HookRegistryRegistration {
  semanticKind: 'room';
  hook: RoomHookKind;
  selector: TypedHookSelector;
  moduleId: string;
  exportName: string;
  source: 'direct-definition' | 'bootstrap';
  sourcePath: string;
  capabilityProfile: HookCapabilityProfile;
}

export interface HookRegistryAnalysisDiagnostic {
  severity: 'error' | 'warning' | 'info';
  path: string;
  message: string;
  category: 'Scripts';
  code: string;
}

export interface HookRegistryExplanation {
  semanticKind: 'room';
  hook: RoomHookKind;
  target: string;
  winner?: HookRegistryRegistration;
  fallbacks: HookRegistryRegistration[];
  conflicts: HookRegistryRegistration[];
  dynamicUncertainty: boolean;
}

export interface HookRegistryAnalysis {
  registrations: HookRegistryRegistration[];
  diagnostics: HookRegistryAnalysisDiagnostic[];
  dynamicUncertainty: boolean;
  explain(hook: RoomHookKind, target: string): HookRegistryExplanation;
}

export interface HookRegistryAnalysisOptions {
  /** Limit direct Room registrations to these owners. */
  readonly roomIds?: readonly string[];
  /** Skip direct Room registrations. */
  readonly bootstrapOnly?: boolean;
}

function capabilityProfile(hook: RoomHookKind): HookCapabilityProfile {
  if (hook === 'can-enter' || hook === 'can-leave') return 'synchronous-expression';
  if (hook === 'resolve') return 'room-composition';
  return 'gameplay-effect';
}

export function parseTypedRoomHookSelector(value: string): TypedHookSelector | null {
  if (value === '*') return { semanticKind: 'room', kind: 'catchall', value: '', authored: value };
  if (value.length > 2 && value.endsWith('.*') && !value.slice(0, -2).includes('*'))
    return {
      semanticKind: 'room',
      kind: 'qualified-prefix',
      value: value.slice(0, -1),
      authored: value,
    };
  if (!value || value.includes('*')) return null;
  return { semanticKind: 'room', kind: 'exact', value, authored: value };
}

function selectorMatches(selector: TypedHookSelector, target: string): boolean {
  if (selector.kind === 'catchall') return true;
  if (selector.kind === 'qualified-prefix') return target.startsWith(selector.value);
  return target === selector.value;
}

function registrationKey(registration: HookRegistryRegistration): string {
  return [
    registration.semanticKind,
    registration.hook,
    registration.selector.kind,
    registration.selector.value,
  ].join('\u0000');
}

function compareSpecificity(
  left: HookRegistryRegistration,
  right: HookRegistryRegistration,
): number {
  const rank: Record<HookSelectorKind, number> = {
    exact: 3,
    'qualified-prefix': 2,
    catchall: 1,
  };
  const kindDifference = rank[right.selector.kind] - rank[left.selector.kind];
  if (kindDifference !== 0) return kindDifference;
  if (
    left.selector.kind === 'qualified-prefix' &&
    left.selector.value.length !== right.selector.value.length
  )
    return right.selector.value.length - left.selector.value.length;
  return left.sourcePath.localeCompare(right.sourcePath);
}

export function analyzeHookRegistry(
  project: AuthoringProject,
  options: HookRegistryAnalysisOptions = {},
): HookRegistryAnalysis {
  const registrations: HookRegistryRegistration[] = [];
  const diagnostics: HookRegistryAnalysisDiagnostic[] = [];

  const roomIds = options.bootstrapOnly
    ? []
    : options.roomIds
      ? [...new Set(options.roomIds)].sort()
      : Object.keys(project.rooms).sort();
  for (const roomId of roomIds) {
    const record = project.rooms[roomId];
    if (!record) continue;
    const room = parseRoomData(record.data);
    if (!room) continue;
    room.scriptHooks.forEach((mapping, index) => {
      registrations.push({
        semanticKind: 'room',
        hook: mapping.hook,
        selector: {
          semanticKind: 'room',
          kind: 'exact',
          value: roomId,
          authored: roomId,
        },
        moduleId: mapping.handler.module.$ref.id,
        exportName: mapping.handler.export.trim(),
        source: 'direct-definition',
        sourcePath: `/rooms/${roomId}/data/scriptHooks/${index}`,
        capabilityProfile: capabilityProfile(mapping.hook),
      });
    });
  }

  const dynamicUncertainty =
    parseScriptModuleData(project.scripts[project.bootstrapModule.$ref.id]?.data) !== null;

  const groups = new Map<string, HookRegistryRegistration[]>();
  for (const registration of registrations) {
    const key = registrationKey(registration);
    const group = groups.get(key) ?? [];
    group.push(registration);
    groups.set(key, group);
  }
  for (const group of groups.values()) {
    if (group.length < 2) continue;
    for (const registration of group) {
      diagnostics.push({
        severity: 'error',
        path: registration.sourcePath,
        message: `Duplicate ${registration.semanticKind} '${registration.hook}' Hook Registry mapping for selector '${registration.selector.authored}'.`,
        category: 'Scripts',
        code: 'script.duplicate_hook_mapping',
      });
    }
  }

  const explain = (hook: RoomHookKind, target: string): HookRegistryExplanation => {
    const matching = registrations
      .filter(
        (registration) =>
          registration.semanticKind === 'room' &&
          registration.hook === hook &&
          selectorMatches(registration.selector, target),
      )
      .sort(compareSpecificity);
    const conflicts = matching.filter((registration) => {
      const group = groups.get(registrationKey(registration));
      return (group?.length ?? 0) > 1;
    });
    return {
      semanticKind: 'room',
      hook,
      target,
      winner: conflicts.length === 0 ? matching[0] : undefined,
      fallbacks: conflicts.length === 0 ? matching.slice(1) : matching,
      conflicts,
      dynamicUncertainty,
    };
  };

  return {
    registrations,
    diagnostics,
    dynamicUncertainty,
    explain,
  };
}
