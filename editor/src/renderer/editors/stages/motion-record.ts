import type { CommandRequest } from '@/commands/command-types';
import { projectEdits } from '@/commands/project-editing';
import { applyJsonPatch, type JsonPatchOperation } from '@/project/json-patch';
import { buildJsonPointer, hasJsonAtPointer } from '@/project/json-pointer';
import { jsonValuesEqual, toJsonValue, type JsonValue } from '@/project/json-value';
import { useProjectStore } from '@/project/project-store';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import {
  compositionBindingInput,
  type CompositionBinding,
} from '../../../shared/project-schema/authoring-composition-contract';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  ambientMotionBindingTarget,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import {
  resolveStageParameterPath,
  stageNodeParameterPaths,
} from '../../../shared/project-schema/stage-node-attachments';
import { animatableField, replacedElsewhere, type AnimatableField } from './motion-animate';
import { playersOf } from './motion-node-tracks';
import {
  motionOwnerKey,
  motionTimeline,
  useMotionRecordStore,
  type MotionTimelineState,
} from './motion-record-store';
import {
  addLane,
  editFrame,
  editSegment,
  extractTrackLanes,
  normalizeTrack,
  sampleKeyframeSegment,
  type Frame,
  type InlineTrack,
  type KeyframeSegment,
  type MotionLane,
} from './motion-track-editing';
import {
  authoredParameter,
  mountDeclaration,
  segmentWrites,
  storedPath,
  type ParameterOwner,
} from './parameter-control';
import { findNodeAtPath, nodeTreePatches, pathsEqual } from './stage-tree-refactoring';

type Collection = 'stages' | 'compositions';
type SpatialOwner = NonNullable<ReturnType<typeof spatialEditOwner>>;

/** Why an edit changes the base value while Record is on. */
export type UnrecordedReason = 'bound' | 'conflict' | 'additive' | 'segment' | 'unsupported';

const LIGHT_DEFAULTS: Record<string, unknown> = {
  color: '#ffffff',
  skyColor: '#ffffff',
  intensity: 1,
  range: 10,
  innerConeAngleDeg: 0,
  outerConeAngleDeg: 45,
};

/** The value of a field before motion, with the default that applies when none is stored. */
export function baseParameter(project: AuthoringProject, node: StageNodeData, path: string) {
  const authored = authoredParameter(node, path);
  if (authored !== undefined) return authored;
  const [attachment, member] = path.split('.');
  if (path === 'visible') return true;
  if (path === 'text.reveal') return 1;
  if (attachment === 'transform') return member === 'scale' ? [1, 1, 1] : [0, 0, 0];
  if (attachment === 'light') {
    const { light } = node;
    if (member === 'groundColor' && light?.kind === 'hemisphere')
      return light.skyColor ?? LIGHT_DEFAULTS.skyColor;
    return LIGHT_DEFAULTS[member!];
  }
  if (attachment === 'model') return 0;
  if (attachment === 'inputs') return mountDeclaration(project, node, path)?.default;
  const descriptor = resolveStageParameterPath(path, 'motion-track');
  if (typeof descriptor === 'string') return undefined;
  return typeof descriptor.default === 'number' ? descriptor.default : [...descriptor.default];
}

