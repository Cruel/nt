import {
  resolveStageParameterPath,
  stageNodeParameterPaths,
} from '../../../shared/project-schema/stage-node-attachments';
import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import { useProjectStore } from '@/project/project-store';
import { buildJsonPointer } from '@/project/json-pointer';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  compositionBindingInput,
  compositionInputTypeSchema,
  compositionResponseEndpointKind,
  compositionSchemas,
  isCompositionPropertySource,
  type CompositionPropertySource,
  type CompositionBinding,
  type CompositionResponseEndpointKind,
} from '../../../shared/project-schema/authoring-composition-contract';
import {
  compositionDataSchema,
  type CompositionData,
  type StageNodeData,
  ambientMotionBindingTarget,
  type AmbientMotionBindingField,
} from '../../../shared/project-schema/authoring-spatial';
import type { z } from 'zod';
import type { CompositionInput, CompositionValue } from './CompositionInputControl';
import { editSpatialChildren } from './spatial-record-editing';

export type InputType = z.infer<typeof compositionInputTypeSchema>;
export const inputKinds = [
  'boolean',
  'integer',
  'number',
  'string',
  'enum',
  'color',
  'vec2',
  'vec3',
  'asset',
  'animation',
  'material',
  'motion-track',
  'text-style',
] as const satisfies readonly InputType['type'][];
export const assetKinds = [
  'image',
  'font',
  'audio',
  'video',
  'text',
  'data',
  'binary',
  'model',
] as const;
export function validName(name: string) {
  return name.length > 0 && /^[^./~]+$/u.test(name);
}
export function typeAssignable(source: InputType, destination: InputType) {
  if (source.type === 'integer' && destination.type === 'number') return true;
  if (source.type === 'enum' && destination.type === 'string') return true;
  return (
    source.type === destination.type &&
    (source.values ?? []).every((value) => destination.values?.includes(value)) &&
    (source.allowedKinds ?? []).every((kind) => destination.allowedKinds?.includes(kind)) &&
    (source.allowedStyles ?? []).every((style) => destination.allowedStyles?.includes(style))
  );
}

function propertyType(record: AuthoringProject['variables'][string]): InputType | null {
  const data = record.data;
  if (data.type === 'message') return null;
  return data.type === 'enum' ? { type: 'enum', values: data.enumValues } : { type: data.type };
}

/** Global Properties that an input can read, or that can receive an output. */
export function propertyChoices(
  project: AuthoringProject,
  type: InputType,
  direction: 'input' | 'output',
) {
  return Object.values(project.variables).filter((record) => {
    const candidate = propertyType(record);
    return (
      candidate &&
      (direction === 'input' ? typeAssignable(candidate, type) : typeAssignable(type, candidate))
    );
  });
}

