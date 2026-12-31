import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData } from '../../../shared/project-schema/authoring-scenes';
import { stageCameraSlots, type StageCameraStep } from './stage-camera-choices';
import { initialCameraLens, type CameraLensStep } from './stage-lens-preview';
import { stageTransformTargets, type StageTransformStep } from './stage-transform-preview';

export type StageChangeStep = StageCameraStep | CameraLensStep | StageTransformStep;

/** Points a new step at the first known target, or keeps its placeholder. */
export function initialStageChange(
  project: AuthoringProject,
  scene: SceneData,
  step: StageChangeStep,
): StageChangeStep {
  if (step.type === 'set-camera-lens') return initialCameraLens(project, scene, step);
  for (const owner of ['active-room', 'invocation', 'runtime-session'] as const) {
    if (step.type === 'set-stage-transform') {
      const target = stageTransformTargets(project, scene, owner).values().next().value;
      if (target) return { ...step, owner, target };
      continue;
    }
    for (const [slotId, slot] of stageCameraSlots(project, scene, owner)) {
      const camera = slot.cameras.values().next().value;
      const output = slot.hasViewport ? undefined : slot.outputs[0];
      if (camera && (slot.hasViewport || output))
        return { ...step, owner, target: { slotId, ...(output ? { output } : {}) }, camera };
    }
  }
  return step;
}
