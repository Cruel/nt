import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import {
  cameraLensFields,
  type CameraLensField,
} from '../../../shared/project-schema/authoring-stage-changes';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { addressLabel } from '../stages/StageNodeSelector';
import { stageNodeTargets } from './StagePlaybackFields';
import { easingCurves, type StageTransformStep } from './stage-transform-preview';

export type CameraLensStep = Extract<SceneStepData, { type: 'set-camera-lens' }>;
export type StageLensStep = CameraLensStep | StageTransformStep;
export type StageLens = { field: CameraLensField; value: number };
export type StageLensIssue = 'notCamera' | 'projection' | 'range';

/** The native lens of an authored Camera, with the runtime defaults. */
function authoredLens(node: StageNodeData): StageLens | null {
  const camera = node.camera;
  if (!camera) return null;
  switch (camera.projection) {
    case 'canvas-2d':
      return { field: 'zoom', value: camera.zoom ?? 1 };
    case 'perspective-3d':
      return { field: 'fovDeg', value: camera.fovDeg ?? 60 };
    case 'orthographic-3d':
      return { field: 'verticalSize', value: camera.verticalSize ?? 10 };
  }
}

/** Public Camera Nodes that a lens step can name. */
export function stageLensTargets(
  project: AuthoringProject,
  scene: SceneData,
  owner: StageLensStep['owner'],
) {
  return stageNodeTargets(
    project,
    scene,
    owner,
    (node, _key, _record, target) =>
      Boolean(node.camera) && !target.address.compositionInstances.length,
  );
}

/** The lens of the target Node in each known Stage, or null where it has no Camera. */
export function stageTargetLenses(
  project: AuthoringProject,
  scene: SceneData,
  step: Pick<StageLensStep, 'owner' | 'target'>,
): (StageLens | null)[] {
  const wanted = step.target.slotId + ' / ' + addressLabel(step.target.address);
  const lenses: (StageLens | null)[] = [];
  stageNodeTargets(project, scene, step.owner, (node, key) => {
    if (key === wanted) lenses.push(authoredLens(node));
    return false;
  });
  return lenses;
}

/** The lens fields that the target accepts. All of them while no known Stage has the target. */
export const stageLensFields = (lenses: readonly (StageLens | null)[]): CameraLensField[] =>
  cameraLensFields.filter(
    (field) => !lenses.length || lenses.some((lens) => lens?.field === field),
  );

export function stepLens(step: StageLensStep): StageLens | null {
  const set = step.type === 'set-camera-lens' ? step.set : step.set.lens;
  const field = cameraLensFields.find((name) => set?.[name] !== undefined);
  return field ? { field, value: set![field]! } : null;
}

export const clearsLens = (step: StageLensStep) =>
  step.type === 'set-camera-lens' ? step.clear === true : step.clear.includes('lens');

/** Problems that this project can prove. A slot that only Lua fills has none. */
export function stageLensIssue(
  lenses: readonly (StageLens | null)[],
  step: StageLensStep,
): StageLensIssue | null {
  const lens = stepLens(step);
  if (!lens && !clearsLens(step)) return null;
  const fields = stageLensFields(lenses);
  if (!fields.length) return 'notCamera';
  if (!lens) return null;
  if (!fields.includes(lens.field)) return 'projection';
  return lens.value > 0 && (lens.field !== 'fovDeg' || lens.value < 180) ? null : 'range';
}

/** The settled lens before and after a step, or null unless one valid Camera is known. */
export function stageLensEndpoints(
  project: AuthoringProject,
  scene: SceneData,
  step: StageLensStep,
): { from: StageLens; to: StageLens } | null {
  const lenses = stageTargetLenses(project, scene, step);
  const [base] = lenses;
  if (!base || lenses.length !== 1 || stageLensIssue(lenses, step)) return null;
  const apply = (current: StageLens, event: StageLensStep) => {
    const set = stepLens(event);
    if (set) return set.field === base.field ? set : current;
    return clearsLens(event) ? base : current;
  };
  let from = base;
  for (const event of scene.events) {
    if (event.id === step.id) break;
    if (
      (event.type === 'set-camera-lens' || event.type === 'set-stage-transform') &&
      event.enabled &&
      event.owner === step.owner &&
      event.target.slotId === step.target.slotId &&
      addressLabel(event.target.address) === addressLabel(step.target.address)
    )
      from = apply(from, event);
  }
  return { from, to: apply(from, step) };
}

/** The eased lens at a time after the step starts, on the same curve as the transform. */
export function sampleStageLens(
  { from, to }: { from: StageLens; to: StageLens },
  step: Pick<StageLensStep, 'durationMs' | 'easing'>,
  timeMs: number,
): StageLens {
  if (step.durationMs <= 0 || timeMs >= step.durationMs) return to;
  if (timeMs <= 0) return from;
  const progress = easingCurves[step.easing](timeMs / step.durationMs);
  return { field: to.field, value: from.value + (to.value - from.value) * progress };
}

/** What the derived Scene preview document says about the lens of a step. */
export function stageLensPreview(project: AuthoringProject, scene: SceneData, step: StageLensStep) {
  const endpoints = stageLensEndpoints(project, scene, step);
  if (!endpoints) return null;
  const times = step.durationMs ? [0, 0.25, 0.5, 0.75, 1].map((t) => t * step.durationMs) : [0];
  return {
    ...endpoints,
    samples: times.map((timeMs) => ({ timeMs, lens: sampleStageLens(endpoints, step, timeMs) })),
  };
}

/** A new lens step on the first public Camera that shows its authored lens. */
export function initialCameraLens(
  project: AuthoringProject,
  scene: SceneData,
  step: CameraLensStep,
): CameraLensStep {
  for (const owner of ['active-room', 'invocation', 'runtime-session'] as const) {
    const target = stageLensTargets(project, scene, owner).values().next().value;
    if (!target) continue;
    const { clear: _clear, ...next } = { ...step, owner, target };
    const lens = stageTargetLenses(project, scene, next).find((value) => value !== null);
    if (lens) return { ...next, set: { [lens.field]: lens.value } };
  }
  return step;
}
