import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData, SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import { cameraSelectionOwnerValues } from '../../../shared/project-schema/authoring-stage-changes';
import type { StageData } from '../../../shared/project-schema/authoring-spatial';
import { addressLabel } from '../stages/StageNodeSelector';
import { stageNodeTargets } from './StagePlaybackFields';

export type StageCameraStep = Extract<SceneStepData, { type: 'set-stage-camera' }>;
export type StageCameraAddress = NonNullable<StageCameraStep['camera']>;
export type StageCameraIssue = 'mount' | 'output' | 'camera' | 'selectionOwner';

export interface StageCameraSlot {
  stages: StageData[];
  /** Named outputs. The first authored viewport also answers to no name. */
  outputs: string[];
  hasViewport: boolean;
  cameras: Map<string, StageCameraAddress>;
}

export const stageCameraOutputName = (output: NonNullable<StageData['outputs']>[number]) =>
  output.target.kind === 'surface' ? output.target.surface : output.id;

/** Every known Stage mount that a Camera step with this owner can address, by slot. */
export function stageCameraSlots(
  project: AuthoringProject,
  scene: SceneData,
  owner: StageCameraStep['owner'],
): Map<string, StageCameraSlot> {
  const slots = new Map<string, StageCameraSlot>();
  stageNodeTargets(project, scene, owner, (node, key, record, target) => {
    if (!('space' in record) || target.address.compositionInstances.length) return false;
    let slot = slots.get(target.slotId);
    if (!slot) {
      slot = { stages: [], outputs: [], hasViewport: false, cameras: new Map() };
      slots.set(target.slotId, slot);
    }
    if (!slot.stages.includes(record)) {
      slot.stages.push(record);
      for (const output of record.outputs ?? []) {
        const name = stageCameraOutputName(output);
        if (name && !slot.outputs.includes(name)) slot.outputs.push(name);
        slot.hasViewport ||= output.target.kind === 'viewport';
      }
    }
    if (node.camera)
      slot.cameras.set(addressLabel(target.address), {
        ...target.address,
        compositionInstances: [],
      });
    return false;
  });
  return slots;
}

/** The selection owners that this mount accepts. */
export function stageCameraSelectionOwners(
  scene: SceneData,
  owner: StageCameraStep['owner'],
  slot: StageCameraSlot | undefined,
): StageCameraStep['selectionOwner'][] {
  const isolated = scene.stage.kind !== 'inherited';
  return cameraSelectionOwnerValues.filter((value) => {
    if (value === 'invocation') return true;
    if (value === 'runtime-session') return owner === 'runtime-session';
    if (owner === 'runtime-session' || (isolated && owner === 'invocation')) return false;
    if (value === 'active-room') return true;
    return !isolated && (!slot || slot.stages.some((stage) => stage.continuity === 'continuous'));
  });
}

/** Problems that this project can prove. A slot that only Lua fills has none. */
export function stageCameraIssues(
  scene: SceneData,
  step: StageCameraStep,
  slots: ReadonlyMap<string, StageCameraSlot>,
): Set<StageCameraIssue> {
  const issues = new Set<StageCameraIssue>();
  const slot = slots.get(step.target.slotId);
  if (!stageCameraSelectionOwners(scene, step.owner, slot).includes(step.selectionOwner))
    issues.add('selectionOwner');
  if (!slot) {
    issues.add('mount');
    return issues;
  }
  if (step.target.output ? !slot.outputs.includes(step.target.output) : !slot.hasViewport)
    issues.add('output');
  if (step.camera && !slot.cameras.has(addressLabel(step.camera))) issues.add('camera');
  return issues;
}
