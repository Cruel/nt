import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { changeInlineEntries } from './motion-node-tracks';
import { nodeTreePatches } from './stage-tree-refactoring';
import {
  resolveStageParameterPath,
  stageParameterAccepts,
} from '../../../shared/project-schema/stage-node-attachments';
import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import { useProjectStore } from '@/project/project-store';
import { buildJsonPointer } from '@/project/json-pointer';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import {
  motionTrackSchema,
  motionTrackDataSchema,
  type MotionTrackData,
  type MotionSegmentData,
} from '../../../shared/project-schema/authoring-motion-tracks';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { mountInputValue, typeAssignable, valueMatches } from './composition-contract-editing';

export type InlineTrack = Omit<MotionTrackData, 'kind'> & { id: string };
export type KeyframeSegment = Extract<MotionSegmentData, { type: 'keyframes' }>;
export type Frame = KeyframeSegment['frames'][number];
export type Marker = NonNullable<MotionTrackData['markers']>[number];
export type Target = KeyframeSegment['target'];
export type TrackOwner = { collection: 'stages' | 'compositions' | 'motion-tracks'; id: string };
export const MAX_TIME = 86_400_000;

export function createInlineTrack(id: string, target: Target): InlineTrack {
  return {
    id,
    durationMs: 1000,
    root: {
      type: 'keyframes',
      durationMs: 1000,
      target,
      property: 'position',
      frames: [{ timeMs: 0, value: [0, 0, 0] }],
    },
  };
}

export function nodeTargets(nodes: readonly StageNodeData[], prefix: string[] = []): string[][] {
  return nodes.flatMap((node) => {
    const path = [...prefix, node.id];
    return [path, ...nodeTargets(node.children ?? [], path)];
  });
}

export type AnimatableInputKind = 'number' | 'vec2' | 'vec3' | 'color';
export type MountInput = { name: string; kind: AnimatableInputKind; value: Frame['value'] };

/** The value that keys of a new input lane start from. */
export function inputKindDefault(kind: AnimatableInputKind): Frame['value'] {
  switch (kind) {
    case 'color':
      return { r: 1, g: 1, b: 1, a: 1 };
    case 'vec2':
      return [0, 0];
    case 'vec3':
      return [0, 0, 0];
    default:
      return 0;
  }
}

function inputFrameValue(kind: AnimatableInputKind, value: unknown): Frame['value'] {
  if (kind === 'color') {
    const hex = typeof value === 'string' ? /^#([0-9a-f]{6})([0-9a-f]{2})?$/i.exec(value) : null;
    if (!hex) return inputKindDefault(kind);
    const [r, g, b] = parseHexColor(`#${hex[1]}`);
    return { r: r / 255, g: g / 255, b: b / 255, a: hex[2] ? parseInt(hex[2], 16) / 255 : 1 };
  }
  if (kind === 'number') return typeof value === 'number' ? value : 0;
  return Array.isArray(value) && value.length === (kind === 'vec2' ? 2 : 3)
    ? ([...value] as Frame['value'])
    : inputKindDefault(kind);
}

/** Animatable inputs of a mount with their current values, or null if the target is unknown here. */
export function mountInputs(
  project: AuthoringProject | null,
  nodes: readonly StageNodeData[],
  target: Target,
): MountInput[] | null {
  let found: StageNodeData | undefined;
  let level = nodes;
  for (const id of target === 'self' ? [] : target) {
    found = level.find((node) => node.id === id);
    level = found?.children ?? [];
  }
  if (!found) return null;
  const composition = found.composition && project?.compositions[found.composition.$ref.id]?.data;
  if (!composition) return [];
  return Object.entries(composition.inputs ?? {}).flatMap(([name, input]) => {
    const kind = input.type;
    if (kind !== 'number' && kind !== 'vec2' && kind !== 'vec3' && kind !== 'color') return [];
    return [
      {
        name,
        kind,
        value: inputFrameValue(kind, mountInputValue(found.inputs?.[name], input, project)),
      },
    ];
  });
}

export function editSegment(
  root: MotionSegmentData,
  path: readonly number[],
  edit: (segment: MotionSegmentData) => MotionSegmentData,
): MotionSegmentData {
  if (!path.length) return edit(root);
  if (!('children' in root) || !root.children[path[0]!])
    throw new Error('Motion segment no longer exists.');
  return {
    ...root,
    children: root.children.map((child, i) =>
      i === path[0] ? editSegment(child, path.slice(1), edit) : child,
    ),
  };
}

export function editFrame(
  segment: KeyframeSegment,
  index: number | null,
  next: Frame | null,
): KeyframeSegment {
  if (index !== null && !segment.frames[index]) throw new Error('Keyframe no longer exists.');
  const frames = segment.frames.filter((_, i) => i !== index);
  if (next) {
    if (
      !Number.isSafeInteger(next.timeMs) ||
      next.timeMs < 0 ||
      next.timeMs > MAX_TIME ||
      frames.some((frame) => frame.timeMs === next.timeMs)
    )
      throw new Error('Keyframe time is invalid or already occupied.');
    frames.push(next);
  }
  if (!frames.length) throw new Error('A keyframe segment must contain at least one keyframe.');
  frames.sort((a, b) => a.timeMs - b.timeMs);
  return { ...segment, frames, durationMs: Math.max(segment.durationMs, frames.at(-1)!.timeMs) };
}