/** What a mount shows while editing. A Property source shows its authored value. */
export function mountInputValue(
  source: CompositionValue | CompositionPropertySource | undefined,
  declaration: CompositionInput,
  project: AuthoringProject | null,
): CompositionValue {
  if (!isCompositionPropertySource(source)) return source ?? declaration.default;
  if (!project) return declaration.default;
  const value = propertyChoices(project, declaration, 'input').find(
    (record) => record.id === source.property,
  )?.data.value;
  return value === undefined || value === null || typeof value === 'object'
    ? declaration.default
    : value;
}
export function initialValue(
  type: InputType,
  project: AuthoringProject,
): CompositionValue | undefined {
  switch (type.type) {
    case 'boolean':
      return false;
    case 'integer':
    case 'number':
      return 0;
    case 'string':
      return '';
    case 'enum':
      return type.values?.[0];
    case 'color':
      return '#ffffff';
    case 'vec2':
      return [0, 0];
    case 'vec3':
      return [0, 0, 0];
    case 'text-style': {
      const id = type.allowedStyles?.find((id) => !!project.typography?.styles[id]);
      return id ? { kind: 'text-style', id } : undefined;
    }
    default: {
      const collection =
        type.type === 'asset'
          ? 'assets'
          : type.type === 'animation'
            ? 'animations'
            : type.type === 'material'
              ? 'materials'
              : 'motion-tracks';
      const record = Object.values(project[collection]).find(
        (record) =>
          type.type !== 'asset' || type.allowedKinds?.some((kind) => kind === record.data.kind),
      );
      return record ? { $ref: { collection, id: record.id } } : undefined;
    }
  }
}
export function defaultType(type: InputType['type'], project?: AuthoringProject): InputType {
  if (type === 'text-style') {
    const first = Object.keys(project?.typography?.styles ?? {}).sort()[0];
    return { type, allowedStyles: first ? [first] : [] };
  }
  return type === 'enum'
    ? { type, values: ['option'] }
    : type === 'asset'
      ? { type, allowedKinds: ['image'] }
      : { type };
}
export function validateType(type: InputType) {
  if (
    !compositionInputTypeSchema.safeParse({
      type: type.type,
      values: type.values,
      allowedKinds: type.allowedKinds,
      allowedStyles: type.allowedStyles,
    }).success
  )
    throw new Error('Invalid input type.');
  if (
    type.type === 'enum' &&
    (!type.values?.length || new Set(type.values).size !== type.values.length)
  )
    throw new Error('Enum values must be non-empty and unique.');
  if (
    type.type === 'asset' &&
    (!type.allowedKinds?.length || new Set(type.allowedKinds).size !== type.allowedKinds.length)
  )
    throw new Error('Select at least one distinct Asset kind.');
  if (type.type !== 'enum' && type.values !== undefined)
    throw new Error('Only enum inputs support enumerated values.');
  if (type.type !== 'asset' && type.allowedKinds !== undefined)
    throw new Error('Only Asset inputs support allowed kinds.');
  if (
    type.type === 'text-style' &&
    (!type.allowedStyles?.length || new Set(type.allowedStyles).size !== type.allowedStyles.length)
  )
    throw new Error('Select at least one distinct Text Style.');
  if (type.type !== 'text-style' && type.allowedStyles !== undefined)
    throw new Error('Only Text Style inputs support allowed styles.');
}
function validateStyleDomain(type: InputType, project: AuthoringProject) {
  validateType(type);
  if (
    type.type === 'text-style' &&
    type.allowedStyles?.some((id) => !project.typography?.styles[id])
  )
    throw new Error('Allowed Text Styles must exist in Typography.');
}
export function valueMatches(
  type: InputType,
  value: CompositionValue | undefined,
  project: AuthoringProject,
): boolean {
  if (value === undefined) return false;
  switch (type.type) {
    case 'boolean':
      return typeof value === 'boolean';
    case 'integer':
      return typeof value === 'number' && Number.isSafeInteger(value);
    case 'number':
      return typeof value === 'number' && Number.isFinite(value);
    case 'string':
      return typeof value === 'string';
    case 'enum':
      return typeof value === 'string' && !!type.values?.includes(value);
    case 'color':
      return typeof value === 'string' && /^#[0-9a-f]{6}([0-9a-f]{2})?$/iu.test(value);
    case 'vec2':
    case 'vec3':
      return (
        Array.isArray(value) &&
        value.length === (type.type === 'vec2' ? 2 : 3) &&
        value.every(Number.isFinite)
      );
    case 'text-style':
      return (
        typeof value === 'object' &&
        !Array.isArray(value) &&
        'kind' in value &&
        value.kind === 'text-style' &&
        !!type.allowedStyles?.includes(value.id) &&
        !!project.typography?.styles[value.id]
      );
    default: {
      if (typeof value !== 'object' || Array.isArray(value) || !('$ref' in value)) return false;
      const collection =
        type.type === 'asset'
          ? 'assets'
          : type.type === 'animation'
            ? 'animations'
            : type.type === 'material'
              ? 'materials'
              : 'motion-tracks';
      if (value.$ref.collection !== collection) return false;
      const record = project[collection][value.$ref.id];
      return (
        !!record &&
        (type.type !== 'asset' || !!type.allowedKinds?.some((kind) => kind === record.data.kind))
      );
    }
  }
}
export function handleEligible(data: CompositionData, name: string, type: InputType) {
  if (type.type !== 'vec2' && type.type !== 'vec3') return false;
  const targets: string[] = [];
  function visit(nodes: StageNodeData[]) {
    for (const node of nodes) {
      for (const [target, binding] of Object.entries(node.bindings ?? {}))
        if (typeof binding === 'string' && binding === name) targets.push(target);
      visit(node.children ?? []);
    }
  }
  visit(data.nodes);
  return (
    targets.length === 1 &&
    ['transform.position', 'transform.scale', 'transform.pivot'].includes(targets[0]!)
  );
}
export function validateDeclaration(
  data: CompositionData,
  name: string,
  input: CompositionInput,
  project: AuthoringProject,
) {
  validateStyleDomain(input, project);
  if (
    !validName(name) ||
    !compositionSchemas.inputs.safeParse({ [name]: input }).success ||
    !valueMatches(input, input.default, project)
  )
    throw new Error('Input requires a valid name and typed default.');
  const hints = [input.min, input.max, input.step];
  if (
    hints.some((hint) => hint !== undefined) &&
    !['integer', 'number', 'vec2', 'vec3'].includes(input.type)
  )
    throw new Error('Only numeric and vector inputs support numeric hints.');
  if (input.min !== undefined && input.max !== undefined && input.min > input.max)
    throw new Error('Minimum must not exceed maximum.');
  if (input.viewportHandle && !handleEligible(data, name, input))
    throw new Error(
      'Viewport handle requires exactly one direct invertible vector transform binding.',
    );
}

