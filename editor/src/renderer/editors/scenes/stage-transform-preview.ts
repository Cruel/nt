import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { MotionSegmentData } from '../../../shared/project-schema/authoring-motion-tracks';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import type { StageLookAt } from '../../../shared/project-schema/authoring-stage-changes';
import type {
  CompositionData,
  StageData,
  StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { addressLabel } from '../stages/StageNodeSelector';
import { stageNodeTargets } from './StagePlaybackFields';

export type StageTransformStep = Extract<SceneStepData, { type: 'set-stage-transform' }>;
export type StageTransformChannel = 'position' | 'rotationDeg' | 'scale';
export type Vector = [number, number, number];
export type StageTransformValue = Record<StageTransformChannel, Vector>;
export type Rotation = [number, number, number, number];
type Address = StageTransformStep['target']['address'];

export const stageTransformChannels = ['position', 'rotationDeg', 'scale'] as const;
export const clearName = (channel: StageTransformChannel) =>
  channel === 'rotationDeg' ? 'rotation' : channel;

/** An aim and explicit degrees both set the rotation. */
export const setsChannel = (step: StageTransformStep, channel: StageTransformChannel) =>
  step.set[channel] !== undefined || (channel === 'rotationDeg' && step.set.lookAt !== undefined);

/** Public Nodes that a direct transform can name. */
export function stageTransformTargets(
  project: AuthoringProject,
  scene: SceneData,
  owner: StageTransformStep['owner'],
) {
  const targets = stageNodeTargets(project, scene, owner, () => true);
  for (const [key, target] of targets)
    if (target.address.compositionInstances.length) targets.delete(key);
  return targets;
}

export interface StageTransformContext {
  canvas: boolean;
  record: StageData | CompositionData;
  /** The root Node first, the target last. */
  chain: StageNodeData[];
}

/** The authored target, or null when the slot can hold several Stages with this Node. */
export function stageTransformContext(
  project: AuthoringProject,
  scene: SceneData,
  step: StageTransformStep,
): StageTransformContext | null {
  const wanted = step.target.slotId + ' / ' + addressLabel(step.target.address);
  const records = new Set<StageData | CompositionData>();
  stageNodeTargets(project, scene, step.owner, (_node, key, record) => {
    if (key === wanted) records.add(record);
    return false;
  });
  const [record] = records;
  if (!record || records.size !== 1) return null;
  const chain = nodeChain(record, step.target.address.terminal);
  if (!chain) return null;
  return { canvas: 'space' in record && record.space === 'canvas-2d', record, chain };
}

function authored(node: StageNodeData | undefined): StageTransformValue {
  const transform = node?.transform;
  return {
    position: transform?.position ?? [0, 0, 0],
    rotationDeg: transform?.rotationDeg ?? [0, 0, 0],
    scale: transform?.scale ?? [1, 1, 1],
  };
}

export function nodeChain(record: StageData | CompositionData, path: readonly string[]) {
  const chain: StageNodeData[] = [];
  let nodes: readonly StageNodeData[] = record.nodes;
  for (const id of path) {
    const node = nodes.find((candidate) => candidate.id === id);
    if (!node) return null;
    chain.push(node);
    nodes = node.children ?? [];
  }
  return chain;
}

export type StageAimProblem =
  | 'aimMissingTarget'
  | 'aimOwnSubtree'
  | 'aimPivot'
  | 'aimSingularParent'
  | 'aimCoincident'
  | 'aimZeroUp'
  | 'aimCollinearUp';

/** The settled transform of every Node that the walk needs, keyed by its path. */
export type Settled = ReadonlyMap<string, StageTransformValue>;

function settledTransform(node: StageNodeData, path: string, settled: Settled) {
  return { ...(settled.get(path) ?? authored(node)), pivot: node.transform?.pivot ?? [0, 0, 0] };
}

type Affine = { x: Vector; y: Vector; z: Vector; origin: Vector };
const identityAffine: Affine = { x: [1, 0, 0], y: [0, 1, 0], z: [0, 0, 1], origin: [0, 0, 0] };
const add = (a: Vector, b: Vector): Vector => [a[0] + b[0], a[1] + b[1], a[2] + b[2]];
const scaleBy = (a: Vector, s: number): Vector => [a[0] * s, a[1] * s, a[2] * s];
const dot = (a: Vector, b: Vector) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
export const cross = (a: Vector, b: Vector): Vector => [
  a[1] * b[2] - a[2] * b[1],
  a[2] * b[0] - a[0] * b[2],
  a[0] * b[1] - a[1] * b[0],
];
const length = (a: Vector) => Math.hypot(...a);
export const unit = (a: Vector): Vector => scaleBy(a, 1 / length(a));
const direction = (m: Affine, v: Vector): Vector =>
  add(add(scaleBy(m.x, v[0]), scaleBy(m.y, v[1])), scaleBy(m.z, v[2]));

/** The world transform of the last Node, or null when a scale collapses an axis. */
export function worldOf(chain: readonly StageNodeData[], settled: Settled): Affine | null {
  let world = identityAffine;
  const path: string[] = [];
  for (const node of chain) {
    path.push(node.id);
    const local = settledTransform(node, path.join('/'), settled);
    if (local.scale.some((value) => Math.abs(value) < 1e-6)) return null;
    const axes = axesOf(toRotation(local.rotationDeg));
    const linear: Affine = {
      x: scaleBy(axes.x, local.scale[0]),
      y: scaleBy(axes.y, local.scale[1]),
      z: scaleBy(axes.z, local.scale[2]),
      origin: [0, 0, 0],
    };
    const origin = add(local.position, scaleBy(direction(linear, local.pivot as Vector), -1));
    world = {
      x: direction(world, linear.x),
      y: direction(world, linear.y),
      z: direction(world, linear.z),
      origin: add(direction(world, origin), world.origin),
    };
  }
  return world;
}

/**
 * The parent-local rotation that the runtime solves for an aim. `destination` is the Node after the
 * other changes of the step. It mirrors `solve_aim` in the engine.
 */
export function solveStageAim(
  context: StageTransformContext,
  aim: StageLookAt,
  path: readonly string[],
  destination: StageTransformValue,
  settled: Settled,
): { rotationDeg: Vector } | { problem: StageAimProblem } {
  let point = aim.worldPoint;
  if (aim.node) {
    const targetPath = aim.node.terminal;
    if (path.every((id, index) => id === targetPath[index])) return { problem: 'aimOwnSubtree' };
    const chain = nodeChain(context.record, targetPath);
    const world = chain && worldOf(chain, settled);
    if (!world) return { problem: 'aimMissingTarget' };
    const pivot = chain.at(-1)!.transform?.pivot ?? [0, 0, 0];
    point = add(direction(world, add(pivot as Vector, aim.offset ?? [0, 0, 0])), world.origin);
  }
  if (!point) return { problem: 'aimMissingTarget' };
  if ((context.chain.at(-1)?.transform?.pivot ?? []).some((value) => value !== 0))
    return { problem: 'aimPivot' };
  if (aim.up.every((value) => value === 0)) return { problem: 'aimZeroUp' };
  const parent = worldOf(context.chain.slice(0, -1), settled);
  const rows = parent && [
    cross(parent.y, parent.z),
    cross(parent.z, parent.x),
    cross(parent.x, parent.y),
  ];
  const determinant = parent && rows ? dot(parent.x, rows[0]!) : 0;
  if (
    !parent ||
    !rows ||
    Math.abs(determinant) <= 1e-6 * length(parent.x) * length(parent.y) * length(parent.z)
  )
    return { problem: 'aimSingularParent' };
  const inverse = (v: Vector): Vector => [
    dot(rows[0]!, v) / determinant,
    dot(rows[1]!, v) / determinant,
    dot(rows[2]!, v) / determinant,
  ];
  const origin = add(direction(parent, destination.position), parent.origin);
  const toward = add(point, scaleBy(origin, -1));
  const extent = Math.max(1, ...origin.map(Math.abs), ...point.map(Math.abs));
  if (length(toward) <= 1e-6 * extent) return { problem: 'aimCoincident' };
  const forward = unit(toward);
  const right = cross(forward, unit(scaleBy(aim.up, 1 / Math.max(...aim.up.map(Math.abs)))));
  if (length(right) < 1e-4) return { problem: 'aimCollinearUp' };
  const levelUp = cross(unit(right), forward);
  // A negative scale flips the axis that the rotation has to supply.
  const z = unit(inverse(scaleBy(forward, destination.scale[2] < 0 ? 1 : -1)));
  const raised = unit(inverse(scaleBy(levelUp, destination.scale[1] < 0 ? -1 : 1)));
  const y = unit(add(raised, scaleBy(z, -dot(raised, z))));
  return { rotationDeg: axesToDegrees({ x: cross(y, z), y, z }) };
}

/** Applies a step. A problem leaves the rotation where it was. */
function apply(
  context: StageTransformContext,
  settled: Settled,
  value: StageTransformValue,
  base: StageTransformValue,
  step: StageTransformStep,
): { value: StageTransformValue; problem?: StageAimProblem } {
  const next = { ...value };
  for (const channel of stageTransformChannels) {
    if (step.resetAll || step.clear.includes(clearName(channel))) next[channel] = base[channel];
    const set = step.set[channel];
    if (set) next[channel] = set;
  }
  if (!step.set.lookAt || context.canvas) return { value: next };
  const solved = solveStageAim(
    context,
    step.set.lookAt,
    step.target.address.terminal,
    next,
    settled,
  );
  return 'problem' in solved
    ? { value: next, problem: solved.problem }
    : { value: { ...next, rotationDeg: solved.rotationDeg } };
}

export interface StageTransformEndpoints {
  from: StageTransformValue;
  to: StageTransformValue;
  /** Why the aim of the step has no answer. */
  problem?: StageAimProblem;
}

/** The transform of every Node that the steps before this one changed, and a way to apply more. */
export function settleStageTransforms(
  scene: SceneData,
  step: { id: string; owner: StageTransformStep['owner']; target: { slotId: string } },
  context: Pick<StageTransformContext, 'canvas' | 'record'>,
) {
  const settled = new Map<string, StageTransformValue>();
  const run = (event: StageTransformStep) => {
    const path = event.target.address.terminal;
    const chain = nodeChain(context.record, path);
    if (!chain) return null;
    const base = authored(chain.at(-1));
    const from = settled.get(path.join('/')) ?? base;
    return { from, ...apply({ ...context, chain }, settled, from, base, event) };
  };
  for (const event of scene.events) {
    if (event.id === step.id) break;
    if (
      event.type !== 'set-stage-transform' ||
      !event.enabled ||
      event.owner !== step.owner ||
      event.target.slotId !== step.target.slotId
    )
      continue;
    const result = run(event);
    // The runtime rejects a step whose aim has no answer, so none of it applies.
    if (result && !result.problem)
      settled.set(event.target.address.terminal.join('/'), result.value);
  }
  return { settled, run };
}

/** The settled transforms before and after a step, from the Stage and the earlier transform steps. */
export function stageTransformEndpoints(
  scene: SceneData,
  step: StageTransformStep,
  context: StageTransformContext,
): StageTransformEndpoints {
  // An aim depends on ancestors and on its target, so earlier steps on every Node count.
  const { run } = settleStageTransforms(scene, step, context);
  const result = run(step);
  if (!result) {
    const base = authored(context.chain.at(-1));
    return { from: base, to: base };
  }
  return {
    from: result.from,
    to: result.value,
    ...(result.problem ? { problem: result.problem } : {}),
  };
}

/** Public Nodes that a step can aim at: the same Stage, outside the subtree that turns. */
export function stageAimTargets(context: StageTransformContext, step: StageTransformStep) {
  const own = step.target.address.terminal;
  const targets = new Map<string, Address>();
  const visit = (nodes: readonly StageNodeData[], parent: readonly string[]) => {
    for (const node of nodes) {
      const terminal = [...parent, node.id];
      if (terminal.length === own.length && terminal.every((id, index) => id === own[index]))
        continue;
      targets.set(terminal.join('/'), { compositionInstances: [], terminal });
      visit(node.children ?? [], terminal);
    }
  };
  visit(context.record.nodes, []);
  return targets;
}

const multiply = (a: Rotation, b: Rotation): Rotation => [
  a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
  a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
  a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2],
];