export function updateMarker<T extends InlineTrack>(
  track: T,
  index: number | null,
  next: Marker | null,
): T {
  if (index !== null && !track.markers?.[index]) throw new Error('Marker no longer exists.');
  const markers = (track.markers ?? []).filter((_, i) => i !== index);
  if (next) {
    if (
      !next.name.trim() ||
      markers.some((marker) => marker.name === next.name) ||
      !Number.isSafeInteger(next.timeMs) ||
      next.timeMs < 0 ||
      next.timeMs > track.durationMs
    )
      throw new Error('Invalid marker name or time.');
    markers.push(next);
  }
  return { ...track, markers: markers.sort((a, b) => a.timeMs - b.timeMs) };
}

function isColorParameter(path: string): boolean {
  const found = resolveStageParameterPath(path, 'motion-track');
  return typeof found !== 'string' && found.type === 'rgb';
}

export function requiresReplace(segment: MotionSegmentData): boolean {
  if ('children' in segment) return segment.children.some(requiresReplace);
  return (
    segment.type === 'keyframes' &&
    (segment.property === 'visible' ||
      segment.property === 'pivot' ||
      (segment.property === 'stageParameter' && isColorParameter(segment.parameter ?? '')) ||
      segment.frames.some(
        (frame) => typeof frame.value === 'object' && !Array.isArray(frame.value),
      ))
  );
}

function normalizeSegment(segment: MotionSegmentData): MotionSegmentData {
  if (!('children' in segment)) return segment;
  const children = segment.children.map(normalizeSegment);
  const duration =
    segment.type === 'sequence'
      ? children.reduce((sum, child) => sum + child.durationMs, 0)
      : segment.type === 'stagger' && segment.targets?.length
        ? (segment.targets.length - 1) * segment.stepMs + (children[0]?.durationMs ?? 0)
        : Math.max(
            0,
            ...children.map(
              (child, i) =>
                child.durationMs + (segment.type === 'stagger' ? i * segment.stepMs : 0),
            ),
          );
  const hasClipTiming = (child: MotionSegmentData): boolean =>
    'children' in child
      ? child.children.some(hasClipTiming)
      : child.type === 'wait' || child.type === 'modelClip';
  const durationMs =
    segment.type === 'sequence' && children.some(hasClipTiming)
      ? duration
      : Math.max(segment.durationMs, duration);
  return { ...segment, children, durationMs };
}

export function normalizeTrack(track: InlineTrack): InlineTrack {
  const root = normalizeSegment(track.root);
  const next = {
    ...track,
    root,
    durationMs: root.durationMs,
    ...(requiresReplace(root) && track.blend === 'additive' ? { blend: 'replace' as const } : {}),
  };
  const parsed = motionTrackSchema.parse(next);
  validateTimeline(parsed);
  return parsed;
}

/** Reject edits that would introduce invalid timing or writers before native
 * publication. Native Project validation remains the final schema authority. */
