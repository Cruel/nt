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
  type AmbientMotionBindingField,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import {
  resolveStageParameterPath,
  stageNodeParameterPaths,
  stageParameterAccepts,
} from '../../../shared/project-schema/stage-node-attachments';
import type { MaterialApplicationParameterOverride } from '../../../shared/project-schema/authoring-material-applications';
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
type InlineTrack = Omit<MotionTrackData, 'kind'> & { id: string };
type Reason = 'range' | 'domain' | 'alpha' | 'zero' | 'type' | 'curve';

/** The record that directly owns the inspected Node. Nodes behind a mount have none. */
export interface ParameterOwner {
  project: AuthoringProject;
  node: StageNodeData;
  nodePath: readonly string[];
  nodes: readonly StageNodeData[];
  motionTracks: readonly InlineTrack[];
  /** Sets the size of position moves, which are pixels on a canvas and meters in a world. */
  space?: string;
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
  | { kind: 'facet'; facet: string }
  | { kind: 'track'; track: string }
  | { kind: 'additive-track'; track: string }
  | { kind: 'driver' };

export interface ParameterState {
  binding?: CompositionBinding;
  property?: string;
  /** What the binding or mount Property supplies now, in the shape that the field stores. */
  bound?: unknown;
  /** The strongest source first, then the ones added on top of it. */
  sources: ParameterSource[];
}

const isNumeric = (value: unknown): value is ParameterValue =>
  typeof value === 'number' ||
  (Array.isArray(value) && value.every((item) => typeof item === 'number'));

/** Where a Node stores the field. Entry names and Material names may themselves contain dots. */
export function storedPath(node: StageNodeData, path: string): string[] {
  const [attachment, ...rest] = path.split('.');
  switch (attachment) {
    case 'deformation':
      // Deformation stores its behavior as `kind`, so that part of the address is not a member.
      return ['deformation', ...rest.slice(1)];
    case 'model':
      return ['model', 'morphWeights', rest.slice(1).join('.')];
    case 'visual':
      return [rest[0] === 'tint' ? 'visualColor' : 'visual'];
    case 'materialApplication':
    case 'flattenMaterialApplication': {
      const keys = [attachment, rest[0]!, ...(rest.length > 1 ? [rest.slice(1).join('.')] : [])];
      return attachment === 'materialApplication' && !node.materialApplication && node.mesh
        ? ['mesh', ...keys]
        : keys;
    }
    default:
      return [attachment!, ...rest];
  }
}

function motionField(path: string): { entry: string; field: AmbientMotionBindingField } | null {
  if (!path.startsWith('motion.')) return null;
  const [entry, field] = path.slice(7).split('.');
  return { entry: entry!, field: field as AmbientMotionBindingField };
}

function memberAt(root: unknown, keys: readonly string[]): unknown {
  return keys.reduce<unknown>(
    (value, key) =>
      typeof value === 'object' && value !== null && Object.hasOwn(value, key)
        ? (value as Record<string, unknown>)[key]
        : undefined,
    root,
  );
}

export function authoredParameter(node: StageNodeData, path: string): unknown {
  const motion = motionField(path);
  if (motion) return node.motion?.find((entry) => entry.id === motion.entry)?.[motion.field];
  return memberAt(node, storedPath(node, path));
}

/** Fields that their owner cannot omit, so they have no default to go back to. */
export function parameterResettable(node: StageNodeData, path: string): boolean {
  // A plain color is the whole Visual.
  if (path === 'visual.tint') return !!(node.visual || node.materialApplication);
  return (
    !['visual.source', 'text.content', 'audioSource.asset'].includes(path) &&
    !/^(?:flattenM|m)aterialApplication\.material$/u.test(path) &&
    !/^motion\..*\.track$/u.test(path)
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
    /** In the shape that the field stores. */
    value?: unknown;
    binding?: CompositionBinding;
  },
): Partial<StageNodeData> {
  const [attachment, ...rest] = storedPath(node, path);
  const patch: Record<string, unknown> = {};
  if (change.binding === undefined || attachment === 'inputs') {
    // A nested mount input cannot hold both a value and a binding.
    const value = change.binding === undefined ? change.value : undefined;
    const motion = motionField(path);
    const holder = node[attachment as keyof StageNodeData] as Record<string, unknown> | undefined;
    if (motion)
      patch.motion = node.motion?.map((entry) =>
        entry.id === motion.entry ? withMember(entry, [motion.field], value) : entry,
      );
    else if (!rest.length) patch[attachment!] = value;
    else if (holder || value !== undefined) {
      const next = withMember(holder, rest, value);
      const optional = attachment === 'transform' || attachment === 'inputs';
      if (attachment === 'model' && !Object.keys(next.morphWeights as object).length)
        delete next.morphWeights;
      patch[attachment!] = optional && !Object.keys(next).length ? undefined : next;
    }
  }
  const bindings: Record<string, CompositionBinding> = { ...node.bindings };
  delete bindings[path];
  if (change.binding !== undefined) bindings[path] = change.binding;
  if (node.bindings || change.binding !== undefined)
    patch.bindings = Object.keys(bindings).length ? bindings : undefined;
  return patch as Partial<StageNodeData>;
}

const colorChannels = (hex: string) =>
  [1, 3, 5, 7].map((at) => (at < hex.length ? parseInt(hex.slice(at, at + 2), 16) : 255));
const colorHex = (channels: readonly number[]) =>
  '#' +
  (channels[3] === 255 ? channels.slice(0, 3) : channels)
    .map((channel) => Math.round(channel).toString(16).padStart(2, '0'))
    .join('');

/** Same result as `evaluate_response_mapping` in the engine. Colors round to 8 bits. */
export function evaluateResponseMapping(
  { from, to, curve }: CompositionResponseMapping,
  input: number,
): ParameterValue | string | undefined {
  if (!(from[0] < from[1])) return undefined;
  const clamp = (value: number) => Math.min(1, Math.max(0, value));
  let t = clamp((input - from[0]) / (from[1] - from[0]));
  if (curve?.length) t = clamp(sampleMaterialCurve(curve, t));
  const [start, end] = to;
  const mix = (a: number, b: number) => Number((a + (b - a) * t).toFixed(6));
  if (typeof start === 'number' && typeof end === 'number') return mix(start, end);
  if (Array.isArray(start) && Array.isArray(end))
    return start.map((item, index) => mix(item, end[index]!));
  if (typeof start === 'string' && typeof end === 'string') {
    const last = colorChannels(end);
    return colorHex(colorChannels(start).map((item, index) => mix(item, last[index]!)));
  }
  return undefined;
}

/** What the engine makes of an input's value, in the shape that the field stores. */
function storedValue(node: StageNodeData, path: string, value: CompositionValue): unknown {
  const reference = typeof value === 'object' && '$ref' in value ? value.$ref : undefined;
  if (path.startsWith('transform.') && Array.isArray(value) && value.length === 2) {
    // A planar value keeps the authored depth.
    const authored = authoredParameter(node, path) as readonly number[] | undefined;
    return [...value, authored?.[2] ?? (path === 'transform.scale' ? 1 : 0)];
  }
  if (path === 'visual.source')
    return reference?.collection === 'animations'
      ? { kind: 'animation', animation: value, motionId: null, playback: null }
      : { kind: 'image', image: value };
  if (path === 'text.content')
    return { source: { kind: 'inline', text: value as string }, markup: 'plain' };
  if (path === 'text.style')
    return typeof value === 'object' && 'kind' in value ? value.id : undefined;
  if (path === 'text.reveal') return Math.min(1, Math.max(0, value as number));
  if (/^motion\..*\.track$/u.test(path)) return { kind: 'record', track: value };
  const material = /^(?:flattenM|m)aterialApplication\.(parameters|textures)\./u.exec(path);
  if (material?.[1] === 'textures') return { source: value };
  if (material) {
    const override = authoredParameter(node, path) as
      | MaterialApplicationParameterOverride
      | undefined;
    if (!override) return undefined;
    const { type } = override;
    if (typeof value !== 'string') return { type, source: { kind: 'literal', value } };
    const [r, g, b, a] = colorChannels(value).map((channel) => channel / 255);
    return { type, source: { kind: 'literal', value: { r, g, b, a } } };
  }
  return value;
}

/** The part of a stored value that a Response Mapping can produce. */
function mappableValue(value: unknown): ParameterValue | string | undefined {
  if (isNumeric(value) || typeof value === 'string') return value;
  if (typeof value !== 'object' || value === null) return undefined;
  if ('source' in value) {
    const source = value.source as MaterialApplicationParameterOverride['source'];
    return source.kind === 'literal' ? mappableValue(source.value) : undefined;
  }
  if (!('r' in value)) return undefined;
  const { r, g, b, a } = value as Record<'r' | 'g' | 'b' | 'a', number>;
  return colorHex([r, g, b, a].map((channel) => Math.min(1, Math.max(0, channel)) * 255));
}

export function evaluateBinding(
  owner: Pick<ParameterOwner, 'node' | 'composition'>,
  path: string,
  binding: CompositionBinding,
): unknown {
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
  return value === undefined ? undefined : storedValue(owner.node, path, value as CompositionValue);
}

const samePath = (a: readonly string[], b: readonly string[]) =>
  a.length === b.length && a.every((id, index) => id === b[index]);

type FieldChannel = Pick<
  Extract<MotionSegmentData, { type: 'keyframes' }>,
  'property' | 'parameter' | 'modelMorph'
>;

const fieldProperties = {
  visible: 'visible',
  'text.reveal': 'textReveal',
  'transform.position': 'position',
  'transform.rotationDeg': 'rotationDeg',
  'transform.scale': 'scale',
  'transform.pivot': 'pivot',
  'light.color': 'lightColor',
  'light.skyColor': 'lightColor',
  'light.groundColor': 'lightGroundColor',
  'light.intensity': 'lightIntensity',
  'light.range': 'lightRange',
  'light.innerConeAngleDeg': 'lightInnerConeAngle',
  'light.outerConeAngleDeg': 'lightOuterConeAngle',
} as const;

/** Tracks and drivers name a Material Parameter without the application that holds it. */
export const materialParameterName = (path: string) =>
  /^(?:flattenM|m)aterialApplication\.parameters\.(.+)$/u.exec(path)?.[1];

/** Animate and Record must identify the same channel as the field inspector. */
export function fieldChannel(path: string): FieldChannel {
  if (Object.hasOwn(fieldProperties, path))
    return { property: fieldProperties[path as keyof typeof fieldProperties] };
  if (path.startsWith('inputs.')) return { property: 'compositionInput', parameter: path.slice(7) };
  if (path.startsWith('model.morphWeight.'))
    return { property: 'model-morph-weight', modelMorph: path.slice('model.morphWeight.'.length) };
  const material = materialParameterName(path);
  return material === undefined
    ? { property: 'stageParameter', parameter: path }
    : { property: 'materialParameter', parameter: material };
}

export function segmentWrites(
  segment: MotionSegmentData,
  path: string,
  aims: (target: 'self' | readonly string[]) => boolean,
): boolean {
  if ('children' in segment) {
    const targets = segment.type === 'stagger' ? segment.targets : undefined;
    const childAims = targets?.length ? () => targets.some(aims) : aims;
    return segment.children.some((child) => segmentWrites(child, path, childAims));
  }
  if (segment.type === 'wait' || segment.type === 'modelClip' || !aims(segment.target))
    return false;
  const channel = fieldChannel(path);
  if (segment.type === 'keyframes')
    return (
      segment.modelNode === undefined &&
      segment.property === channel.property &&
      segment.parameter === channel.parameter &&
      segment.modelMorph === channel.modelMorph
    );
  if (segment.kind === 'horizontal' || segment.kind === 'vertical')
    return channel.property === 'position';
  if (segment.kind === 'scale') return channel.property === 'scale';
  return (
    channel.property ===
      (segment.kind === 'compositionInput' ? 'compositionInput' : 'stageParameter') &&
    segment.parameter === channel.parameter
  );
}

/** Ambient tracks that write this field. A track on one Node may target another. */
export function tracksWriting(owner: ParameterOwner, path: string) {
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
        // Inline tracks name Nodes from their owner's root, catalog tracks from the bearer.
        const aims = (target: 'self' | readonly string[]) =>
          samePath(
            target === 'self' ? bearer : record ? [...bearer, ...target] : target,
            owner.nodePath,
          );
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
    if (driver.property === 'materialParameter')
      return driver.parameter === materialParameterName(path);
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
  const materialSource =
    materialParameterName(path) === undefined
      ? undefined
      : (authored as MaterialApplicationParameterOverride | undefined)?.source;
  let bound: unknown;
  if (binding !== undefined) bound = evaluateBinding(owner, path, binding);
  else if (property !== undefined) {
    const declaration = mountDeclaration(project, node, path);
    if (declaration)
      bound = mountInputValue(authored as CompositionPropertySource, declaration, project);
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
        : materialSource && materialSource.kind !== 'literal'
          ? materialSource.kind === 'property'
            ? { kind: 'property', property: materialSource.property }
            : { kind: 'facet', facet: materialSource.facet }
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
  shown: unknown,
  direct: boolean,
): CompositionResponseMapping {
  const from: [number, number] =
    input.min !== undefined && input.max !== undefined && input.min < input.max
      ? [input.min, input.max]
      : [0, 1];
  const value = mappableValue(shown);
  const end = Array.isArray(value)
    ? value.slice(0, kind === 'vec2' ? 2 : 3)
    : (value ?? (kind === 'color' ? '#ffffff' : 0));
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
  const descriptor = resolveStageParameterPath(path, 'composition-input');
  if (typeof start === 'string' || typeof end === 'string') {
    // Lights and emission take opaque colors only.
    const opaque = path.startsWith('light.') || typeof descriptor !== 'string';
    return opaque && [start, end].some((color) => colorChannels(String(color))[3] !== 255)
      ? 'alpha'
      : null;
  }
  if (motionField(path)?.field === 'playbackRate')
    return [start, end].every((value) => typeof value === 'number' && value > 0 && value <= 64)
      ? null
      : 'domain';
  if (path === 'text.reveal')
    return [start, end].flat().every((item) => item >= 0 && item <= 1) ? null : 'domain';
  if (
    path === 'transform.scale' &&
    typeof start !== 'number' &&
    typeof end !== 'number' &&
    start.some((item, index) => item * end[index]! <= 0)
  )
    return 'zero';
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
