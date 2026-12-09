import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { useProjectStore } from '@/project/project-store';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import {
  projectStageVisualFocus,
  type StageVisualFocusBaseline,
  type StageVisualMaskSources,
  type StageVisualRegion,
} from './stage-visual-focus-session';

/** Build the command only when it reaches the acknowledged Project queue. */
export function commitStageVisualFocus(
  baseline: StageVisualFocusBaseline,
  draft: readonly StageVisualRegion[],
  maskSources: StageVisualMaskSources,
  label: string,
) {
  const instance = useProjectStore.getState().projectInstanceId;
  return projectEdits.execute(() => {
    const state = useProjectStore.getState();
    if (!state.admittedProject || state.projectInstanceId !== instance)
      throw new Error('stale-source');
    const projection = projectStageVisualFocus(state.admittedProject, baseline, draft, maskSources);
    if (!projection.ok) throw new Error(projection.reason);
    const owner = spatialEditOwner(state.admittedProject, 'stages', baseline.origin.stageId);
    if (!owner) throw new Error('stale-source');
    return defaultProjectFieldCommand(
      {
        path: buildJsonPointer([...owner.dataPath, 'nodes']),
        saveUnitId: owner.saveUnitId,
        label,
      },
      toJsonValue(projection.nodes),
    );
  });
}