function validateTimeline(track: InlineTrack, validTargets?: readonly Target[]) {
  if (track.durationMs === 0 && track.loop && track.loop !== 'once')
    throw new Error('Looping tracks require a positive duration.');
  let segments = 0;
  let frames = 0;
  const writers: { channel: string; start: number; end: number }[] = [];
  const names = new Set<string>();
  if ('children' in track.root && !track.root.children.length && !track.markers?.length)
    throw new Error('A Motion Track without segments requires a marker.');
  for (const marker of track.markers ?? []) {
    if (names.has(marker.name) || marker.timeMs > track.durationMs || !marker.name.trim())
      throw new Error('Marker names must be unique and times must be within the track.');
    names.add(marker.name);
    if (
      typeof marker.signal === 'object' &&
      ((track.loop ?? 'once') !== 'once' || marker.payload !== undefined)
    )
      throw new Error('Typed Composition signals require once playback and no scalar payload.');
  }
  function walk(
    segment: MotionSegmentData,
    start: number,
    depth: number,
    override?: Target,
    count = true,
  ) {
    if (depth > 16 || (count && ++segments > 64))
      throw new Error('Motion segment complexity limit exceeded.');
    if ('children' in segment) {
      if (segment.type === 'stagger' && segment.targets?.length) {
        if (segment.children.length !== 1 || 'children' in segment.children[0]!)
          throw new Error('A target-list stagger requires one leaf segment.');
        segment.targets.forEach((target, i) =>
          walk(
            segment.children[0]!,
            start + i * segment.stepMs,
            depth + 1,
            target,
            count && i === 0,
          ),
        );
      } else {
        let offset = 0;
        segment.children.forEach((child, i) => {
          walk(
            child,
            start + (segment.type === 'stagger' ? i * segment.stepMs : offset),
            depth + 1,
            undefined,
            count,
          );
          if (segment.type === 'sequence') offset += child.durationMs;
        });
      }
      return;
    }
    if (segment.type === 'wait') return;
    const target = override ?? segment.target;
    if (
      validTargets &&
      !validTargets.some((candidate) => JSON.stringify(candidate) === JSON.stringify(target))
    )
      throw new Error('Motion Track must target an authored local node.');
    if (segment.type === 'modelClip') {
      if (
        (segment.fadeInMs ?? 0) > segment.durationMs ||
        (segment.fadeOutMs ?? 0) > segment.durationMs
      )
        throw new Error('Clip fade must fit within the clip segment.');
      return;
    }
    let property: string;
    let parameter = '';
    if (segment.type === 'oscillate') {
      if (segment.kind === 'scale' && Math.abs(segment.amplitude) >= 1)
        throw new Error('Scale oscillation amplitude must be less than one.');
      if (
        (segment.kind === 'parameter' || segment.kind === 'compositionInput') !==
        !!segment.parameter
      )
        throw new Error('Parameter and input oscillation require a name.');
      if (segment.kind === 'compositionInput' && segment.space === 'viewport')
        throw new Error('Input oscillation requires local space.');
      if (segment.kind === 'compositionInput') parameter = segment.parameter!;
      else if (segment.parameter) {
        const found = resolveStageParameterPath(segment.parameter, 'motion-track');
        if (typeof found === 'string' || found.type !== 'number' || segment.space === 'viewport')
          throw new Error('Parameter oscillation requires one numeric local parameter.');
        parameter = segment.parameter;
      }
      property =
        segment.kind === 'parameter'
          ? 'stageParameter'
          : segment.kind === 'compositionInput'
            ? 'compositionInput'
            : segment.kind === 'scale'
              ? 'scale'
              : 'position';
    } else {
      property = segment.property;
      parameter = segment.parameter ?? '';
      if (segment.modelNode && !['position', 'rotationDeg', 'scale'].includes(property))
        throw new Error('Model Node lanes support local position, rotation and scale only.');
      if ((property === 'model-morph-weight') !== !!segment.modelMorph)
        throw new Error('Model morph lanes require a morph key.');
      if (
        (property === 'materialParameter' ||
          property === 'stageParameter' ||
          property === 'compositionInput') !== !!parameter
      )
        throw new Error('Parameters and Composition inputs require a name.');
      if (
        property === 'compositionInput' &&
        track.blend === 'additive' &&
        segment.frames.some(({ value }) => typeof value === 'object' && !Array.isArray(value))
      )
        throw new Error('Color inputs require replace blend.');
      const descriptor =
        property === 'stageParameter' ? resolveStageParameterPath(parameter, 'motion-track') : null;
      if (typeof descriptor === 'string') throw new Error('Unknown Stage parameter.');
      if (property === 'textReveal' && track.blend === 'additive')
        throw new Error('Text reveal requires replace blend.');
      if (descriptor?.type === 'rgb' && track.blend === 'additive')
        throw new Error('Color parameters require replace blend.');
      if (count) frames += segment.frames.length;
      if (frames > 256) throw new Error('Motion keyframe count exceeds 256.');
      let previous = -1;
      const valueKind = (value: Frame['value']) =>
        Array.isArray(value) ? `vec${value.length}` : typeof value;
      const firstKind = valueKind(segment.frames[0]!.value);
      for (const frame of segment.frames) {
        const kind = valueKind(frame.value);
        if (frame.timeMs <= previous || frame.timeMs > segment.durationMs || kind !== firstKind)
          throw new Error(
            'Keyframe times must be strictly increasing and values must have the same type.',
          );
        previous = frame.timeMs;
        if (descriptor) {
          if (kind !== { number: 'number', vector2: 'vec2', rgb: 'vec3' }[descriptor.type])
            throw new Error('Keyframe value does not match its property.');
          if (
            track.blend !== 'additive' &&
            !stageParameterAccepts(descriptor, frame.value as number | number[])
          )
            throw new Error('Stage parameter value is outside its range.');
          continue;
        }
        if (
          property === 'visible'
            ? kind !== 'boolean'
            : property === 'lightColor' || property === 'lightGroundColor'
              ? typeof frame.value !== 'string' || !/^#[0-9a-fA-F]{6}$/.test(frame.value)
              : property === 'opacity' ||
                  property === 'textReveal' ||
                  property === 'characterExpression' ||
                  property === 'model-morph-weight' ||
                  property.startsWith('light')
                ? kind !== 'number'
                : property === 'materialParameter'
                  ? kind === 'boolean' || kind === 'string'
                  : property === 'compositionInput'
                    ? !['number', 'vec2', 'vec3', 'object'].includes(kind)
                    : kind !== (property === 'gazeEyeOffset' ? 'vec2' : 'vec3')
        )
          throw new Error('Keyframe value does not match its property.');
        if (
          property === 'textReveal' &&
          typeof frame.value === 'number' &&
          (frame.value < 0 || frame.value > 1)
        )
          throw new Error('Text reveal values must be in [0, 1].');
        if (
          property === 'scale' &&
          Array.isArray(frame.value) &&
          frame.value.some((value) => value === 0)
        )
          throw new Error('Scale values must be nonzero.');
      }
    }
    const channel = JSON.stringify([
      target,
      segment.type === 'keyframes'
        ? (segment.modelNode ?? segment.modelMorph ?? segment.expression ?? null)
        : null,
      property,
      parameter,
    ]);
    const end = start + segment.durationMs;
    for (const writer of writers) {
      if (channel !== writer.channel) continue;
      const overlap = start < writer.end && writer.start < end;
      const instant = start === end || writer.start === writer.end;
      if (overlap || (instant && start <= writer.end && writer.start <= end))
        throw new Error(
          'Motion segments cannot have overlapping writers on the same node and property.',
        );
    }
    writers.push({ channel, start, end });
  }
  walk(track.root, 0, 1);
}