export function toRotation([x, y, z]: Vector): Rotation {
  const half = (degrees: number) => (degrees * Math.PI) / 360;
  return multiply(
    multiply(
      [0, Math.sin(half(y)), 0, Math.cos(half(y))],
      [Math.sin(half(x)), 0, 0, Math.cos(half(x))],
    ),
    [0, 0, Math.sin(half(z)), Math.cos(half(z))],
  );
}

function axesOf([x, y, z, w]: Rotation) {
  return {
    x: [1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)] as Vector,
    y: [2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)] as Vector,
    z: [2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)] as Vector,
  };
}

export function axesToDegrees({ x, y, z }: { x: Vector; y: Vector; z: Vector }): Vector {
  const degrees = (radians: number) => (radians * 180) / Math.PI;
  const pitch = Math.max(-1, Math.min(1, -z[1]));
  // Straight up or down, yaw and roll turn around one axis. Yaw takes all of it.
  if (Math.abs(pitch) > 0.999999)
    return [degrees(Math.asin(pitch)), degrees(Math.atan2(-x[2], x[0])), 0];
  return [
    degrees(Math.asin(pitch)),
    degrees(Math.atan2(z[0], z[2])),
    degrees(Math.atan2(x[1], y[1])),
  ];
}

export function toDegrees([x, y, z, w]: Rotation): Vector {
  const degrees = (radians: number) => (radians * 180) / Math.PI;
  const pitch = Math.max(-1, Math.min(1, 2 * (w * x - y * z)));
  // Straight up or down, yaw and roll turn around one axis. Yaw takes all of it.
  if (Math.abs(pitch) > 0.999999)
    return [degrees(Math.asin(pitch)), degrees(2 * Math.atan2(y, w)), 0];
  return [
    degrees(Math.asin(pitch)),
    degrees(Math.atan2(2 * (x * z + w * y), 1 - 2 * (x * x + y * y))),
    degrees(Math.atan2(2 * (x * y + w * z), 1 - 2 * (x * x + z * z))),
  ];
}

