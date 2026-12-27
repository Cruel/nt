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
import { typeAssignable, valueMatches } from './composition-contract-editing';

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
  return { ...segment, children, durationMs: Math.max(segment.durationMs, duration) };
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
    const target = override ?? segment.target;
    if (
      validTargets &&
      !validTargets.some((candidate) => JSON.stringify(candidate) === JSON.stringify(target))
    )
      throw new Error('Motion Track must target an authored local node.');
    let property: string;
    let parameter = '';
    if (segment.type === 'oscillate') {
      if (segment.kind === 'scale' && Math.abs(segment.amplitude) >= 1)
        throw new Error('Scale oscillation amplitude must be less than one.');
      if ((segment.kind === 'parameter') !== !!segment.parameter)
        throw new Error('Parameter oscillation requires a Stage parameter.');
      if (segment.parameter) {
        const found = resolveStageParameterPath(segment.parameter, 'motion-track');
        if (typeof found === 'string' || found.type !== 'number' || segment.space === 'viewport')
          throw new Error('Parameter oscillation requires one numeric local parameter.');
        parameter = segment.parameter;
      }
      property =
        segment.kind === 'parameter'
          ? 'stageParameter'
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
      if ((property === 'materialParameter' || property === 'stageParameter') !== !!parameter)
        throw new Error('Material and Stage parameters require a parameter name.');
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
                  property === 'model-morph-weight' ||
                  property.startsWith('light')
                ? kind !== 'number'
                : property === 'materialParameter'
                  ? kind === 'boolean' || kind === 'string'
                  : kind !== 'vec3'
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
      segment.type === 'keyframes' ? (segment.modelNode ?? segment.modelMorph ?? null) : null,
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
  if (property === 'model-morph-weight') return 0;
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
    } else path.push('motionTracks');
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