export const properties = [
  'position',
  'rotationDeg',
  'scale',
  'pivot',
  'visible',
  'opacity',
  'textReveal',
  'materialParameter',
  'stageParameter',
  'compositionInput',
  'lightColor',
  'lightGroundColor',
  'lightIntensity',
  'lightRange',
  'lightInnerConeAngle',
  'lightOuterConeAngle',
] as const;
export const easingPresets = [
  'linear',
  ...[
    'quadratic',
    'cubic',
    'quartic',
    'quintic',
    'sine',
    'exponential',
    'circular',
    'back',
    'bounce',
    'elastic',
  ].flatMap((family) => ['in', 'out', 'in-out'].map((direction) => `${family}-${direction}`)),
] as NonNullable<Extract<Frame['easing'], string>>[];

export function initialFrameValue(property: KeyframeSegment['property']): Frame['value'] {
  if (property === 'model-morph-weight' || property === 'characterExpression') return 0;
  if (property === 'gazeEyeOffset') return [0, 0];
  if (property === 'visible') return true;
  if (property === 'lightColor' || property === 'lightGroundColor') return '#ffffff';
  if (property.startsWith('light')) return property === 'lightRange' ? 10 : 1;
  if (property === 'opacity' || property === 'materialParameter' || property === 'textReveal')
    return 1;
  return property === 'scale' ? [1, 1, 1] : [0, 0, 0];
}

export async function commitMotionTracks(
  owner: TrackOwner,
  before: readonly InlineTrack[],
  after: readonly InlineTrack[],
  label: string,
) {
  const initial = useProjectStore.getState();
  const next = after.map((track) => (before.includes(track) ? track : normalizeTrack(track)));
  if (new Set(next.map((track) => track.id)).size !== next.length)
    throw new Error('Motion Track IDs must be unique.');
  const result = await projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const spatial =
      owner.collection === 'motion-tracks'
        ? null
        : spatialEditOwner(latest.admittedProject, owner.collection, owner.id);
    const record =
      owner.collection === 'motion-tracks'
        ? latest.admittedProject?.['motion-tracks'][owner.id]
        : spatial?.record;
    if (!record || latest.projectInstanceId !== initial.projectInstanceId)
      throw new Error('Motion Track owner changed.');
    const current =
      record.data.kind === 'motion-track'
        ? [asInlineTrack(record.id, record.data)]
        : (record.data.motionTracks ?? []);
    if (!jsonValuesEqual(toJsonValue(current), toJsonValue(before)))
      throw new Error('Motion Tracks changed before the edit was applied.');
    for (const track of next) {
      if (before.includes(track)) continue;
      if (record.data.kind !== 'motion-track') {
        validateTimeline(track, nodeTargets(record.data.nodes));
        for (const marker of track.markers ?? []) {
          if (typeof marker.signal !== 'object') continue;
          if (record.data.kind !== 'composition')
            throw new Error('Typed signals require a Composition owner.');
          const fields = record.data.signals?.[marker.signal.name];
          if (!fields || Object.keys(fields).length !== Object.keys(marker.signal.payload).length)
            throw new Error('Signal payload must match a declared Composition signal.');
          for (const [name, field] of Object.entries(fields)) {
            const source = marker.signal.payload[name];
            const input =
              source && 'input' in source ? record.data.inputs?.[source.input] : undefined;
            if (
              !source ||
              ('input' in source
                ? !input || !typeAssignable(input, field)
                : !valueMatches(field, source.literal, latest.admittedProject!))
            )
              throw new Error(`Invalid signal payload '${name}'.`);
          }
        }
      }
    }
    let value: unknown = next;
    const path = spatial ? [...spatial.dataPath] : [owner.collection, owner.id, 'data'];
    if (owner.collection === 'motion-tracks') {
      if (next.length !== 1 || next[0]!.id !== owner.id)
        throw new Error('A preset owns exactly one Motion Track.');
      const { id: _id, ...fields } = next[0]!;
      value = motionTrackDataSchema.parse({ kind: 'motion-track', ...fields });
    } else {
      // An entry names its track by ID, so it follows a rename and leaves with a deleted track.
      const changes = new Map<string, string | null>();
      before.forEach((track, index) => {
        if (next.some((item) => item.id === track.id)) return;
        changes.set(track.id, next.length === before.length ? next[index]!.id : null);
      });
      const nodes = changeInlineEntries(spatial!.record.data.nodes, changes);
      const tree = nodeTreePatches(spatial!, { nodes, motionTracks: next as InlineTrack[] });
      if (tree.length > 1)
        return {
          type: 'project.applyPatch' as const,
          label,
          payload: tree,
          originSaveUnitId: spatial!.saveUnitId,
          persistencePolicy: 'manual-save' as const,
        };
      path.push('motionTracks');
    }
    return defaultProjectFieldCommand(
      {
        path: buildJsonPointer(path),
        saveUnitId: spatial?.saveUnitId ?? recordSaveUnitId(owner.collection, owner.id),
        label,
      },
      toJsonValue(JSON.parse(JSON.stringify(value))),
    );
  });
  if (!result.ok) throw new Error(result.diagnostics[0]?.message ?? 'Motion Track edit rejected.');
}

export function asInlineTrack(id: string, data: MotionTrackData): InlineTrack {
  const { kind: _kind, ...fields } = data;
  return { id, ...fields };
}

export type KeyRef = { path: number[]; timeMs: number };
export type CopiedKey = {
  path: number[];
  relativeTimeMs: number;
  value: Frame['value'];
  easing?: Frame['easing'];
};
export type MotionLane = {
  id: string;
  path: number[];
  treePath: number[];
  startOffsetMs: number;
  label: string;
  target: Target;
  editable: boolean;
  readOnlyReason?: 'shared' | 'stagger' | 'oscillate';
  segment: Extract<MotionSegmentData, { target: Target }>;
};