/** An explicitly applied contract draft is one owner-scoped native command.
 * Refuse a stale draft rather than overwriting an agent's concurrent edit. */
export async function commitCompositionData(
  id: string,
  before: CompositionData,
  after: CompositionData,
  label: string,
) {
  const initial = useProjectStore.getState();
  // Optional fields cleared by a form must be omitted, not serialized as null.
  const parsed = compositionDataSchema.parse(JSON.parse(JSON.stringify(after)));
  const result = await projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const record = latest.admittedProject?.compositions[id];
    if (
      latest.projectInstanceId !== initial.projectInstanceId ||
      !record ||
      !jsonValuesEqual(toJsonValue(record.data), toJsonValue(before))
    )
      throw new Error('Composition changed before this edit was applied. Reopen the draft.');
    for (const [name, input] of Object.entries(parsed.inputs ?? {}))
      validateDeclaration(parsed, name, input, latest.admittedProject!);
    for (const fields of Object.values(parsed.signals ?? {}))
      Object.values(fields).forEach((type) => validateStyleDomain(type, latest.admittedProject!));
    const visit = (nodes: StageNodeData[]) => {
      for (const node of nodes) {
        for (const [target, binding] of Object.entries(node.bindings ?? {})) {
          const name = compositionBindingInput(binding as CompositionBinding);
          const input = parsed.inputs?.[name];
          if (!input || !Object.hasOwn(parsed.inputs ?? {}, name))
            throw new Error(`Invalid binding '${node.id}/${target}' to input '${name}'.`);
          if (typeof binding === 'string') {
            if (!bindingTargets(node, input, latest.admittedProject!).includes(target))
              throw new Error(`Invalid binding '${node.id}/${target}' to input '${name}'.`);
          } else {
            if (input.type !== 'number' && input.type !== 'integer')
              throw new Error(
                `Response Mapping '${node.id}/${target}' requires a number or integer input.`,
              );
            const endpointKind = compositionResponseEndpointKind(binding.to[0]);
            const endpointType: CompositionInput = {
              type: endpointKind,
              default: binding.to[0],
            };
            if (!bindingTargets(node, endpointType, latest.admittedProject!).includes(target))
              throw new Error(
                `Invalid Response Mapping target '${node.id}/${target}' for '${endpointKind}'.`,
              );
            if (target === 'transform.scale') {
              const start = binding.to[0];
              const end = binding.to[1];
              if (
                Array.isArray(start) &&
                Array.isArray(end) &&
                start.some((v, i) => v === 0 || end[i] === 0 || v < 0 !== end[i]! < 0)
              )
                throw new Error(
                  `Response Mapping '${node.id}/${target}' cannot cross or reach zero.`,
                );
            }
          }
        }
        const signal = node.inputRegion?.signal;
        if (signal) {
          const fields = parsed.signals?.[signal.name];
          if (
            !fields ||
            !Object.hasOwn(parsed.signals ?? {}, signal.name) ||
            Object.keys(fields).length !== Object.keys(signal.payload).length
          )
            throw new Error(
              `Signal '${signal.name}' on '${node.id}' requires its complete declared payload.`,
            );
          for (const [name, field] of Object.entries(fields)) {
            const source = signal.payload[name];
            const input = source && 'input' in source ? parsed.inputs?.[source.input] : undefined;
            if (
              !source ||
              ('input' in source
                ? !input || !typeAssignable(input, field)
                : !valueMatches(field, source.literal, latest.admittedProject!))
            )
              throw new Error(`Invalid signal payload '${signal.name}/${name}'.`);
          }
        }
        visit(node.children ?? []);
      }
    };
    visit(parsed.nodes);
    return defaultProjectFieldCommand(
      {
        path: buildJsonPointer(['compositions', id, 'data']),
        saveUnitId: recordSaveUnitId('compositions', id),
        label,
      },
      toJsonValue(parsed),
    );
  });
  if (!result.ok)
    throw new Error(result.diagnostics[0]?.message ?? 'Native Composition edit was rejected.');
}