/** Fields of a Node that a Motion Track can write. */
function recordablePaths(project: AuthoringProject, node: StageNodeData): string[] {
  const paths = [
    'visible',
    'transform.position',
    'transform.rotationDeg',
    'transform.scale',
    'transform.pivot',
    ...stageNodeParameterPaths(node, 'motion-track'),
  ];
  if (node.text) paths.push('text.reveal');
  if (node.light) {
    const { kind } = node.light;
    paths.push('light.intensity');
    if (kind === 'hemisphere') paths.push('light.skyColor', 'light.groundColor');
    else paths.push('light.color');
    if (kind === 'point' || kind === 'spot') paths.push('light.range');
    if (kind === 'spot') paths.push('light.innerConeAngleDeg', 'light.outerConeAngleDeg');
  }
  if (node.model)
    for (const binding of project.assets[node.model.asset.$ref.id]?.data.modelBindings ?? [])
      if (binding.kind === 'morph') paths.push(`model.morphWeight.${binding.bindingKey}`);
  if (node.composition)
    for (const name of Object.keys(
      project.compositions[node.composition.$ref.id]?.data.inputs ?? {},
    ))
      paths.push(`inputs.${name}`);
  for (const name of Object.keys(
    (node.materialApplication ?? node.mesh?.materialApplication)?.parameters ?? {},
  ))
    paths.push(`materialApplication.parameters.${name}`);
  for (const name of Object.keys(node.flattenMaterialApplication?.parameters ?? {}))
    paths.push(`flattenMaterialApplication.parameters.${name}`);
  return paths;
}

const hexByte = (channel: number) =>
  Math.round(Math.min(1, Math.max(0, channel)) * 255)
    .toString(16)
    .padStart(2, '0');

/** A key's value in the shape that the field stores. */
function storedKeyValue(
  { project, node }: Pick<ParameterOwner, 'project' | 'node'>,
  path: string,
  segment: KeyframeSegment,
  value: Frame['value'],
): unknown {
  if (segment.property === 'materialParameter') {
    const current = authoredParameter(node, path) as { type?: string } | undefined;
    return { ...current, source: { kind: 'literal', value } };
  }
  if (typeof value === 'object' && !Array.isArray(value)) {
    const { r, g, b, a } = value;
    return `#${[r, g, b, ...(a < 1 ? [a] : [])].map(hexByte).join('')}`;
  }
  if (segment.property === 'stageParameter' && Array.isArray(value)) {
    const descriptor = resolveStageParameterPath(path, 'motion-track');
    if (typeof descriptor !== 'string' && descriptor.type === 'rgb') {
      const authored = baseParameter(project, node, path);
      if (typeof authored === 'string') return `#${value.map(hexByte).join('')}`;
    }
  }
  return value;
}

function lanesWriting(track: InlineTrack, nodePath: readonly string[], path: string): MotionLane[] {
  return extractTrackLanes(track.root).filter(
    (lane) =>
      lane.target !== 'self' &&
      pathsEqual(lane.target, nodePath) &&
      segmentWrites(lane.segment, path, () => true),
  );
}

const runsAt = ({ startOffsetMs, segment }: MotionLane, timeMs: number) =>
  startOffsetMs <= timeMs && timeMs <= startOffsetMs + segment.durationMs;

/** The time inside a track when the preview clock shows `clockMs`, as the engine maps it. */
export function trackTime(
  track: Pick<InlineTrack, 'durationMs' | 'loop' | 'playbackRate'>,
  entryRate: number,
  clockMs: number,
): number {
  const time = Math.round(clockMs * (track.playbackRate ?? 1) * entryRate);
  const { durationMs, loop = 'once' } = track;
  // The end of the first cycle stays at the end, where the artist sees the playhead.
  if (loop === 'once' || time <= durationMs) return time;
  if (loop === 'loop') return time % durationMs;
  const phase = time % (durationMs * 2);
  return phase > durationMs ? durationMs * 2 - phase : phase;
}

export function timeInTrack(
  { nodes, composition }: Pick<ParameterOwner, 'nodes' | 'composition'>,
  track: InlineTrack,
  timeMs: number,
): number {
  const player = playersOf(nodes, track.id)[0];
  const binding = player?.node.bindings?.[
    ambientMotionBindingTarget(player.entry.id, 'playbackRate')
  ] as CompositionBinding | undefined;
  const input = typeof binding === 'string' ? compositionBindingInput(binding) : undefined;
  const bound =
    input === undefined
      ? undefined
      : (composition?.testInputs[input] ?? composition?.inputs[input]?.default);
  return trackTime(
    track,
    typeof bound === 'number' ? bound : (player?.entry.playbackRate ?? 1),
    timeMs,
  );
}