export const keyRefId = (ref: KeyRef) => `${JSON.stringify(ref.path)}@${ref.timeMs}`;

function resolveTargetLabel(_nodes: readonly StageNodeData[], target: Target): string {
  return target === 'self' ? 'self' : target.join(' / ');
}

function laneFieldLabel(segment: MotionLane['segment']): string {
  if (segment.type === 'modelClip') return segment.clip ?? segment.clipAsset.$ref.id;
  if (segment.type === 'oscillate') {
    return `${segment.parameter ?? segment.kind} oscillation`;
  }
  const selector = segment.expression ?? segment.modelMorph ?? segment.modelNode;
  const suffix = selector ? ` / ${selector}` : '';
  return `${segment.property}${suffix}${segment.parameter ? ` / ${segment.parameter}` : ''}`;
}

export function extractTrackLanes(
  root: MotionSegmentData,
  nodes: readonly StageNodeData[] = [],
): MotionLane[] {
  const lanes: MotionLane[] = [];
  function walk(
    segment: MotionSegmentData,
    path: number[],
    treePath: number[],
    offset: number,
    targetOverride?: Target,
    readOnlyReason?: MotionLane['readOnlyReason'],
  ) {
    if ('children' in segment) {
      if (segment.type === 'stagger' && segment.targets?.length) {
        const template = segment.children[0];
        if (!template) return;
        segment.targets.forEach((target, i) => {
          walk(template, [...path, 0], path, offset + i * segment.stepMs, target, 'shared');
        });
        return;
      }
      let childOffset = offset;
      segment.children.forEach((child, i) => {
        const nextOffset = segment.type === 'stagger' ? offset + i * segment.stepMs : childOffset;
        walk(
          child,
          [...path, i],
          segment.type === 'stagger' ? path : [...path, i],
          nextOffset,
          targetOverride,
          readOnlyReason ?? (segment.type === 'stagger' ? 'stagger' : undefined),
        );
        if (segment.type === 'sequence') childOffset += child.durationMs;
      });
      return;
    }
    if (segment.type === 'wait') return;
    const target = targetOverride ?? segment.target;
    const reason = readOnlyReason ?? (segment.type === 'oscillate' ? 'oscillate' : undefined);
    lanes.push({
      id: `${JSON.stringify(path)}@${offset}:${JSON.stringify(target)}`,
      path,
      treePath,
      startOffsetMs: offset,
      label: `${resolveTargetLabel(nodes, target)} · ${laneFieldLabel(segment)}`,
      target,
      editable: !reason && segment.type === 'keyframes',
      ...(reason ? { readOnlyReason: reason } : {}),
      segment,
    });
  }
  walk(root, [], [], 0);
  return lanes;
}

function solveCubicBezierY(x: number, x1: number, y1: number, x2: number, y2: number): number {
  const cx = 3 * x1;
  const bx = 3 * (x2 - x1) - cx;
  const ax = 1 - cx - bx;
  const cy = 3 * y1;
  const by = 3 * (y2 - y1) - cy;
  const ay = 1 - cy - by;
  const sampleX = (t: number) => ((ax * t + bx) * t + cx) * t;
  const sampleDX = (t: number) => (3 * ax * t + 2 * bx) * t + cx;
  const sampleY = (t: number) => ((ay * t + by) * t + cy) * t;
  let t = x;
  for (let i = 0; i < 8; i += 1) {
    const err = sampleX(t) - x;
    if (Math.abs(err) < 1e-6) break;
    const dx = sampleDX(t);
    if (Math.abs(dx) < 1e-6) break;
    t -= err / dx;
  }
  t = Math.max(0, Math.min(1, t));
  return sampleY(t);
}

function easeOutBounce(x: number): number {
  const n1 = 7.5625;
  const d1 = 2.75;
  if (x < 1 / d1) return n1 * x * x;
  if (x < 2 / d1) return n1 * (x -= 1.5 / d1) * x + 0.75;
  if (x < 2.5 / d1) return n1 * (x -= 2.25 / d1) * x + 0.9375;
  return n1 * (x -= 2.625 / d1) * x + 0.984375;
}

function evaluatePresetIn(family: string, t: number): number {
  switch (family) {
    case 'quadratic':
      return t * t;
    case 'cubic':
      return t * t * t;
    case 'quartic':
      return t * t * t * t;
    case 'quintic':
      return t * t * t * t * t;
    case 'sine':
      return 1 - Math.cos((t * Math.PI) / 2);
    case 'exponential':
      return t === 0 ? 0 : 2 ** (10 * t - 10);
    case 'circular':
      return 1 - Math.sqrt(Math.max(0, 1 - t * t));
    case 'back': {
      const c1 = 1.70158;
      return (c1 + 1) * t * t * t - c1 * t * t;
    }
    case 'bounce':
      return 1 - easeOutBounce(1 - t);
    case 'elastic':
      if (t === 0 || t === 1) return t;
      return -(2 ** (10 * t - 10)) * Math.sin(((t * 10 - 10.75) * 2 * Math.PI) / 3);
    default:
      return t;
  }
}