export function turn(from: Rotation, to: Rotation, fraction: number): Rotation {
  const cosine = from.reduce((sum, value, index) => sum + value * to[index]!, 0);
  const sign = cosine < 0 ? -1 : 1;
  const angle = Math.acos(Math.min(1, Math.abs(cosine)));
  const near = angle < 1e-4;
  const a = near ? 1 - fraction : Math.sin((1 - fraction) * angle) / Math.sin(angle);
  const b = (near ? fraction : Math.sin(fraction * angle) / Math.sin(angle)) * sign;
  return from.map((value, index) => value * a + to[index]! * b) as Rotation;
}

export const easingCurves: Record<StageTransformStep['easing'], (t: number) => number> = {
  linear: (t) => t,
  'ease-in': (t) => t * t,
  'ease-out': (t) => t * (2 - t),
  'ease-in-out': (t) => (t < 0.5 ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t)),
};

/** The eased transform at a time after the step starts. The same inputs give the same sample. */
export function sampleStageTransform(
  { from, to }: { from: StageTransformValue; to: StageTransformValue },
  step: Pick<StageTransformStep, 'durationMs' | 'easing'>,
  timeMs: number,
): StageTransformValue {
  if (step.durationMs <= 0 || timeMs >= step.durationMs) return to;
  if (timeMs <= 0) return from;
  const progress = easingCurves[step.easing](timeMs / step.durationMs);
  const mix = (a: Vector, b: Vector) =>
    a.map((value, index) => value + (b[index]! - value) * progress) as Vector;
  return {
    position: mix(from.position, to.position),
    rotationDeg: toDegrees(
      turn(toRotation(from.rotationDeg), toRotation(to.rotationDeg), progress),
    ),
    scale: mix(from.scale, to.scale),
  };
}

