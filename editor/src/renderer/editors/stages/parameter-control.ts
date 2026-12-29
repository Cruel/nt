import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  compositionBindingInput,
  compositionResponseMappingSchema,
  isCompositionPropertySource,
  type CompositionBinding,
  type CompositionPropertySource,
  type CompositionResponseEndpointKind,
  type CompositionResponseMapping,
  type CompositionResponseRange,
} from '../../../shared/project-schema/authoring-composition-contract';
import type {
  MotionSegmentData,
  MotionTrackData,
} from '../../../shared/project-schema/authoring-motion-tracks';
import {
  ambientMotionBindingTarget,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import {
  resolveStageParameterPath,
  stageNodeParameterPaths,
  stageParameterAccepts,
} from '../../../shared/project-schema/stage-node-attachments';
import { sampleMaterialCurve } from '../../../shared/material-parameter-lut';
import type { CompositionInput, CompositionValue } from './CompositionInputControl';
import {
  bindingTargets,
  mountInputValue,
  propertyChoices,
  responseMappingTargets,
} from './composition-contract-editing';

/** A numeric field's value. Vectors always carry the length that the field stores. */
export type ParameterValue = number | readonly number[];
type InlineTrack = Pick<MotionTrackData, 'root' | 'blend'> & { id: string };
type Reason = 'range' | 'domain' | 'zero' | 'type' | 'curve';

/** The record that directly owns the inspected Node. Nodes behind a mount have none. */
export interface ParameterOwner {
  project: AuthoringProject;
  node: StageNodeData;
  nodePath: readonly string[];
  nodes: readonly StageNodeData[];
  motionTracks: readonly InlineTrack[];
  /** Present only in a Composition, the only owner whose Nodes can bind inputs. */
  composition?: {
    inputs: Readonly<Record<string, CompositionInput>>;
    testInputs: Readonly<Record<string, CompositionValue>>;
  };
}

export type ParameterSource =
  | { kind: 'literal' }
  | { kind: 'default' }
  | { kind: 'input'; input: string; mapped: boolean }
  | { kind: 'property'; property: string }
  | { kind: 'track'; track: string }
  | { kind: 'additive-track'; track: string }
  | { kind: 'driver' };

export interface ParameterState {
  binding?: CompositionBinding;
  property?: string;
  /** What the binding or Property supplies with the current test inputs. */
  bound?: ParameterValue;
  /** The strongest source first, then the ones added on top of it. */
  sources: ParameterSource[];
}

const isNumeric = (value: unknown): value is ParameterValue =>
  typeof value === 'number' ||
  (Array.isArray(value) && value.every((item) => typeof item === 'number'));

/** Deformation stores its behavior as `kind`, so that part of the address is not a member. */
function storedPath(path: string): string[] {
  const keys = path.split('.');
  if (keys[0] === 'deformation') keys.splice(1, 1);
  // Input names cannot contain a dot.
  return keys;
}

export function authoredParameter(node: StageNodeData, path: string): unknown {
  return storedPath(path).reduce<unknown>(
    (value, key) =>
      typeof value === 'object' && value !== null && Object.hasOwn(value, key)
        ? (value as Record<string, unknown>)[key]
        : undefined,
    node,
  );
}

function withMember(
  holder: Record<string, unknown> | undefined,
  [key, ...rest]: string[],
  value: unknown,
): Record<string, unknown> {
  const next = { ...holder };
  const member = rest.length
    ? withMember(next[key!] as Record<string, unknown> | undefined, rest, value)
    : value;
  if (member === undefined) delete next[key!];
  else next[key!] = member;
  return next;
}

/** Changes one field and its binding together, so that they stay one undo step. */
export function parameterPatch(
  node: StageNodeData,
  path: string,
  change: {
    value?: CompositionValue | ParameterValue | CompositionPropertySource;
    binding?: CompositionBinding;
  },
): Partial<StageNodeData> {
  const [attachment, ...rest] = storedPath(path);
  const patch: Record<string, unknown> = {};
  if (change.binding === undefined || attachment === 'inputs') {
    // A nested mount input cannot hold both a value and a binding.
    const value = change.binding === undefined ? change.value : undefined;
    const holder = node[attachment as keyof StageNodeData] as Record<string, unknown> | undefined;
    const next = withMember(holder, rest, value);
    const optional = attachment === 'transform' || attachment === 'inputs';
    if (holder || value !== undefined)
      patch[attachment!] = optional && !Object.keys(next).length ? undefined : next;
  }
  const bindings: Record<string, CompositionBinding> = { ...node.bindings };
  delete bindings[path];
  if (change.binding !== undefined) bindings[path] = change.binding;
  if (node.bindings || change.binding !== undefined)
    patch.bindings = Object.keys(bindings).length ? bindings : undefined;
  return patch as Partial<StageNodeData>;
}

/** Same result as `evaluate_response_mapping` in the engine, for numbers and vectors. */
export function evaluateResponseMapping(
  { from, to, curve }: CompositionResponseMapping,
  input: number,
): ParameterValue | undefined {
  if (!(from[0] < from[1])) return undefined;
  const clamp = (value: number) => Math.min(1, Math.max(0, value));
  let t = clamp((input - from[0]) / (from[1] - from[0]));
  if (curve?.length) t = clamp(sampleMaterialCurve(curve, t));
  const [start, end] = to;
  const mix = (a: number, b: number) => Number((a + (b - a) * t).toFixed(6));
  if (typeof start === 'number' && typeof end === 'number') return mix(start, end);
  if (Array.isArray(start) && Array.isArray(end))
    return start.map((item, index) => mix(item, end[index]!));
  return undefined;
}

function evaluateBinding(
  owner: ParameterOwner,
  path: string,
  binding: CompositionBinding,
): ParameterValue | undefined {
  const name = compositionBindingInput(binding);
  const declaration = owner.composition?.inputs[name];
  if (!declaration) return undefined;
  const input = owner.composition?.testInputs[name] ?? declaration.default;
  const value =
    typeof binding === 'string'
      ? input
      : typeof input === 'number'
        ? evaluateResponseMapping(binding, input)
        : undefined;
  if (!isNumeric(value)) return undefined;
  if (path.startsWith('transform.') && typeof value !== 'number' && value.length === 2) {
    // A planar value keeps the authored depth.
    const authored = authoredParameter(owner.node, path) as readonly number[] | undefined;
    return [...value, authored?.[2] ?? (path === 'transform.scale' ? 1 : 0)];
  }
  return value;
}

const samePath = (a: readonly string[], b: readonly string[]) =>
  a.length === b.length && a.every((id, index) => id === b[index]);

function segmentWrites(
  segment: MotionSegmentData,
  path: string,
  aims: (target: 'self' | readonly string[]) => boolean,
): boolean {
  if ('children' in segment) {
    const targets = segment.type === 'stagger' ? segment.targets : undefined;
    const childAims = targets?.length ? () => targets.some(aims) : aims;
    return segment.children.some((child) => segmentWrites(child, path, childAims));
  }
  if (!aims(segment.target)) return false;
  const [attachment, member] = path.split('.');
  if (segment.type === 'keyframes') {
    if (attachment === 'transform') return segment.property === member;
    if (attachment === 'inputs')
      return segment.property === 'compositionInput' && segment.parameter === member;
    return segment.property === 'stageParameter' && segment.parameter === path;
  }
  if (segment.kind === 'horizontal' || segment.kind === 'vertical')
    return path === 'transform.position';
  if (segment.kind === 'scale') return path === 'transform.scale';
  if (segment.kind === 'compositionInput')
    return attachment === 'inputs' && segment.parameter === member;
  return segment.parameter === path;
}

/** Ambient tracks that write this field. A track on one Node may target another. */
function tracksWriting(owner: ParameterOwner, path: string) {
  const { project, composition } = owner;
  const found: { id: string; additive: boolean }[] = [];
  const inputFor = (node: StageNodeData, target: string) => {
    const binding = node.bindings?.[target];
    if (typeof binding !== 'string') return undefined;
    return composition?.testInputs[binding] ?? composition?.inputs[binding]?.default;
  };
  const visit = (nodes: readonly StageNodeData[], parent: readonly string[]) => {
    for (const node of nodes) {
      const bearer = [...parent, node.id];
      for (const entry of node.motion ?? []) {
        const enabled =
          inputFor(node, ambientMotionBindingTarget(entry.id, 'enabled')) ?? entry.enabled ?? true;
        if (enabled === false) continue;
        const supplied = inputFor(node, ambientMotionBindingTarget(entry.id, 'track'));
        const record =
          typeof supplied === 'object' && '$ref' in supplied
            ? supplied.$ref.id
            : entry.track?.kind === 'record'
              ? entry.track.track.$ref.id
              : undefined;
        const inline = entry.track?.kind === 'inline' ? entry.track.id : undefined;
        const track = record
          ? project['motion-tracks'][record]?.data
          : owner.motionTracks.find((item) => item.id === inline);
        const aims = (target: 'self' | readonly string[]) =>
          samePath(target === 'self' ? bearer : target, owner.nodePath);
        if (track && segmentWrites(track.root, path, aims))
          found.push({ id: record ?? inline!, additive: track.blend === 'additive' });
      }
      visit(node.children ?? [], bearer);
    }
  };
  visit(owner.nodes, []);
  return found;
}

function driverWrites(node: StageNodeData, path: string): boolean {
  return (node.reactiveDrivers ?? []).some((driver) => {
    if (!('property' in driver)) return false;
    return driver.property === 'stageParameter'
      ? driver.parameter === path
      : `transform.${driver.property}` === path;
  });
}

export function parameterState(owner: ParameterOwner, path: string): ParameterState {
  const { node, project } = owner;
  const binding = node.bindings?.[path] as CompositionBinding | undefined;
  const authored = authoredParameter(node, path);
  const property =
    path.startsWith('inputs.') && isCompositionPropertySource(authored)
      ? authored.property
      : undefined;
  let bound: ParameterValue | undefined;
  if (binding !== undefined) bound = evaluateBinding(owner, path, binding);
  else if (property !== undefined) {
    const declaration = mountDeclaration(project, node, path);
    const value =
      declaration && mountInputValue(authored as CompositionPropertySource, declaration, project);
    if (isNumeric(value)) bound = value;
  }
  const tracks = tracksWriting(owner, path);
  // With several replace tracks on one field, the last one in Node order wins.
  const replacing = tracks.filter((track) => !track.additive).at(-1);
  const base: ParameterSource =
    binding !== undefined
      ? {
          kind: 'input',
          input: compositionBindingInput(binding),
          mapped: typeof binding !== 'string',
        }
      : property !== undefined
        ? { kind: 'property', property }
        : { kind: authored === undefined ? 'default' : 'literal' };
  return {
    binding,
    property,
    bound,
    sources: [
      replacing ? { kind: 'track', track: replacing.id } : base,
      ...tracks
        .filter((track) => track.additive)
        .map(({ id }) => ({ kind: 'additive-track' as const, track: id })),
      ...(driverWrites(node, path) ? [{ kind: 'driver' as const }] : []),
    ],
  };
}

export function mountDeclaration(
  project: AuthoringProject,
  node: StageNodeData,
  path: string,
): CompositionInput | undefined {
  if (!path.startsWith('inputs.') || !node.composition) return undefined;
  return project.compositions[node.composition.$ref.id]?.data.inputs?.[path.slice(7)];
}

export interface ParameterInputChoice {
  name: string;
  label: string;
  direct: boolean;
  /** Shape of a Response Mapping's output, when the input can use one. */
  mapped?: CompositionResponseEndpointKind;
}

/** Inputs of the owning Composition that this field accepts. */
export function parameterInputChoices(
  { node, composition, project }: ParameterOwner,
  path: string,
  components: number,
): ParameterInputChoice[] {
  if (!composition) return [];
  // Binding a mount input replaces its value, so an existing value is no obstacle.
  const candidate = path.startsWith('inputs.') ? { ...node, inputs: undefined } : node;
  return Object.entries(composition.inputs).flatMap(([name, input]) => {
    const direct = bindingTargets(candidate, input, project).includes(path);
    let mapped: CompositionResponseEndpointKind | undefined = responseMappingTargets(
      candidate,
      input,
      project,
    ).find((entry) => entry.target === path)?.kind;
    // Transforms take either vector; use the depth that the field shows.
    if (mapped === 'vec2' && path.startsWith('transform.') && components === 3) mapped = 'vec3';
    return direct || mapped ? [{ name, label: input.label ?? name, direct, mapped }] : [];
  });
}

export function parameterPropertyChoices(owner: ParameterOwner, path: string) {
  if (owner.composition) return [];
  const declaration = mountDeclaration(owner.project, owner.node, path);
  return declaration ? propertyChoices(owner.project, declaration, 'input') : [];
}

/** A first mapping that does not change the picture until an endpoint is edited. */
export function initialMapping(
  name: string,
  input: CompositionInput,
  kind: CompositionResponseEndpointKind,
  shown: ParameterValue,
  direct: boolean,
): CompositionResponseMapping {
  const from: [number, number] =
    input.min !== undefined && input.max !== undefined && input.min < input.max
      ? [input.min, input.max]
      : [0, 1];
  const end = Array.isArray(shown) ? shown.slice(0, kind === 'vec2' ? 2 : 3) : shown;
  const to = direct && kind === 'number' ? [...from] : [end, end];
  return { input: name, from, to: to as CompositionResponseRange };
}

/** Why a mapping cannot feed this field, or null. A mapping never leaves its two endpoints. */
export function mappingProblem(
  owner: ParameterOwner,
  path: string,
  mapping: CompositionResponseMapping,
): Reason | null {
  if (!(mapping.from[0] < mapping.from[1])) return 'range';
  if (!compositionResponseMappingSchema.safeParse(mapping).success)
    return mapping.curve ? 'curve' : 'type';
  const [start, end] = mapping.to;
  if (!isNumeric(start) || !isNumeric(end)) return 'type';
  if (
    path === 'transform.scale' &&
    typeof start !== 'number' &&
    typeof end !== 'number' &&
    start.some((item, index) => item * end[index]! <= 0)
  )
    return 'zero';
  const descriptor = resolveStageParameterPath(path, 'composition-input');
  if (typeof descriptor !== 'string')
    return [start, end].every((value) => stageParameterAccepts(descriptor, value))
      ? null
      : 'domain';
  const { min = -Infinity, max = Infinity } =
    mountDeclaration(owner.project, owner.node, path) ?? {};
  return [start, end].flat().every((item) => item >= min && item <= max) ? null : 'domain';
}

const DRIVEN_TRANSFORMS = ['position', 'rotationDeg', 'scale', 'pivot'] as const;

/** A silent speech driver on this field, or null where drivers cannot write it. */
export function reactiveDriversWith(
  node: StageNodeData,
  path: string,
): StageNodeData['reactiveDrivers'] | null {
  const drivers = node.reactiveDrivers ?? [];
  if (drivers.length >= 64) return null;
  const property = DRIVEN_TRANSFORMS.find((name) => path === `transform.${name}`);
  if (property) return [...drivers, { type: 'speech-reactive', property, amplitude: [0, 0, 0] }];
  if (!stageNodeParameterPaths(node, 'reactive-driver').includes(path)) return null;
  const descriptor = resolveStageParameterPath(path, 'reactive-driver');
  if (typeof descriptor === 'string') return null;
  const common = {
    type: 'speech-reactive',
    property: 'stageParameter',
    parameter: path,
  } as const;
  return [
    ...drivers,
    descriptor.type === 'vector2' ? { ...common, amplitude: [0, 0] } : { ...common, amplitude: 0 },
  ];
}
