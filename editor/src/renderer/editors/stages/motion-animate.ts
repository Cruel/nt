import {
  compositionBindingInput,
  type CompositionBinding,
} from '../../../shared/project-schema/authoring-composition-contract';
import {
  motionTrackDataSchema,
  type MotionSegmentData,
  type MotionTrackData,
} from '../../../shared/project-schema/authoring-motion-tracks';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { MaterialApplicationParameterOverride } from '../../../shared/project-schema/authoring-material-applications';
import {
  MAX_AMBIENT_MOTION_ENTRIES,
  type AmbientMotionEntryData,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import {
  resolveStageParameterPath,
  stageNodeParameterPaths,
} from '../../../shared/project-schema/stage-node-attachments';
import {
  asInlineTrack,
  nodeTargets,
  normalizeTrack,
  requiresReplace,
  type Frame,
  type InlineTrack,
  type KeyframeSegment,
  type Target,
} from './motion-track-editing';
import {
  materialParameterName,
  mountDeclaration,
  tracksWriting,
  type ParameterOwner,
} from './parameter-control';
import { uniqueSpatialId } from './spatial-record-editing';

export const animateShapes = ['keyframes', 'pulse', 'flicker', 'sway'] as const;
export type AnimateShape = (typeof animateShapes)[number];
export type AnimateProblem = 'full' | 'conflict' | 'additive';

type Value = Frame['value'];
type Channel = Pick<KeyframeSegment, 'property' | 'parameter' | 'modelMorph'>;
type Range = readonly [number, number];

/** What a Motion Track writes to animate one field, starting from the value the field shows. */
export interface AnimatableField {
  channel: Channel;
  value: Value;
  /** Legal values of a number. */
  range: Range;
}

/** The Node's entries and its owner's tracks, which change in one command. */
export interface MotionPlan {
  motion: AmbientMotionEntryData[];
  motionTracks: InlineTrack[];
  /** The new lane, for the timeline to select. */
  lane: { track: string; path: number[] };
}

const LIGHT_PROPERTIES = {
  'light.color': 'lightColor',
  'light.skyColor': 'lightColor',
  'light.groundColor': 'lightGroundColor',
  'light.intensity': 'lightIntensity',
  'light.range': 'lightRange',
  'light.innerConeAngleDeg': 'lightInnerConeAngle',
  'light.outerConeAngleDeg': 'lightOuterConeAngle',
} as const;
const ANY: Range = [-Infinity, Infinity];

function hexColor(value: unknown): { r: number; g: number; b: number; a: number } | null {
  const hex = typeof value === 'string' ? /^#([0-9a-f]{6})([0-9a-f]{2})?$/i.exec(value) : null;
  if (!hex) return null;
  const [r, g, b] = [0, 2, 4].map((at) => parseInt(hex[1]!.slice(at, at + 2), 16) / 255);
  return { r: r!, g: g!, b: b!, a: hex[2] ? parseInt(hex[2], 16) / 255 : 1 };
}

/** True when an input reaches an ambient playback rate, which no Motion Track may change. */
function feedsPlaybackRate(project: AuthoringProject, composition: string, input: string): boolean {
  const seen = new Set<string>();
  const inComposition = (id: string, name: string): boolean => {
    const key = `${id}/${name}`;
    if (seen.has(key)) return false;
    seen.add(key);
    const visit = (nodes: readonly StageNodeData[]): boolean =>
      nodes.some(
        (node) =>
          Object.entries(node.bindings ?? {}).some(([target, binding]) => {
            if (compositionBindingInput(binding as CompositionBinding) !== name) return false;
            if (/^motion\..*\.playbackRate$/u.test(target)) return true;
            return (
              target.startsWith('inputs.') &&
              !!node.composition &&
              inComposition(node.composition.$ref.id, target.slice(7))
            );
          }) || visit(node.children ?? []),
      );
    return visit(project.compositions[id]?.data.nodes ?? []);
  };
  return inComposition(composition, input);
}

/** The Motion Track channel of a field, or null where no track can write it. */
export function animatableField(
  { node, project }: Pick<ParameterOwner, 'node' | 'project'>,
  path: string,
  shown: unknown,
): AnimatableField | null {
  const field = (channel: Channel, value: unknown, range = ANY): AnimatableField | null =>
    value === undefined || value === null ? null : { channel, value: value as Value, range };
  const [attachment, member] = path.split('.');
  if (path === 'visible') return field({ property: 'visible' }, shown);
  if (path === 'text.reveal') return field({ property: 'textReveal' }, shown, [0, 1]);
  if (attachment === 'transform')
    return field({ property: member as 'position' | 'rotationDeg' | 'scale' | 'pivot' }, shown);
  if (Object.hasOwn(LIGHT_PROPERTIES, path)) {
    const property = LIGHT_PROPERTIES[path as keyof typeof LIGHT_PROPERTIES];
    if (typeof shown === 'string') return field({ property }, shown.slice(0, 7));
    const light = node.light as {
      innerConeAngleDeg?: number;
      outerConeAngleDeg?: number;
      castShadows?: boolean;
      shadowNear?: number;
    };
    const nearest = light.castShadows ? (light.shadowNear ?? 0.1) : 0;
    const range: Range =
      property === 'lightInnerConeAngle'
        ? [0, light.outerConeAngleDeg ?? 89.9]
        : property === 'lightOuterConeAngle'
          ? [Math.max(0.1, light.innerConeAngleDeg ?? 0), 89.9]
          : [property === 'lightRange' ? nearest + 0.01 : 0, Infinity];
    return field({ property }, shown, range);
  }
  if (path.startsWith('model.morphWeight.'))
    return field(
      { property: 'model-morph-weight', modelMorph: path.slice('model.morphWeight.'.length) },
      shown,
      [-4, 4],
    );
  const material = materialParameterName(path);
  if (material !== undefined) {
    const { type, source } = (shown ?? {}) as Partial<MaterialApplicationParameterOverride>;
    if (!['float', 'vec2', 'vec3', 'vec4', 'color'].includes(type ?? '')) return null;
    const value = source?.kind === 'literal' ? source.value : undefined;
    // Material Parameters declare no enforced range. Most factors run from 0 to 1.
    const factor = typeof value === 'number' && value >= 0 && value <= 1;
    return field(
      { property: 'materialParameter', parameter: material },
      value,
      factor ? [0, 1] : ANY,
    );
  }
  if (attachment === 'inputs') {
    const input = mountDeclaration(project, node, path);
    if (!input || !['number', 'vec2', 'vec3', 'color'].includes(input.type)) return null;
    const name = path.slice(7);
    if (feedsPlaybackRate(project, node.composition!.$ref.id, name)) return null;
    return field(
      { property: 'compositionInput', parameter: name },
      input.type === 'color' ? hexColor(shown) : shown,
      [input.min ?? -Infinity, input.max ?? Infinity],
    );
  }
  if (!stageNodeParameterPaths(node, 'motion-track').includes(path)) return null;
  const descriptor = resolveStageParameterPath(path, 'motion-track');
  if (typeof descriptor === 'string') return null;
  const { minimum, exclusiveMinimum, maximum } = descriptor.domain;
  const color = descriptor.type === 'rgb' ? hexColor(shown) : null;
  return field(
    { property: 'stageParameter', parameter: path },
    descriptor.type === 'rgb' ? color && [color.r, color.g, color.b] : shown,
    [
      minimum ?? (exclusiveMinimum === undefined ? -Infinity : exclusiveMinimum + 0.001),
      maximum ?? Infinity,
    ],
  );
}

const round = (value: number) => Number(value.toFixed(6));

/** Scales a color toward black, or lifts black so that the change shows. */
function dimmed(value: Value, amount: number): Value | null {
  const mix = (channels: readonly number[]) =>
    channels.some((channel) => channel > 0)
      ? channels.map((channel) => round(channel * amount))
      : channels.map(() => round(1 - amount));
  if (typeof value === 'string') {
    const { r, g, b } = hexColor(value)!;
    return `#${mix([r, g, b])
      .map((channel) =>
        Math.round(channel * 255)
          .toString(16)
          .padStart(2, '0'),
      )
      .join('')}`;
  }
  if (Array.isArray(value)) return mix(value) as Value;
  if (typeof value !== 'object') return null;
  const [r, g, b] = mix([value.r, value.g, value.b]);
  return { r: r!, g: g!, b: b!, a: value.a };
}

/** A legal value a visible step away from the current one, or null if there is no room. */
function away(value: number, [low, high]: Range): number | null {
  const step = Math.abs(value) * 0.5 || (Number.isFinite(high - low) ? (high - low) / 4 : 1);
  const up = Math.min(high, value + step);
  const down = Math.max(low, value - step);
  const next = round(up - value >= value - down ? up : down);
  return next === value ? null : next;
}

/** Keys of a ready-made shape, or null where the shape does not fit the field. */
function shapeFrames(
  { channel, value, range }: AnimatableField,
  shape: AnimateShape,
  space?: string,
): { durationMs: number; frames: Frame[] } | null {
  const { property, parameter } = channel;
  const isColor =
    (typeof value === 'object' && !Array.isArray(value)) ||
    typeof value === 'string' ||
    (property === 'stageParameter' &&
      Array.isArray(value) &&
      (resolveStageParameterPath(parameter!, 'motion-track') as { type?: string }).type === 'rgb');
  const start = { timeMs: 0, value };
  const smooth = 'sine-in-out' as const;
  switch (shape) {
    case 'keyframes':
      return { durationMs: 1000, frames: [start] };
    case 'pulse': {
      const peak = isColor
        ? dimmed(value, 0.5)
        : typeof value === 'number'
          ? away(value, range)
          : property === 'scale'
            ? ((value as number[]).map((item, axis) =>
                axis === 2 && space !== 'world-3d' ? item : round(item * 1.1),
              ) as Value)
            : null;
      if (peak === null) return null;
      return {
        durationMs: 2000,
        frames: [
          { ...start, easing: smooth },
          { timeMs: 1000, value: peak, easing: smooth },
          { timeMs: 2000, value },
        ],
      };
    }
    case 'flicker': {
      // Toward zero reads as a failing lamp. A value that is already zero flares up instead.
      const toward = typeof value === 'number' ? round(Math.max(range[0], value * 0.2)) : null;
      const other =
        typeof value === 'boolean'
          ? !value
          : isColor
            ? dimmed(value, 0.2)
            : typeof value === 'number'
              ? toward === value || toward! > range[1]
                ? away(value, range)
                : toward
              : null;
      if (other === null) return null;
      return {
        durationMs: 4000,
        frames: [
          start,
          { timeMs: 60, value: other },
          { timeMs: 120, value },
          { timeMs: 200, value: other },
          { timeMs: 260, value },
          { timeMs: 340, value: other },
          { timeMs: 400, value },
        ],
      };
    }
    case 'sway': {
      let sides: [Value, Value] | null = null;
      if (typeof value === 'number') {
        const step =
          Math.abs(value) * 0.5 ||
          (Number.isFinite(range[1] - range[0]) ? (range[1] - range[0]) / 4 : 1);
        const room = Math.min(step, range[1] - value, value - range[0]);
        if (room > 0) sides = [round(value + room), round(value - room)];
      } else if (Array.isArray(value) && (property === 'position' || property === 'rotationDeg')) {
        const axis = property === 'position' ? 0 : 2;
        const step = property === 'rotationDeg' ? 5 : space === 'world-3d' ? 0.1 : 10;
        const move = (by: number) =>
          value.map((item, at) => (at === axis ? round(item + by) : item)) as Value;
        sides = [move(step), move(-step)];
      }
      if (!sides) return null;
      return {
        durationMs: 4000,
        frames: [
          { ...start, easing: 'sine-out' },
          { timeMs: 1000, value: sides[0], easing: smooth },
          { timeMs: 3000, value: sides[1], easing: 'sine-in' },
          { timeMs: 4000, value },
        ],
      };
    }
  }
}

export function fittingShapes(field: AnimatableField, space?: string): AnimateShape[] {
  return animateShapes.filter((shape) => shapeFrames(field, shape, space) !== null);
}

/** A conflict counts with the test values, which the preview uses, and with the defaults. */
function replacedElsewhere(owner: ParameterOwner, path: string): boolean {
  const defaults = owner.composition && {
    ...owner,
    composition: { ...owner.composition, testInputs: {} },
  };
  return [owner, ...(defaults ? [defaults] : [])].some((item) =>
    tracksWriting(item, path).some((track) => !track.additive),
  );
}

export function animateProblem(owner: ParameterOwner, path: string): AnimateProblem | null {
  if ((owner.node.motion?.length ?? 0) >= MAX_AMBIENT_MOTION_ENTRIES) return 'full';
  return replacedElsewhere(owner, path) ? 'conflict' : null;
}

/** An ID such as `lamp-intensity`, from the Node and the field. */
function motionId(node: StageNodeData, path: string, taken: readonly string[]): string {
  const field = path
    .replace(/^model\.morphWeight\./u, '')
    .replace(/^(?:flattenM|m)aterialApplication\.parameters\./u, '')
    .replace(/^[^.]+\./u, '')
    .replace(/Deg$/u, '')
    .replace(/([a-z0-9])([A-Z])/gu, '$1-$2')
    .toLowerCase()
    .replace(/[^a-z0-9]+/gu, '-')
    .replace(/^-|-$/gu, '');
  return uniqueSpatialId(field ? `${node.id}-${field}` : node.id, taken);
}

/** Creates an inline looping track for one field and plays it on the Node. */
export function planAnimate(
  owner: ParameterOwner,
  path: string,
  field: AnimatableField,
  shape: AnimateShape,
): MotionPlan {
  const built = shapeFrames(field, shape, owner.space);
  if (animateProblem(owner, path) || !built)
    throw new Error('This field cannot take a new Motion Track.');
  const entries = owner.node.motion ?? [];
  const id = motionId(owner.node, path, [
    ...owner.motionTracks.map((track) => track.id),
    ...entries.map((entry) => entry.id),
  ]);
  const track = normalizeTrack({
    id,
    durationMs: built.durationMs,
    loop: 'loop',
    root: { type: 'keyframes', target: [...owner.nodePath], ...field.channel, ...built },
  } as InlineTrack);
  return {
    motion: [...entries, { id, track: { kind: 'inline', id } }],
    motionTracks: [...owner.motionTracks, track],
    lane: { track: id, path: [] },
  };
}

export interface AnimateTrackChoice {
  id: string;
  problem: AnimateProblem | null;
}

/** Inline tracks that the Node plays, with the reason why one cannot take the field. */
export function animateTrackChoices(
  owner: ParameterOwner,
  path: string,
  field: AnimatableField,
): AnimateTrackChoice[] {
  const played = new Set(
    owner.node.motion?.flatMap(({ track }) => (track?.kind === 'inline' ? [track.id] : [])),
  );
  return owner.motionTracks.flatMap((track) => {
    if (!played.has(track.id)) return [];
    const additive = track.blend === 'additive';
    const lane = laneFor(owner, field, track);
    const present = tracksWriting(owner, path).some((item) => item.id === track.id);
    const problem =
      additive && (field.channel.property === 'textReveal' || requiresReplace(lane))
        ? 'additive'
        : present || (!additive && replacedElsewhere(owner, path))
          ? 'conflict'
          : null;
    return [{ id: track.id, problem }];
  });
}

function laneFor(owner: ParameterOwner, field: AnimatableField, track: InlineTrack) {
  // An additive track adds to the field, so its neutral key keeps the current pose.
  const neutral = field.channel.property === 'scale' ? 1 : 0;
  const { value } = field;
  const additive = track.blend === 'additive';
  return {
    type: 'keyframes',
    durationMs: track.durationMs,
    target: [...owner.nodePath],
    ...field.channel,
    frames: [
      {
        timeMs: 0,
        value: !additive
          ? value
          : typeof value === 'number'
            ? 0
            : field.channel.property.startsWith('light')
              ? '#000000'
              : Array.isArray(value)
                ? value.map(() => neutral)
                : value,
      },
    ],
  } as KeyframeSegment;
}

/** Adds the field to an inline track that the Node already plays. */
export function planAddToTrack(
  owner: ParameterOwner,
  path: string,
  field: AnimatableField,
  id: string,
): MotionPlan {
  const choice = animateTrackChoices(owner, path, field).find((item) => item.id === id);
  if (!choice || choice.problem) throw new Error('This Motion Track cannot take the field.');
  const track = owner.motionTracks.find((item) => item.id === id)!;
  const lane = laneFor(owner, field, track);
  const children = track.root.type === 'parallel' ? track.root.children : [track.root];
  const next = normalizeTrack({
    ...track,
    root: { type: 'parallel', durationMs: track.durationMs, children: [...children, lane] },
  });
  return {
    motion: owner.node.motion!,
    motionTracks: owner.motionTracks.map((item) => (item === track ? next : item)),
    lane: { track: id, path: [children.length] },
  };
}

function retarget(
  segment: MotionSegmentData,
  change: (target: Target) => Target | null,
): MotionSegmentData | null {
  if ('children' in segment) {
    const children = segment.children.map((child) => retarget(child, change));
    const targets = segment.type === 'stagger' ? segment.targets?.map(change) : undefined;
    if (children.includes(null) || targets?.includes(null)) return null;
    return {
      ...segment,
      children: children as MotionSegmentData[],
      ...(targets ? { targets: targets as Target[] } : {}),
    } as MotionSegmentData;
  }
  const target = change(segment.target);
  return target && { ...segment, target };
}

export type ConvertProblem = 'missing' | 'outside' | 'signal' | 'target';
export interface ConvertPlan {
  motion: AmbientMotionEntryData[];
  motionTracks: InlineTrack[];
  /** The catalog record to create. */
  record?: { id: string; data: MotionTrackData };
  lane?: MotionPlan['lane'];
}

/** True if anything but one entry of the Node plays this inline track. */
function usedElsewhere(owner: ParameterOwner, entryId: string, trackId: string): boolean {
  const names = (value: unknown): boolean => {
    if (typeof value !== 'object' || value === null) return false;
    if ('kind' in value && value.kind === 'inline' && 'id' in value && value.id === trackId)
      return true;
    return Object.values(value).some(names);
  };
  const visit = (nodes: readonly StageNodeData[], parent: readonly string[]): boolean =>
    nodes.some((node) => {
      const path = [...parent, node.id];
      const own = JSON.stringify(path) === JSON.stringify(owner.nodePath);
      return (
        node.motion?.some(
          (entry) =>
            !(own && entry.id === entryId) &&
            entry.track?.kind === 'inline' &&
            entry.track.id === trackId,
        ) || visit(node.children ?? [], path)
      );
    });
  // A Scene names its Stage apart from the track, so any matching name keeps the track.
  return visit(owner.nodes, []) || names(owner.project.scenes);
}

const withTrack = (
  motion: readonly AmbientMotionEntryData[],
  entryId: string,
  track: AmbientMotionEntryData['track'],
) => motion.map((entry) => (entry.id === entryId ? { ...entry, track } : entry));

/** Moves the inline track of one entry to the catalog, where targets follow the playing Node. */
export function planSaveReusable(
  owner: ParameterOwner,
  entryId: string,
): ConvertPlan | ConvertProblem {
  const motion = owner.node.motion ?? [];
  const ref = motion.find((entry) => entry.id === entryId)?.track;
  const track =
    ref?.kind === 'inline' ? owner.motionTracks.find((item) => item.id === ref.id) : undefined;
  if (!track) return 'missing';
  const { nodePath } = owner;
  const root = retarget(track.root, (target) => {
    if (target === 'self') return target;
    if (!nodePath.every((id, index) => target[index] === id)) return null;
    return target.length === nodePath.length ? 'self' : target.slice(nodePath.length);
  });
  if (!root) return 'outside';
  // A typed signal is declared by the Composition that owns the track.
  if (track.markers?.some((marker) => typeof marker.signal === 'object')) return 'signal';
  const { id: _id, ...fields } = track;
  const id = uniqueSpatialId(track.id, Object.keys(owner.project['motion-tracks']));
  return {
    motion: withTrack(motion, entryId, {
      kind: 'record',
      track: { $ref: { collection: 'motion-tracks', id } },
    }),
    motionTracks: usedElsewhere(owner, entryId, track.id)
      ? [...owner.motionTracks]
      : owner.motionTracks.filter((item) => item !== track),
    record: { id, data: motionTrackDataSchema.parse({ kind: 'motion-track', ...fields, root }) },
  };
}

/** Copies the catalog track of one entry into the owner. The catalog record stays as it is. */
export function planLocalCopy(
  owner: ParameterOwner,
  entryId: string,
): ConvertPlan | ConvertProblem {
  const motion = owner.node.motion ?? [];
  const ref = motion.find((entry) => entry.id === entryId)?.track;
  const recordId = ref?.kind === 'record' ? ref.track.$ref.id : undefined;
  const record = recordId === undefined ? undefined : owner.project['motion-tracks'][recordId];
  if (!record) return 'missing';
  const known = new Set(nodeTargets(owner.nodes).map((path) => JSON.stringify(path)));
  const root = retarget(record.data.root, (target) => {
    const path = target === 'self' ? [...owner.nodePath] : [...owner.nodePath, ...target];
    return known.has(JSON.stringify(path)) ? path : null;
  });
  if (!root) return 'target';
  if (record.data.markers?.some((marker) => typeof marker.signal === 'object')) return 'signal';
  const id = uniqueSpatialId(
    record.id,
    owner.motionTracks.map((track) => track.id),
  );
  return {
    motion: withTrack(motion, entryId, { kind: 'inline', id }),
    motionTracks: [...owner.motionTracks, { ...asInlineTrack(id, record.data), root }],
    lane: { track: id, path: [] },
  };
}