/** Why Record or the key button cannot write this field to this track. */
export function keyProblem(
  owner: ParameterOwner,
  path: string,
  track: InlineTrack,
  timeMs: number,
): UnrecordedReason | null {
  if (owner.node.bindings?.[path] !== undefined) return 'bound';
  const base = baseParameter(owner.project, owner.node, path);
  if (path.startsWith('inputs.') && typeof base === 'object' && base !== null && 'kind' in base)
    return 'bound';
  if (!animatableField(owner, path, base)) return 'unsupported';
  // An additive track stores offsets, and a field shows the whole value.
  if (track.blend === 'additive') return 'additive';
  const lanes = lanesWriting(track, owner.nodePath, path);
  if (lanes.length) return keyLane(track, lanes, timeMs) ? null : 'segment';
  return replacedElsewhere(owner, path) ? 'conflict' : null;
}

/** The lane that takes a key at this time. Only a lane beside the others can grow to reach it. */
function keyLane(track: InlineTrack, lanes: readonly MotionLane[], timeMs: number) {
  const running = lanes.find((lane) => lane.editable && runsAt(lane, timeMs));
  if (running) return running;
  const [only] = lanes;
  const beside = track.root.type === 'parallel' ? 1 : 0;
  return lanes.length === 1 && only!.editable && only!.path.length <= beside ? only : undefined;
}

/** Whether the lane has a key at the playhead, or null if the track has no lane for the field. */
export function keyAt(
  track: InlineTrack,
  nodePath: readonly string[],
  path: string,
  timeMs: number,
): boolean | null {
  const lanes = lanesWriting(track, nodePath, path);
  if (!lanes.length) return null;
  return lanes.some(
    ({ segment, startOffsetMs }) =>
      segment.type === 'keyframes' &&
      segment.frames.some((frame) => startOffsetMs + frame.timeMs === timeMs),
  );
}

/**
 * Adds or updates one key. A new lane away from time 0 starts from the base value, so that
 * recording a pose animates toward it.
 */
export function writeKey(
  owner: ParameterOwner,
  path: string,
  track: InlineTrack,
  timeMs: number,
  value: unknown,
): InlineTrack {
  const field = animatableField(owner, path, value);
  const base = animatableField(owner, path, baseParameter(owner.project, owner.node, path));
  if (!field || !base || keyProblem(owner, path, track, timeMs))
    throw new Error('This Motion Track cannot take a key for the field.');
  const lane = keyLane(track, lanesWriting(track, owner.nodePath, path), timeMs);
  if (!lane) return addLane(track, newLane(owner, track, field, base, timeMs)).track;
  const at = timeMs - lane.startOffsetMs;
  const root = editSegment(track.root, lane.path, (segment) => {
    if (segment.type !== 'keyframes') return segment;
    const index = segment.frames.findIndex((frame) => frame.timeMs === at);
    return editFrame(segment, index < 0 ? null : index, {
      ...(index < 0 ? {} : segment.frames[index]),
      timeMs: at,
      value: field.value,
    });
  });
  return normalizeTrack({ ...track, root });
}

function newLane(
  owner: ParameterOwner,
  track: InlineTrack,
  field: AnimatableField,
  base: AnimatableField,
  timeMs: number,
): KeyframeSegment {
  const key = { timeMs, value: field.value };
  return {
    type: 'keyframes',
    durationMs: Math.max(track.durationMs, timeMs),
    target: [...owner.nodePath],
    ...field.channel,
    frames: timeMs === 0 ? [key] : [{ timeMs: 0, value: base.value }, key],
  } as KeyframeSegment;
}

type StoredHolder = Record<string, unknown>;
const holderAt = (value: unknown): StoredHolder =>
  typeof value === 'object' && value !== null ? (value as StoredHolder) : {};