export function responseMappingTargets(
  node: StageNodeData,
  input: CompositionInput,
  project: AuthoringProject,
): { target: string; kind: CompositionResponseEndpointKind }[] {
  if (input.type !== 'number' && input.type !== 'integer') return [];
  const found = new Map<string, CompositionResponseEndpointKind>();
  const defaults: Record<CompositionResponseEndpointKind, CompositionValue> = {
    number: 0,
    vec2: [0, 0],
    vec3: [0, 0, 0],
    color: '#ffffff',
  };
  for (const kind of ['number', 'vec2', 'vec3', 'color'] as const) {
    for (const target of bindingTargets(node, { type: kind, default: defaults[kind] }, project)) {
      if (!found.has(target)) found.set(target, kind);
    }
  }
  return [...found.entries()].map(([target, kind]) => ({ target, kind }));
}

export function editContractNode(
  data: CompositionData,
  path: readonly string[],
  edit: (node: StageNodeData) => StageNodeData,
): CompositionData {
  return {
    ...data,
    nodes: editSpatialChildren(data.nodes, path.slice(0, -1), (nodes) =>
      nodes.map((node) => (node.id === path.at(-1) ? edit(node) : node)),
    ),
  };
}

/** Offer only direct declared targets. Native expansion remains the authority
 * for full attachment, resource and signal validation. */