/** What the derived Scene preview document says about a transform step. */
export function stageTransformPreview(
  project: AuthoringProject,
  scene: SceneData,
  step: StageTransformStep,
) {
  const context = stageTransformContext(project, scene, step);
  if (!context) return null;
  const { problem, ...endpoints } = stageTransformEndpoints(scene, step, context);
  // The runtime rejects the whole step, so there is nothing to show.
  if (problem) return null;
  const times = step.durationMs ? [0, 0.25, 0.5, 0.75, 1].map((t) => t * step.durationMs) : [0];
  return {
    ...endpoints,
    samples: times.map((timeMs) => ({
      timeMs,
      transform: sampleStageTransform(endpoints, step, timeMs),
    })),
  };
}

function lanes(
  segment: MotionSegmentData,
  target?: 'self' | readonly string[],
): { target: 'self' | readonly string[]; property: string }[] {
  if (!('children' in segment)) {
    if (segment.type === 'wait' || segment.type === 'modelClip') return [];
    return [
      {
        target: target ?? segment.target,
        property:
          segment.type === 'keyframes'
            ? segment.property
            : segment.kind === 'horizontal' || segment.kind === 'vertical'
              ? 'position'
              : segment.kind,
      },
    ];
  }
  if (segment.type === 'stagger' && segment.targets?.length)
    return segment.targets.flatMap((item) => lanes(segment.children[0]!, item));
  return segment.children.flatMap((child) => lanes(child, target));
}