export function evaluateEasing(easing: Frame['easing'] | undefined, u: number): number {
  const t = Math.max(0, Math.min(1, u));
  if (!easing || easing === 'linear') return t;
  if (typeof easing === 'object') {
    return solveCubicBezierY(t, easing.x1, easing.y1, easing.x2, easing.y2);
  }
  const match = /^([a-z]+)-(in-out|in|out)$/.exec(easing);
  if (!match) return t;
  const [, family, dir] = match;
  if (dir === 'in') return evaluatePresetIn(family!, t);
  if (dir === 'out') return 1 - evaluatePresetIn(family!, 1 - t);
  return t < 0.5
    ? evaluatePresetIn(family!, t * 2) / 2
    : 1 - evaluatePresetIn(family!, 2 - t * 2) / 2;
}

function parseHexColor(hex: string): [number, number, number] {
  return [
    parseInt(hex.slice(1, 3), 16),
    parseInt(hex.slice(3, 5), 16),
    parseInt(hex.slice(5, 7), 16),
  ];
}

function formatHexColor(r: number, g: number, b: number): string {
  const byte = (v: number) =>
    Math.max(0, Math.min(255, Math.round(v)))
      .toString(16)
      .padStart(2, '0');
  return `#${byte(r)}${byte(g)}${byte(b)}`;
}

function cloneValue(value: Frame['value']): Frame['value'] {
  if (Array.isArray(value)) return [...value] as Frame['value'];
  if (typeof value === 'object' && value !== null) return { ...value };
  return value;
}

const srgbToLinear = (c: number) => (c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4);
const linearToSrgb = (c: number) => (c <= 0.0031308 ? c * 12.92 : 1.055 * c ** (1 / 2.4) - 0.055);

function interpolateValue(
  a: Frame['value'],
  b: Frame['value'],
  t: number,
  linearLight = false,
): Frame['value'] {
  const channel = (from: number, to: number) => {
    if (!linearLight) return from + (to - from) * t;
    const linear = srgbToLinear(from) + (srgbToLinear(to) - srgbToLinear(from)) * t;
    return linearToSrgb(Math.max(0, Math.min(1, linear)));
  };
  if (typeof a === 'boolean') return a;
  if (typeof a === 'number' && typeof b === 'number') return a + (b - a) * t;
  if (Array.isArray(a) && Array.isArray(b)) {
    return a.map((v, i) => channel(v, b[i] ?? v)) as Frame['value'];
  }
  if (typeof a === 'string' && typeof b === 'string' && /^#[0-9a-fA-F]{6}$/.test(a)) {
    const ca = parseHexColor(a);
    const cb = parseHexColor(b);
    return formatHexColor(
      255 * channel(ca[0] / 255, cb[0] / 255),
      255 * channel(ca[1] / 255, cb[1] / 255),
      255 * channel(ca[2] / 255, cb[2] / 255),
    );
  }
  if (typeof a === 'object' && a !== null && typeof b === 'object' && b !== null) {
    const oa = a as { r: number; g: number; b: number; a: number };
    const ob = b as { r: number; g: number; b: number; a: number };
    return {
      r: channel(oa.r, ob.r),
      g: channel(oa.g, ob.g),
      b: channel(oa.b, ob.b),
      a: oa.a + (ob.a - oa.a) * t,
    };
  }
  return cloneValue(a);
}

/** Evaluates a keyframe segment using outgoing easing, matching the C++ runtime. */
export function sampleKeyframeSegment(
  segment: KeyframeSegment,
  localTimeMs: number,
): Frame['value'] {
  const { frames } = segment;
  const first = frames[0]!;
  if (localTimeMs <= first.timeMs) return cloneValue(first.value);
  const last = frames.at(-1)!;
  if (localTimeMs >= last.timeMs) return cloneValue(last.value);
  for (let i = 0; i < frames.length - 1; i += 1) {
    const a = frames[i]!;
    const b = frames[i + 1]!;
    if (localTimeMs <= b.timeMs) {
      if (typeof a.value === 'boolean') return a.value;
      const u = (localTimeMs - a.timeMs) / Math.max(1, b.timeMs - a.timeMs);
      const t = evaluateEasing(a.easing, u);
      return interpolateValue(
        a.value,
        b.value,
        t,
        segment.property === 'lightColor' ||
          segment.property === 'lightGroundColor' ||
          (segment.property === 'compositionInput' && !Array.isArray(a.value)) ||
          (segment.property === 'stageParameter' && Array.isArray(a.value) && a.value.length === 3),
      );
    }
  }
  return cloneValue(last.value);
}

const GRID_STEPS = [
  1, 5, 10, 25, 50, 100, 250, 500, 1000, 2000, 5000, 10_000, 30_000, 60_000, 300_000, 600_000,
];

export function computeGridStep(spanMs: number): number {
  const target = Math.max(1, spanMs) / 8;
  for (const step of GRID_STEPS) {
    if (step >= target) return step;
  }
  return GRID_STEPS.at(-1)!;
}

export function snapTime(
  rawMs: number,
  options: {
    stepMs: number;
    candidates: readonly number[];
    thresholdMs: number;
    bypass?: boolean;
    maxTime?: number;
  },
): number {
  const max = options.maxTime ?? MAX_TIME;
  const clamped = Math.max(0, Math.min(max, Math.round(rawMs)));
  if (options.bypass) return clamped;
  let best = clamped;
  let bestDist = options.thresholdMs + 1;
  for (const candidate of options.candidates) {
    const dist = Math.abs(candidate - rawMs);
    if (dist <= options.thresholdMs && dist < bestDist) {
      bestDist = dist;
      best = Math.max(0, Math.min(max, Math.round(candidate)));
    }
  }
  if (bestDist <= options.thresholdMs) return best;
  const step = Math.max(1, options.stepMs);
  return Math.max(0, Math.min(max, Math.round(rawMs / step) * step));
}