export function bindingTargets(
  node: StageNodeData,
  input: CompositionInput,
  project: AuthoringProject,
): string[] {
  const targets: string[] = [];
  const entryTargets = (field: AmbientMotionBindingField) =>
    (node.motion ?? []).map((entry) => ambientMotionBindingTarget(entry.id, field));
  const vector = input.type === 'vec2' || input.type === 'vec3';
  const image =
    input.type === 'asset' && input.allowedKinds?.length === 1 && input.allowedKinds[0] === 'image';
  if (vector) targets.push('transform.position', 'transform.scale', 'transform.pivot');
  if (input.type === 'vec3' && !input.viewportHandle) targets.push('transform.rotationDeg');
  if (input.viewportHandle) return targets;
  if (input.type === 'boolean') targets.push('visible', ...entryTargets('enabled'));
  if (input.type === 'integer' || input.type === 'number')
    targets.push(...entryTargets('playbackRate'));
  if (input.type === 'motion-track') targets.push(...entryTargets('track'));
  // A plain color or Material also draws a Visual, so it has a tint but no source.
  if (input.type === 'color' && (node.visual || node.visualColor || node.materialApplication))
    targets.push('visual.tint');
  if (node.visual && (image || input.type === 'animation')) targets.push('visual.source');
  if (node.text) {
    if (input.type === 'text-style') targets.push('text.style');
    if (input.type === 'string') targets.push('text.content');
    if (input.type === 'number') targets.push('text.reveal');
  }
  if (node.model && input.type === 'number') {
    for (const binding of project.assets[node.model.asset.$ref.id]?.data.modelBindings ?? [])
      if (binding.kind === 'morph') targets.push('model.morphWeight.' + binding.bindingKey);
  }
  if (node.light) {
    const kind = node.light.kind;
    if (input.type === 'boolean') targets.push('light.enabled');
    if (input.type === 'color') {
      if (kind === 'hemisphere') targets.push('light.skyColor', 'light.groundColor');
      else targets.push('light.color');
    }
    if (input.type === 'number') {
      targets.push('light.intensity');
      if (kind === 'point' || kind === 'spot') targets.push('light.range');
      if (kind === 'spot') targets.push('light.innerConeAngleDeg', 'light.outerConeAngleDeg');
    }
  }
  if (node.audioSource) {
    if (input.type === 'boolean' && node.audioSource.playback !== 'one-shot')
      targets.push('audioSource.playing');
    if (
      input.type === 'asset' &&
      input.allowedKinds?.length === 1 &&
      input.allowedKinds[0] === 'audio'
    )
      targets.push('audioSource.asset');
  }
  if (node.particleEmitter && input.type === 'boolean') targets.push('particleEmitter.emitting');
  const parameterType = { number: 'number', vec2: 'vector2', color: 'rgb' }[input.type as string];
  if (parameterType)
    targets.push(
      ...stageNodeParameterPaths(node, 'composition-input').filter((path) => {
        const found = resolveStageParameterPath(path, 'composition-input');
        return typeof found !== 'string' && found.type === parameterType;
      }),
    );
  const nested = node.composition && project.compositions[node.composition.$ref.id];
  if (nested)
    for (const [name, declaration] of Object.entries(nested.data.inputs ?? {}))
      if (!Object.hasOwn(node.inputs ?? {}, name) && typeAssignable(input, declaration))
        targets.push('inputs.' + name);
  for (const prefix of ['materialApplication', 'flattenMaterialApplication'] as const) {
    const app =
      node[prefix] ??
      (prefix === 'materialApplication' ? node.mesh?.materialApplication : undefined);
    if (!app) continue;
    if (input.type === 'material') targets.push(prefix + '.material');
    if (image)
      for (const name of Object.keys(app.textures)) targets.push(prefix + '.textures.' + name);
    for (const [name, parameter] of Object.entries(app.parameters)) {
      const type =
        input.type === 'number'
          ? 'float'
          : input.type === 'integer'
            ? 'int'
            : input.type === 'boolean'
              ? 'bool'
              : input.type;
      if (parameter.type === type) targets.push(prefix + '.parameters.' + name);
    }
  }
  return targets;
}

export interface CompositionInputUse {
  nodePath: string[];
  /** Address of the field. `inputRegion.signal` and `motionTracks.<id>` mean a signal payload. */
  target: string;
}

function payloadInputs(signal: unknown): string[] {
  const parsed = compositionSchemas.emission.safeParse(signal);
  if (!parsed.success) return [];
  const sources = Object.values(parsed.data.payload);
  return [...new Set(sources.flatMap((item) => ('input' in item ? [item.input] : [])))];
}

/** Every place in the Composition that reads one of its inputs, by input name. */
export function compositionInputUses(data: CompositionData): Map<string, CompositionInputUse[]> {
  const uses = new Map<string, CompositionInputUse[]>();
  const add = (name: string, use: CompositionInputUse) =>
    uses.set(name, [...(uses.get(name) ?? []), use]);
  const visit = (nodes: readonly StageNodeData[], parent: readonly string[]) => {
    for (const node of nodes) {
      const nodePath = [...parent, node.id];
      for (const [target, binding] of Object.entries(node.bindings ?? {}))
        add(compositionBindingInput(binding as CompositionBinding), { nodePath, target });
      for (const name of payloadInputs(node.inputRegion?.signal))
        add(name, { nodePath, target: 'inputRegion.signal' });
      visit(node.children ?? [], nodePath);
    }
  };
  visit(data.nodes, []);
  for (const track of data.motionTracks ?? [])
    for (const name of new Set(
      (track.markers ?? []).flatMap(({ signal }) => payloadInputs(signal)),
    ))
      add(name, { nodePath: [], target: `motionTracks.${track.id}` });
  return uses;
}
