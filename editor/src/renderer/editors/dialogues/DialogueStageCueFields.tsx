import { useTranslation } from 'react-i18next';

import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import type {
  DialogueLineCue,
  DialogueSegmentData,
} from '../../../shared/project-schema/authoring-dialogues';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  defaultSceneData,
  parseSceneData,
  type SceneData,
} from '../../../shared/project-schema/authoring-scenes';
import {
  defaultCameraLensChange,
  defaultStageCameraSelection,
  defaultStageTransformChange,
  scenePresentationOwnerValues,
} from '../../../shared/project-schema/authoring-stage-changes';
import {
  compareCuePositions,
  type CuePosition,
} from '../../../shared/project-schema/displayed-text';
import { StageCameraFields } from '../scenes/StageCameraFields';
import { CameraLensFields } from '../scenes/StageLensFields';
import { StageTransformFields } from '../scenes/StageTransformFields';
import { initialStageChange, type StageChangeStep } from '../scenes/stage-change-initial';

export const dialogueStageCueKinds = [
  'set-stage-camera',
  'set-stage-transform',
  'set-camera-lens',
] as const;
export type DialogueStageCueKind = (typeof dialogueStageCueKinds)[number];
export type DialogueStageCue = Extract<DialogueLineCue, { kind: DialogueStageCueKind }>;

export const isDialogueStageCue = (cue: DialogueLineCue): cue is DialogueStageCue =>
  (dialogueStageCueKinds as readonly string[]).includes(cue.kind);

const stepHost = {
  label: 'Cue',
  enabled: true,
  timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
  completionDependencies: [],
};

// The cue and the Scene step hold the same change. Only their identity fields differ.
function asStep(cue: DialogueStageCue): StageChangeStep {
  const { kind, position: _position, ...change } = cue;
  return { ...stepHost, ...change, type: kind } as StageChangeStep;
}
function asCue(step: StageChangeStep, position: CuePosition): DialogueStageCue {
  const {
    type,
    label: _label,
    enabled: _enabled,
    timeline: _timeline,
    completionDependencies: _dependencies,
    ...change
  } = step;
  return { ...change, kind: type, position } as DialogueStageCue;
}

/**
 * The Dialogue as an inherited Scene, for the shared Stage controls. Any Scene can call the
 * Dialogue, so its Stage mounts count. The Stage cues of the Sequence settle in order.
 */
function dialogueStageHost(
  project: AuthoringProject,
  segments: readonly DialogueSegmentData[],
): SceneData {
  const mounts = Object.entries(project.scenes).flatMap(([sceneId, record]) =>
    (parseSceneData(record.data)?.events ?? [])
      .filter((event) => event.type === 'mount-stage')
      .map((event) => ({ ...event, id: `${sceneId}/${event.id}` })),
  );
  const cues = segments.flatMap((segment) =>
    segment.type === 'line'
      ? [...segment.cues]
          .sort((left, right) => compareCuePositions(left.position, right.position))
          .filter(isDialogueStageCue)
      : [],
  );
  return {
    ...defaultSceneData(),
    stage: { kind: 'inherited' },
    events: [...mounts, ...cues.map(asStep)],
  };
}

export function createDialogueStageCue(
  project: AuthoringProject,
  kind: DialogueStageCueKind,
  id: string,
  position: CuePosition,
): DialogueStageCue {
  const common = { ...stepHost, id };
  const step: StageChangeStep =
    kind === 'set-stage-camera'
      ? { ...common, type: kind, ...defaultStageCameraSelection() }
      : kind === 'set-camera-lens'
        ? { ...common, type: kind, ...defaultCameraLensChange() }
        : { ...common, type: kind, ...defaultStageTransformChange() };
  return asCue(initialStageChange(project, dialogueStageHost(project, []), step), position);
}

export function DialogueStageCueFields({
  project,
  dialogueId,
  segments,
  pathParts,
  cue,
  onChange,
}: {
  project: AuthoringProject;
  dialogueId: string;
  /** The Sequence that owns the cue. */
  segments: readonly DialogueSegmentData[];
  pathParts: readonly string[];
  cue: DialogueStageCue;
  onChange: (cue: DialogueStageCue) => void;
}) {
  const { t } = useTranslation('workspace');
  const step = asStep(cue);
  const shared = {
    project,
    scene: dialogueStageHost(project, segments),
    field: { collection: 'dialogues' as const, recordId: dialogueId, path: pathParts },
    replace: (next: StageChangeStep) => onChange(asCue(next, cue.position)),
  };
  return (
    <div className="space-y-2">
      <Label>
        {t('dialogueStageCues.owner')}
        <Select
          aria-label={t('dialogueStageCues.owner')}
          value={cue.owner}
          onValueChange={(owner) => onChange({ ...cue, owner: owner as DialogueStageCue['owner'] })}
        >
          {scenePresentationOwnerValues.map((owner) => (
            <SelectItem key={owner} value={owner}>
              {t(`dialogueStageCues.owners.${owner}`)}
            </SelectItem>
          ))}
        </Select>
      </Label>
      {step.type === 'set-stage-camera' ? (
        <StageCameraFields {...shared} step={step} />
      ) : step.type === 'set-camera-lens' ? (
        <CameraLensFields {...shared} step={step} />
      ) : (
        <StageTransformFields {...shared} step={step} />
      )}
    </div>
  );
}