function withStored(
  node: StageNodeData,
  [key, ...rest]: readonly string[],
  value: unknown,
): StageNodeData {
  const holder = node as StoredHolder;
  return {
    ...holder,
    [key!]: rest.length ? withStored(holderAt(holder[key!]) as StageNodeData, rest, value) : value,
  } as StageNodeData;
}

/** Copies one stored member of `from`, and drops the holders that only the edit created. */
function restored(
  edited: StoredHolder,
  from: StoredHolder,
  [key, ...rest]: readonly string[],
): StoredHolder {
  const next = { ...edited };
  const present = Object.hasOwn(from, key!);
  const value = rest.length
    ? restored(holderAt(edited[key!]), holderAt(from[key!]), rest)
    : from[key!];
  if (present || (rest.length && Object.keys(value as StoredHolder).length)) next[key!] = value;
  else delete next[key!];
  return next;
}

/** Shows the fields of a Node that the track animates with their values at this time. */
function posedNode(
  project: AuthoringProject,
  node: StageNodeData,
  nodePath: readonly string[],
  track: InlineTrack,
  timeMs: number,
): { node: StageNodeData; posed: Set<string> } {
  let next = node;
  const posed = new Set<string>();
  const lanes = extractTrackLanes(track.root).filter(
    ({ target }) => target !== 'self' && pathsEqual(target, nodePath),
  );
  if (!lanes.length || track.blend === 'additive') return { node, posed };
  for (const path of recordablePaths(project, node)) {
    if (node.bindings?.[path] !== undefined) continue;
    const lane = lanes
      .filter(
        ({ segment, startOffsetMs }) =>
          startOffsetMs <= timeMs && segmentWrites(segment, path, () => true),
      )
      .at(-1);
    if (lane?.segment.type !== 'keyframes') continue;
    const value = sampleKeyframeSegment(lane.segment, timeMs - lane.startOffsetMs);
    next = withStored(
      next,
      storedPath(node, path),
      storedKeyValue({ project, node }, path, lane.segment, value),
    );
    posed.add(path);
  }
  return { node: next, posed };
}

function mapTree(
  nodes: readonly StageNodeData[],
  change: (node: StageNodeData, path: string[]) => StageNodeData,
  parent: readonly string[] = [],
): StageNodeData[] {
  return nodes.map((node) => {
    const path = [...parent, node.id];
    const next = change(node, path);
    return next.children?.length
      ? { ...next, children: mapTree(next.children, change, path) }
      : next;
  });
}

/** What every Node of the record shares as an owner of parameters. */
function recordOwner(
  project: AuthoringProject,
  { record: { data } }: SpatialOwner,
  { testInputs = {} }: Pick<MotionTimelineState, 'testInputs'>,
): Omit<ParameterOwner, 'node' | 'nodePath'> {
  return {
    project,
    nodes: data.nodes,
    motionTracks: data.motionTracks ?? [],
    space: data.kind === 'stage' ? data.space : undefined,
    composition:
      data.kind === 'composition' ? { inputs: data.inputs ?? {}, testInputs } : undefined,
  };
}

interface Recording {
  key: string;
  timeline: MotionTimelineState & { track: string };
}

function activeRecording(collection: Collection, id: string): Recording | null {
  const key = motionOwnerKey(collection, id);
  const timeline = motionTimeline(key);
  return timeline.recording && timeline.track !== null
    ? { key, timeline: { ...timeline, track: timeline.track } }
    : null;
}

function poseTree(
  project: AuthoringProject,
  owner: SpatialOwner,
  { timeline }: Recording,
  nodes: readonly StageNodeData[],
): StageNodeData[] {
  const { data } = owner.record;
  const track = data.motionTracks?.find((item) => item.id === timeline.track);
  if (!track) return [...nodes];
  const time = timeInTrack(recordOwner(project, owner, timeline), track, timeline.timeMs);
  return mapTree(nodes, (node, path) => posedNode(project, node, path, track, time).node);
}

