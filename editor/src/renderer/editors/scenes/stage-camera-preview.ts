import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData } from '../../../shared/project-schema/authoring-scenes';
import type { StageData } from '../../../shared/project-schema/authoring-spatial';
import { addressLabel } from '../stages/StageNodeSelector';
import {
  stageCameraIssues,
  stageCameraOutputName,
  stageCameraSlots,
  type StageCameraAddress,
  type StageCameraStep,
} from './stage-camera-choices';
import { stageLensEndpoints, type StageLens } from './stage-lens-preview';
import {
  axesToDegrees,
  cross,
  easingCurves,
  nodeChain,
  settleStageTransforms,
  toDegrees,
  toRotation,
  turn,
  turnsClip,
  unit,
  worldOf,
  type Vector,
} from './stage-transform-preview';

/** A Camera's view in Stage world space. */
export interface StageCameraView {
  position: Vector;
  rotationDeg: Vector;
  lens: StageLens;
}
export type StageCameraBlendIssue = 'projection' | 'clip';
export interface StageCameraEndpoints {
  from: StageCameraView;
  to: StageCameraView;
  issue: StageCameraBlendIssue | null;
}

/** The output that a selector names. Without one, the first authored viewport. */
function selectedOutput(stage: StageData, name: string | undefined) {
  const outputs = stage.outputs ?? [];
  const index = outputs.findIndex((output) =>
    name === undefined ? output.target.kind === 'viewport' : stageCameraOutputName(output) === name,
  );
  return index < 0 ? null : { index, camera: outputs[index]!.camera };
}

const layerOrder: readonly StageCameraStep['selectionOwner'][] = [
  'invocation',
  'active-room',
  'continuous',
  'runtime-session',
];

/** The Cameras that the output shows before and after a step, from the Stage and earlier steps. */
function selectedCameras(scene: SceneData, step: StageCameraStep, stage: StageData) {
  const output = selectedOutput(stage, step.target.output);
  if (!output) return null;
  const layers = new Map<StageCameraStep['selectionOwner'], StageCameraAddress>();
  const winner = () => {
    const owner = layerOrder.find((value) => layers.has(value));
    return owner ? layers.get(owner)! : output.camera;
  };
  const apply = (event: StageCameraStep) => {
    if (event.camera) layers.set(event.selectionOwner, event.camera);
    else layers.delete(event.selectionOwner);
  };
  for (const event of scene.events) {
    if (event.id === step.id) break;
    if (
      event.type === 'set-stage-camera' &&
      event.enabled &&
      event.owner === step.owner &&
      event.target.slotId === step.target.slotId &&
      selectedOutput(stage, event.target.output)?.index === output.index
    )
      apply(event);
  }
  const from = winner();
  apply(step);
  return { from, to: winner() };
}

/** The settled views before and after a step, or null unless the slot holds one known Stage. */
export function stageCameraEndpoints(
  project: AuthoringProject,
  scene: SceneData,
  step: StageCameraStep,
): StageCameraEndpoints | null {
  const slots = stageCameraSlots(project, scene, step.owner);
  const stages = slots.get(step.target.slotId)?.stages ?? [];
  const [stage] = stages;
  if (!stage || stages.length !== 1 || stageCameraIssues(scene, step, slots).size) return null;
  const cameras = selectedCameras(scene, step, stage);
  if (!cameras) return null;
  const canvas = stage.space === 'canvas-2d';
  const { settled } = settleStageTransforms(scene, step, { canvas, record: stage });
  const view = (address: StageCameraAddress | typeof cameras.from): StageCameraView | null => {
    if (address.compositionInstances.length) return null;
    const chain = nodeChain(stage, address.terminal);
    const world = chain && worldOf(chain, settled);
    const lens = stageLensEndpoints(project, scene, {
      id: step.id,
      enabled: true,
      type: 'set-camera-lens',
      owner: step.owner,
      target: { slotId: step.target.slotId, address: { ...address, compositionInstances: [] } },
      clear: true,
      durationMs: 0,
      easing: 'linear',
      clock: 'gameplay',
      skippable: true,
      await: false,
    } as never)?.from;
    if (!world || !lens) return null;
    // A Camera pose has no scale or shear.
    const z = unit(world.z);
    const x = unit(cross(world.y, z));
    return {
      position: world.origin,
      rotationDeg: axesToDegrees({ x, y: cross(z, x), z }),
      lens,
    };
  };
  const from = view(cameras.from);
  const to = view(cameras.to);
  if (!from || !to) return null;
  const turned =
    addressLabel(cameras.from) !== addressLabel(cameras.to) &&
    Math.abs(from.rotationDeg[2] - to.rotationDeg[2]) > 1e-4;
  const issue =
    step.durationMs === 0
      ? null
      : from.lens.field !== to.lens.field
        ? 'projection'
        : canvas && turned && stage.nodes.some(turnsClip)
          ? 'clip'
          : null;
  return { from, to, issue };
}

/** The blended view at a time after the step starts. The same inputs give the same sample. */
export function sampleStageCamera(
  { from, to }: Pick<StageCameraEndpoints, 'from' | 'to'>,
  step: Pick<StageCameraStep, 'durationMs' | 'easing'>,
  timeMs: number,
): StageCameraView {
  // Different projections cut.
  if (step.durationMs <= 0 || timeMs >= step.durationMs || from.lens.field !== to.lens.field)
    return to;
  if (timeMs <= 0) return from;
  const progress = easingCurves[step.easing](timeMs / step.durationMs);
  const mix = (a: number, b: number) => a + (b - a) * progress;
  return {
    position: from.position.map((value, axis) => mix(value, to.position[axis]!)) as Vector,
    rotationDeg: toDegrees(
      turn(toRotation(from.rotationDeg), toRotation(to.rotationDeg), progress),
    ),
    lens: { field: to.lens.field, value: mix(from.lens.value, to.lens.value) },
  };
}

/** What the derived Scene preview document says about a Camera Selection step. */
export function stageCameraPreview(
  project: AuthoringProject,
  scene: SceneData,
  step: StageCameraStep,
) {
  const endpoints = stageCameraEndpoints(project, scene, step);
  // The runtime rejects the whole step, so there is nothing to show.
  if (!endpoints || endpoints.issue === 'clip') return null;
  const times = step.durationMs ? [0, 0.25, 0.5, 0.75, 1].map((t) => t * step.durationMs) : [0];
  return {
    from: endpoints.from,
    to: endpoints.to,
    samples: times.map((timeMs) => ({ timeMs, view: sampleStageCamera(endpoints, step, timeMs) })),
  };
}
