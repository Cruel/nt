import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { MotionSegmentData } from '../../../shared/project-schema/authoring-motion-tracks';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import type {
  CompositionData,
  StageData,
  StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { addressLabel } from '../stages/StageNodeSelector';
import { stageNodeTargets } from './StagePlaybackFields';

export type StageTransformStep = Extract<SceneStepData, { type: 'set-stage-transform' }>;
export type StageTransformChannel = 'position' | 'rotationDeg' | 'scale';
type Vector = [number, number, number];
export type StageTransformValue = Record<StageTransformChannel, Vector>;
type Rotation = [number, number, number, number];

export const stageTransformChannels = ['position', 'rotationDeg', 'scale'] as const;
export const clearName = (channel: StageTransformChannel) =>
  channel === 'rotationDeg' ? 'rotation' : channel;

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
  const chain: StageNodeData[] = [];
  let nodes: readonly StageNodeData[] = record.nodes;
  for (const id of step.target.address.terminal) {
    const node = nodes.find((candidate) => candidate.id === id);
    if (!node) return null;
    chain.push(node);
    nodes = node.children ?? [];
  }
  return { canvas: 'space' in record && record.space === 'canvas-2d', record, chain };
}

function authored(context: StageTransformContext): StageTransformValue {
  const transform = context.chain.at(-1)?.transform;
  return {
    position: transform?.position ?? [0, 0, 0],
    rotationDeg: transform?.rotationDeg ?? [0, 0, 0],
    scale: transform?.scale ?? [1, 1, 1],
  };
}

function apply(
  value: StageTransformValue,
  base: StageTransformValue,
  step: StageTransformStep,
): StageTransformValue {
  const next = { ...value };
  for (const channel of stageTransformChannels) {
    if (step.resetAll || step.clear.includes(clearName(channel))) next[channel] = base[channel];
    const set = step.set[channel];
    if (set) next[channel] = set;
  }
  return next;
}

/** The settled transforms before and after a step, from the Stage and the earlier transform steps. */
export function stageTransformEndpoints(
  scene: SceneData,
  step: StageTransformStep,
  context: StageTransformContext,
): { from: StageTransformValue; to: StageTransformValue } {
  const base = authored(context);
  let from = base;
  for (const event of scene.events) {
    if (event.id === step.id) break;
    if (
      event.type === 'set-stage-transform' &&
      event.enabled &&
      event.owner === step.owner &&
      event.target.slotId === step.target.slotId &&
      addressLabel(event.target.address) === addressLabel(step.target.address)
    )
      from = apply(from, base, event);
  }
  return { from, to: apply(from, base, step) };
}

const multiply = (a: Rotation, b: Rotation): Rotation => [
  a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
  a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
  a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2],
];

function toRotation([x, y, z]: Vector): Rotation {
  const half = (degrees: number) => (degrees * Math.PI) / 360;
  return multiply(
    multiply(
      [0, Math.sin(half(y)), 0, Math.cos(half(y))],
      [Math.sin(half(x)), 0, 0, Math.cos(half(x))],
    ),
    [0, 0, Math.sin(half(z)), Math.cos(half(z))],
  );
}

function toDegrees([x, y, z, w]: Rotation): Vector {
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

function turn(from: Rotation, to: Rotation, fraction: number): Rotation {
  let dot = from.reduce((sum, value, index) => sum + value * to[index]!, 0);
  const sign = dot < 0 ? -1 : 1;
  dot = Math.min(1, Math.abs(dot));
  const angle = Math.acos(dot);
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
  const endpoints = stageTransformEndpoints(scene, step, context);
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
  if (!('children' in segment))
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
          if (channel && step.set[channel] && target.join('/') === address && !covered.has(channel))
            covered.set(channel, entry.id);
        }
      }
      visit(node.children ?? [], path);
    }
  };
  visit(record.nodes, []);
  return covered;
}

export type StageTransformIssue = { channel: StageTransformChannel; code: string };

/** Problems that the runtime reports when the step starts. */
export function stageTransformIssues(
  context: StageTransformContext,
  step: StageTransformStep,
  { from, to }: { from: StageTransformValue; to: StageTransformValue },
): StageTransformIssue[] {
  const issues: StageTransformIssue[] = [];
  const turned = step.set.rotationDeg;
  if (context.canvas && turned && (turned[0] !== 0 || turned[1] !== 0))
    issues.push({ channel: 'rotationDeg', code: 'canvasAxis' });
  const names = (channel: StageTransformChannel) =>
    step.resetAll || step.clear.includes(clearName(channel)) || step.set[channel] !== undefined;
  if (
    step.durationMs > 0 &&
    names('scale') &&
    from.scale.some((value, axis) => !(value * to.scale[axis]! > 0))
  )
    issues.push({ channel: 'scale', code: 'scaleCrossesZero' });
  const clips = (node: StageNodeData): boolean =>
    Boolean(node.compositing?.clip && !(node.flatten && node.flattenBounds)) ||
    // An isolated Node carries its clips along with its own frame.
    (!(node.flatten && node.flattenBounds) && (node.children ?? []).some(clips));
  const angle = to.rotationDeg[2];
  if (
    context.canvas &&
    names('rotationDeg') &&
    clips(context.chain.at(-1)!) &&
    (step.durationMs > 0 ? angle !== from.rotationDeg[2] : angle % 90 !== 0)
  )
    issues.push({ channel: 'rotationDeg', code: 'clipNeedsIsolation' });
  return issues;
}