/** Set channels that an enabled ambient replace track covers when an ease ends, by entry. */
export function coveringAmbientEntries(
  project: AuthoringProject,
  { record }: StageTransformContext,
  step: StageTransformStep,
): Map<StageTransformChannel, string> {
  const covered = new Map<StageTransformChannel, string>();
  if (step.durationMs === 0) return covered;
  const address = step.target.address.terminal.join('/');
  const visit = (nodes: readonly StageNodeData[], parent: readonly string[]) => {
    for (const node of nodes) {
      const path = [...parent, node.id];
      for (const entry of node.motion ?? []) {
        const ref = entry.track;
        if (entry.enabled === false || !ref) continue;
        const track =
          ref.kind === 'inline'
            ? record.motionTracks?.find((candidate) => candidate.id === ref.id)
            : project['motion-tracks']?.[ref.track.$ref.id]?.data;
        if (!track || track.blend === 'additive') continue;
        for (const lane of lanes(track.root)) {
          const target =
            lane.target === 'self'
              ? path
              : ref.kind === 'inline'
                ? lane.target
                : [...path, ...lane.target];
          const channel = stageTransformChannels.find((name) => name === lane.property);
          if (
            channel &&
            setsChannel(step, channel) &&
            target.join('/') === address &&
            !covered.has(channel)
          )
            covered.set(channel, entry.id);
        }
      }
      visit(node.children ?? [], path);
    }
  };
  visit(record.nodes, []);
  return covered;
}

/** Whether turning this Node also turns a child clip that no isolated Node carries. */
export const turnsClip = (node: StageNodeData): boolean =>
  !(node.flatten && node.flattenBounds) &&
  (Boolean(node.compositing?.clip) || (node.children ?? []).some(turnsClip));

export type StageTransformIssue = { channel: StageTransformChannel; code: string };

/** Problems that the runtime reports when the step starts. */
export function stageTransformIssues(
  context: StageTransformContext,
  step: StageTransformStep,
  { from, to, problem }: StageTransformEndpoints,
): StageTransformIssue[] {
  const issues: StageTransformIssue[] = [];
  if (step.set.lookAt && context.canvas) issues.push({ channel: 'rotationDeg', code: 'aimCanvas' });
  if (problem) issues.push({ channel: 'rotationDeg', code: problem });
  const turned = step.set.rotationDeg;
  if (context.canvas && turned && (turned[0] !== 0 || turned[1] !== 0))
    issues.push({ channel: 'rotationDeg', code: 'canvasAxis' });
  const sets = (channel: StageTransformChannel) => setsChannel(step, channel);
  const names = (channel: StageTransformChannel) =>
    step.resetAll || step.clear.includes(clearName(channel)) || sets(channel);
  if (
    step.durationMs > 0 &&
    names('scale') &&
    from.scale.some((value, axis) => !(value * to.scale[axis]! > 0))
  )
    issues.push({ channel: 'scale', code: 'scaleCrossesZero' });
  const angle = to.rotationDeg[2];
  if (
    context.canvas &&
    names('rotationDeg') &&
    turnsClip(context.chain.at(-1)!) &&
    (step.durationMs > 0 ? angle !== from.rotationDeg[2] : angle % 90 !== 0)
  )
    issues.push({ channel: 'rotationDeg', code: 'clipNeedsIsolation' });
  return issues;
}
