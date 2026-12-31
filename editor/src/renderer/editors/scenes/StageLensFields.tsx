import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData } from '../../../shared/project-schema/authoring-scenes';
import type { CameraLensField } from '../../../shared/project-schema/authoring-stage-changes';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { SemanticNumberInput } from '../scene-dialogue-fields';
import { SceneInputEasingFields, type StageStepField } from './SceneInputEasingFields';
import { StageTargetSelect } from './StagePlaybackFields';
import {
  clearsLens,
  sampleStageLens,
  stageLensEndpoints,
  stageLensFields,
  stageLensIssue,
  stageLensTargets,
  stageTargetLenses,
  stepLens,
  type CameraLensStep,
  type StageLens,
  type StageLensStep,
} from './stage-lens-preview';

const fallback = { zoom: 1, fovDeg: 60, verticalSize: 10 } as const;

/** The lens channel of either step. It offers only what the target Camera's projection uses. */
export function StageLensControls({
  project,
  scene,
  field,
  step,
  canKeep,
  change,
}: {
  project: AuthoringProject;
  scene: SceneData;
  field: StageStepField;
  step: StageLensStep;
  /** Undefined when the step has no other channel, so it cannot leave the lens out. */
  canKeep?: boolean;
  change: (action: 'keep' | 'set' | 'clear', lens?: StageLens) => void;
}) {
  const { t } = useTranslation('workspace');
  const lenses = stageTargetLenses(project, scene, step);
  const fields = stageLensFields(lenses);
  const lens = stepLens(step);
  const action = lens ? 'set' : clearsLens(step) ? 'clear' : 'keep';
  // A Node without a Camera has no lens. A stale lens stays visible so it can be removed.
  if (!fields.length && action === 'keep') return null;
  const issue = stageLensIssue(lenses, step);
  const displayed = stageLensEndpoints(project, scene, step)?.from;
  const initial = (field: CameraLensField): StageLens => ({
    field,
    value:
      (displayed?.field === field ? displayed.value : undefined) ??
      lenses.find((item) => item?.field === field)?.value ??
      fallback[field],
  });
  const choices = lens && !fields.includes(lens.field) ? [lens.field, ...fields] : fields;
  const name = t('cameraLens.lens');
  return (
    <div className="space-y-1">
      <Label>
        {name}
        <Select
          aria-label={name}
          value={action}
          onValueChange={(next) => {
            if (next === 'keep' || next === 'clear') change(next);
            else if (next === 'set' && !lens && fields[0]) change('set', initial(fields[0]));
          }}
        >
          {canKeep !== undefined && (
            <SelectItem value="keep" disabled={!canKeep && action !== 'keep'}>
              {t('stageTransform.keep')}
            </SelectItem>
          )}
          <SelectItem value="set" disabled={!fields.length && action !== 'set'}>
            {t('stageTransform.set')}
          </SelectItem>
          <SelectItem value="clear">{t('stageTransform.clear')}</SelectItem>
        </Select>
      </Label>
      {lens && choices.length > 1 && (
        <Label>
          {t('cameraLens.field')}
          <Select
            aria-label={t('cameraLens.field')}
            value={lens.field}
            onValueChange={(next) => {
              const field = choices.find((candidate) => candidate === next);
              if (field && field !== lens.field) change('set', initial(field));
            }}
          >
            {choices.map((field) => (
              <SelectItem key={field} value={field} disabled={!fields.includes(field)}>
                {t(`cameraLens.${field}`)}
              </SelectItem>
            ))}
          </Select>
        </Label>
      )}
      {lens && (
        <SemanticNumberInput
          aria-label={t(`cameraLens.${lens.field}`)}
          collection={field.collection}
          recordId={field.recordId}
          pathParts={[
            'events',
            '@' + step.id,
            'set',
            ...(step.type === 'set-camera-lens' ? [] : ['lens']),
            lens.field,
          ]}
          value={lens.value}
          onChange={(event) =>
            change('set', { field: lens.field, value: Number(event.target.value) })
          }
        />
      )}
      {issue && (
        <p role="alert" className="text-xs text-destructive">
          {t(`cameraLens.issues.${issue}`, {
            fields: fields.map((field) => t(`cameraLens.${field}`)).join(', '),
          })}
        </p>
      )}
    </div>
  );
}

export function CameraLensFields({
  project,
  scene,
  field,
  step,
  replace,
}: {
  project: AuthoringProject;
  scene: SceneData;
  field: StageStepField;
  step: CameraLensStep;
  replace: (step: CameraLensStep) => void;
}) {
  const { t } = useTranslation('workspace');
  const [timeMs, setTimeMs] = useState(0);
  const endpoints = stageLensEndpoints(project, scene, step);
  const time = Math.min(timeMs, step.durationMs);
  const sample = endpoints && sampleStageLens(endpoints, step, time);
  return (
    <section data-workbench-anchor="camera-lens" className="space-y-2">
      <StageTargetSelect
        label={t('cameraLens.target')}
        choices={stageLensTargets(project, scene, step.owner)}
        target={step.target}
        onChange={(target) =>
          replace({
            ...step,
            target: { ...target, address: { ...target.address, compositionInstances: [] } },
          })
        }
      />
      <StageLensControls
        project={project}
        scene={scene}
        field={field}
        step={step}
        change={(_action, lens) => {
          const { set: _set, clear: _clear, ...rest } = step;
          replace(lens ? { ...rest, set: { [lens.field]: lens.value } } : { ...rest, clear: true });
        }}
      />
      <SceneInputEasingFields field={field} step={step} replace={replace} />
      {sample ? (
        <div className="space-y-1 text-xs text-muted-foreground">
          {step.durationMs > 0 && (
            <Label>
              {t('stageTransform.preview')}
              <input
                type="range"
                min={0}
                max={step.durationMs}
                value={time}
                onChange={(event) => setTimeMs(Number(event.target.value))}
              />
            </Label>
          )}
          <p data-testid="camera-lens-sample">
            {t(`cameraLens.${sample.field}`)} {Number(sample.value.toFixed(3))}
          </p>
        </div>
      ) : (
        <p className="text-xs text-muted-foreground">{t('cameraLens.previewUnavailable')}</p>
      )}
    </section>
  );
}