export function minTrackDuration(track: InlineTrack): number {
  let min = 0;
  for (const marker of track.markers ?? []) min = Math.max(min, marker.timeMs);
  function walk(segment: MotionSegmentData, offset: number) {
    if ('children' in segment) {
      if (segment.type === 'stagger' && segment.targets?.length) {
        const template = segment.children[0];
        if (!template) return;
        segment.targets.forEach((_, i) => walk(template, offset + i * segment.stepMs));
        return;
      }
      let childOffset = offset;
      segment.children.forEach((child, i) => {
        walk(child, segment.type === 'stagger' ? offset + i * segment.stepMs : childOffset);
        if (segment.type === 'sequence') childOffset += child.durationMs;
      });
      return;
    }
    if (segment.type === 'keyframes') {
      const last = segment.frames.at(-1);
      if (last) min = Math.max(min, offset + last.timeMs);
    } else {
      min = Math.max(min, offset + segment.durationMs);
    }
  }
  walk(track.root, 0);
  if (track.loop && track.loop !== 'once') min = Math.max(1, min);
  return min;
}

export function resizeTrackDuration(track: InlineTrack, nextDurationMs: number): InlineTrack {
  if (!Number.isSafeInteger(nextDurationMs) || nextDurationMs < 0 || nextDurationMs > MAX_TIME) {
    throw new Error('Track duration must be an integer between 0 and 86400000 ms.');
  }
  const min = minTrackDuration(track);
  if (nextDurationMs < min) {
    throw new Error(`Cannot shorten track below ${min} ms without removing keys or markers.`);
  }
  const clampRoot = (segment: MotionSegmentData): MotionSegmentData => {
    if (!('children' in segment)) {
      return { ...segment, durationMs: nextDurationMs };
    }
    if (segment.type === 'parallel') {
      return {
        ...segment,
        durationMs: nextDurationMs,
        children: segment.children.map((child) =>
          child.durationMs > nextDurationMs && child.type === 'keyframes'
            ? { ...child, durationMs: Math.max(nextDurationMs, child.frames.at(-1)?.timeMs ?? 0) }
            : child,
        ),
      };
    }
    return { ...segment, durationMs: nextDurationMs };
  };
  return { ...track, durationMs: nextDurationMs, root: clampRoot(track.root) };
}

function getSegmentAt(root: MotionSegmentData, path: readonly number[]): MotionSegmentData | null {
  let current: MotionSegmentData = root;
  for (const index of path) {
    if (!('children' in current) || !current.children[index]) return null;
    current = current.children[index]!;
  }
  return current;
}

export function addKeyframeAtTime(
  track: InlineTrack,
  path: readonly number[],
  localTimeMs: number,
): InlineTrack {
  const segment = getSegmentAt(track.root, path);
  if (!segment || segment.type !== 'keyframes') {
    throw new Error('Cannot add a keyframe to this segment.');
  }
  const timeMs = Math.max(0, Math.min(MAX_TIME, Math.round(localTimeMs)));
  if (segment.frames.some((frame) => frame.timeMs === timeMs)) {
    throw new Error(`A keyframe already exists at ${timeMs} ms.`);
  }
  const value = sampleKeyframeSegment(segment, timeMs);
  const root = editSegment(track.root, path, (target) =>
    target.type === 'keyframes' ? editFrame(target, null, { timeMs, value }) : target,
  );
  return { ...track, root };
}

/** Adds a lane that plays beside everything already in the track. */
export function addLane(
  track: InlineTrack,
  lane: MotionSegmentData,
): { track: InlineTrack; path: number[] } {
  const { root, durationMs } = track;
  const children = root.type === 'parallel' ? root.children : [root];
  return {
    track: normalizeTrack({
      ...track,
      root: { type: 'parallel', durationMs, children: [...children, lane] },
    }),
    path: [children.length],
  };
}

export function setKeyEasing(
  track: InlineTrack,
  path: readonly number[],
  timeMs: number,
  easing: Frame['easing'],
): InlineTrack {
  const root = editSegment(track.root, path, (target) => {
    if (target.type !== 'keyframes') return target;
    const index = target.frames.findIndex((frame) => frame.timeMs === timeMs);
    if (index < 0) throw new Error('Keyframe no longer exists.');
    const nextFrame: Frame = { ...target.frames[index]! };
    if (easing === undefined) delete nextFrame.easing;
    else nextFrame.easing = easing;
    return editFrame(target, index, nextFrame);
  });
  return { ...track, root };
}