/** The Nodes as the recorded track poses them, or unchanged while Record is off. */
export function recordedPose(
  project: AuthoringProject | null,
  collection: Collection,
  id: string,
  nodes: readonly StageNodeData[],
): StageNodeData[] {
  const recording = activeRecording(collection, id);
  const owner = recording && spatialEditOwner(project, collection, id);
  return owner ? poseTree(project!, owner, recording, nodes) : [...nodes];
}

function withData(root: unknown, path: readonly string[], nodes: StageNodeData[]): unknown {
  const [key, ...rest] = path;
  if (key === undefined) return { ...(root as object), nodes };
  if (Array.isArray(root))
    return root.map((item, index) => (String(index) === key ? withData(item, rest, nodes) : item));
  return { ...(root as object), [key]: withData((root as StoredHolder)[key], rest, nodes) };
}

const json = (value: unknown): JsonValue => toJsonValue(JSON.parse(JSON.stringify(value)));

/** The Nodes that a command would leave behind. */
function nodesAfter(owner: SpatialOwner, posed: StageNodeData[], request: CommandRequest) {
  const prefix = buildJsonPointer([...owner.dataPath]);
  const operations =
    request.type === 'project.applyPatch'
      ? (request.payload as JsonPatchOperation[])
      : [{ op: 'replace' as const, ...(request.payload as { path: string; value: JsonValue }) }];
  let document = json({ nodes: posed });
  for (const operation of operations) {
    if (!operation.path.startsWith(`${prefix}/nodes`))
      throw new Error('Record received an edit outside the Stage Nodes.');
    const path = operation.path.slice(prefix.length);
    // Some builders choose between add and replace from the saved Project, which has no pose.
    const op =
      operation.op === 'remove' ? 'remove' : hasJsonAtPointer(document, path) ? 'replace' : 'add';
    document = applyJsonPatch(document, [
      { ...operation, op, path } as JsonPatchOperation,
    ]).document;
  }
  return (document as unknown as { nodes: StageNodeData[] }).nodes;
}

/**
 * Turns an edit of the posed Nodes into keys. Whatever the track cannot take stays an ordinary
 * edit of the base value, in the same command.
 */
function recordEdit(
  project: AuthoringProject,
  owner: SpatialOwner,
  recording: Recording,
  posed: StageNodeData[],
  request: CommandRequest,
): { request: CommandRequest; unrecorded: UnrecordedReason | null } {
  const { data } = owner.record;
  const motionTracks = data.motionTracks ?? [];
  let track = motionTracks.find((item) => item.id === recording.timeline.track);
  if (!track) return { request, unrecorded: null };
  const before = track;
  const shared = recordOwner(project, owner, recording.timeline);
  const time = timeInTrack(shared, track, recording.timeline.timeMs);
  let unrecorded: UnrecordedReason | null = null;
  const nodes = mapTree(nodesAfter(owner, posed, request), (after, nodePath) => {
    const real = findNodeAtPath(data.nodes, nodePath);
    const shown = findNodeAtPath(posed, nodePath);
    if (!real || !shown) return after;
    const animated = posedNode(project, real, nodePath, before, time).posed;
    const available = new Set(recordablePaths(project, after));
    let next = after;
    let reason: UnrecordedReason | null = null;
    for (const path of recordablePaths(project, real)) {
      const value = baseParameter(project, after, path);
      const changed =
        available.has(path) &&
        !jsonValuesEqual(json(value ?? null), json(baseParameter(project, shown, path) ?? null));
      if (changed) {
        // Binding or releasing a field is not a pose.
        if (after.bindings?.[path] !== real.bindings?.[path]) continue;
        const target: ParameterOwner = { ...shared, node: real, nodePath };
        const problem = animatableField(target, path, value)
          ? keyProblem(target, path, track!, time)
          : 'unsupported';
        if (problem) {
          reason ??= problem;
          continue;
        }
        track = writeKey(target, path, track!, time, value);
      } else if (!animated.has(path)) continue;
      next = restored(
        next as StoredHolder,
        real as StoredHolder,
        storedPath(real, path),
      ) as StageNodeData;
    }
    const { children: _real, ...left } = real;
    const { children: _next, ...right } = next;
    if (!reason && !jsonValuesEqual(json(left), json(right))) reason = 'unsupported';
    unrecorded ??= reason;
    return next;
  });
  const result = track;
  return {
    unrecorded,
    request: {
      ...request,
      type: 'project.applyPatch',
      payload: nodeTreePatches(owner, {
        nodes: jsonValuesEqual(json(nodes), json(data.nodes)) ? data.nodes : nodes,
        motionTracks:
          result === before
            ? data.motionTracks
            : motionTracks.map((item) => (item === before ? result : item)),
      }),
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save',
    },
  };
}