export function applyMultiKeyMove(
  track: InlineTrack,
  keys: readonly KeyRef[],
  deltaMs: number,
): InlineTrack {
  const delta = Math.round(deltaMs);
  if (!keys.length || delta === 0) return track;
  const byPath = new Map<string, { path: number[]; times: Set<number> }>();
  for (const key of keys) {
    const id = JSON.stringify(key.path);
    const entry = byPath.get(id) ?? { path: key.path, times: new Set<number>() };
    entry.times.add(key.timeMs);
    byPath.set(id, entry);
  }
  let root = track.root;
  for (const { path, times } of byPath.values()) {
    root = editSegment(root, path, (target) => {
      if (target.type !== 'keyframes') return target;
      const moved: Frame[] = [];
      const stayed: Frame[] = [];
      for (const frame of target.frames) {
        if (times.has(frame.timeMs)) {
          const nextTime = frame.timeMs + delta;
          if (!Number.isSafeInteger(nextTime) || nextTime < 0 || nextTime > MAX_TIME) {
            throw new Error('Keyframe time is outside the valid range.');
          }
          moved.push({ ...frame, timeMs: nextTime });
        } else {
          stayed.push(frame);
        }
      }
      if (moved.length !== times.size) throw new Error('Keyframe no longer exists.');
      const occupied = new Set(stayed.map((frame) => frame.timeMs));
      for (const frame of moved) {
        if (occupied.has(frame.timeMs)) {
          throw new Error(`Keyframe time ${frame.timeMs} ms is already occupied.`);
        }
        occupied.add(frame.timeMs);
      }
      const frames = [...stayed, ...moved].sort((a, b) => a.timeMs - b.timeMs);
      return {
        ...target,
        frames,
        durationMs: Math.max(target.durationMs, frames.at(-1)!.timeMs),
      };
    });
  }
  return { ...track, root };
}

export function deleteSelectedKeys(track: InlineTrack, keys: readonly KeyRef[]): InlineTrack {
  if (!keys.length) return track;
  const byPath = new Map<string, { path: number[]; times: Set<number> }>();
  for (const key of keys) {
    const id = JSON.stringify(key.path);
    const entry = byPath.get(id) ?? { path: key.path, times: new Set<number>() };
    entry.times.add(key.timeMs);
    byPath.set(id, entry);
  }
  let root = track.root;
  for (const { path, times } of byPath.values()) {
    root = editSegment(root, path, (target) => {
      if (target.type !== 'keyframes') return target;
      const frames = target.frames.filter((frame) => !times.has(frame.timeMs));
      if (!frames.length) throw new Error('A keyframe segment must contain at least one keyframe.');
      return { ...target, frames };
    });
  }
  return { ...track, root };
}

function editableLanes(track: InlineTrack) {
  return new Map(
    extractTrackLanes(track.root)
      .filter((lane) => lane.editable)
      .map((lane) => [JSON.stringify(lane.path), lane]),
  );
}

export function copyKeysFromTrack(track: InlineTrack, keys: readonly KeyRef[]): CopiedKey[] {
  const raw: { path: number[]; timeMs: number; value: Frame['value']; easing?: Frame['easing'] }[] =
    [];
  const lanes = editableLanes(track);
  for (const key of keys) {
    const lane = lanes.get(JSON.stringify(key.path));
    if (!lane || lane.segment.type !== 'keyframes') continue;
    const { segment } = lane;
    const frame = segment.frames.find((candidate) => candidate.timeMs === key.timeMs);
    if (!frame) continue;
    raw.push({
      path: [...key.path],
      timeMs: lane.startOffsetMs + frame.timeMs,
      value: cloneValue(frame.value),
      ...(frame.easing !== undefined ? { easing: frame.easing } : {}),
    });
  }
  if (!raw.length) return [];
  const origin = Math.min(...raw.map((item) => item.timeMs));
  return raw.map((item) => ({
    path: item.path,
    relativeTimeMs: item.timeMs - origin,
    value: item.value,
    ...(item.easing !== undefined ? { easing: item.easing } : {}),
  }));
}

export function pasteKeys(
  track: InlineTrack,
  copied: readonly CopiedKey[],
  pasteTimeMs: number,
): { track: InlineTrack; pasted: KeyRef[] } {
  if (!copied.length) return { track, pasted: [] };
  const base = Math.max(0, Math.round(pasteTimeMs));
  const byPath = new Map<string, { path: number[]; items: CopiedKey[] }>();
  for (const item of copied) {
    const id = JSON.stringify(item.path);
    const entry = byPath.get(id) ?? { path: item.path, items: [] };
    entry.items.push(item);
    byPath.set(id, entry);
  }
  let root = track.root;
  const pasted: KeyRef[] = [];
  const lanes = editableLanes(track);
  for (const [id, { path, items }] of byPath) {
    const lane = lanes.get(id);
    if (!lane) throw new Error('The destination lane is unavailable.');
    root = editSegment(root, path, (target) => {
      if (target.type !== 'keyframes') return target;
      const occupied = new Set(target.frames.map((frame) => frame.timeMs));
      const added: Frame[] = [];
      for (const item of items) {
        const timeMs = base + item.relativeTimeMs - lane.startOffsetMs;
        if (!Number.isSafeInteger(timeMs) || timeMs < 0 || timeMs > MAX_TIME) {
          throw new Error('Pasted keyframe time is outside the valid range.');
        }
        if (occupied.has(timeMs)) {
          throw new Error(`Cannot paste onto occupied time ${timeMs} ms.`);
        }
        occupied.add(timeMs);
        added.push({
          timeMs,
          value: cloneValue(item.value),
          ...(item.easing !== undefined ? { easing: item.easing } : {}),
        });
        pasted.push({ path: [...path], timeMs });
      }
      const frames = [...target.frames, ...added].sort((a, b) => a.timeMs - b.timeMs);
      return {
        ...target,
        frames,
        durationMs: Math.max(target.durationMs, frames.at(-1)!.timeMs),
      };
    });
  }
  const next = normalizeTrack({ ...track, root });
  const after = editableLanes(next);
  for (const id of byPath.keys())
    if (after.get(id)?.startOffsetMs !== lanes.get(id)?.startOffsetMs)
      throw new Error('Pasting these keys would shift another selected lane.');
  return { track: next, pasted };
}