/**
 * Builds an edit of authored Nodes. While Record is on, the builder gets a Project that shows the
 * Nodes as the Inspector does, and its command becomes keys. The playhead and track are read now,
 * at the event, because the command may wait in a queue.
 */
export function recordable(collection: Collection, id: string, build: BuildEdit) {
  return captureRecording(collection, id)(build);
}

type BuildEdit = (project: AuthoringProject | null) => CommandRequest;

/** `recordable` in two steps, for a gesture whose command is built after its release. */
export function captureRecording(
  collection: Collection,
  id: string,
): (build: BuildEdit) => () => CommandRequest {
  const recording = activeRecording(collection, id);
  return (build) => () => {
    const project = useProjectStore.getState().admittedProject;
    const owner = recording && spatialEditOwner(project, collection, id);
    if (!project || !owner) return build(project);
    const posed = poseTree(project, owner, recording, owner.record.data.nodes);
    const request = build(withData(project, owner.dataPath, posed) as AuthoringProject);
    const result = recordEdit(project, owner, recording, posed, request);
    useMotionRecordStore.getState().update(recording.key, { unrecorded: result.unrecorded });
    return result.request;
  };
}

/** The inline track whose lane the key button of a field edits. The selected track comes first. */
export function keyedTrack(
  { motionTracks, nodePath }: Pick<ParameterOwner, 'motionTracks' | 'nodePath'>,
  path: string,
  selected: string | null,
): InlineTrack | undefined {
  const writing = motionTracks.filter((track) => lanesWriting(track, nodePath, path).length > 0);
  return writing.find((track) => track.id === selected) ?? writing[0];
}

/**
 * Keys the value that the field shows. It reads the value when the command runs, so that a typed
 * value which is still being saved is included.
 */
export function commitKey(
  collection: Collection,
  id: string,
  nodePath: readonly string[],
  path: string,
  trackId: string,
  label: string,
) {
  const key = motionOwnerKey(collection, id);
  const timeline = motionTimeline(key);
  const recording = activeRecording(collection, id);
  const { projectInstanceId } = useProjectStore.getState();
  return projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const project = latest.admittedProject;
    const owner = spatialEditOwner(project, collection, id);
    const node = owner && findNodeAtPath(owner.record.data.nodes, nodePath);
    const track = owner?.record.data.motionTracks?.find((item) => item.id === trackId);
    if (!project || !node || !track || latest.projectInstanceId !== projectInstanceId)
      throw new Error('The Motion Track changed before this key was applied.');
    const target = { ...recordOwner(project, owner, timeline), node, nodePath };
    const time = timeInTrack(target, track, timeline.timeMs);
    const shown = recording
      ? findNodeAtPath(poseTree(project, owner, recording, owner.record.data.nodes), nodePath)!
      : node;
    const next = writeKey(target, path, track, time, baseParameter(project, shown, path));
    return {
      type: 'project.applyPatch' as const,
      label,
      payload: nodeTreePatches(owner, {
        nodes: owner.record.data.nodes,
        motionTracks: target.motionTracks.map((item) => (item === track ? next : item)),
      }),
      originSaveUnitId: owner.saveUnitId,
      persistencePolicy: 'manual-save' as const,
    };
  });
}
