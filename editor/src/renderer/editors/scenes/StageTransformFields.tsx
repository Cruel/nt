import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { SceneData } from '../../../shared/project-schema/authoring-scenes';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { SemanticNumberInput } from '../scene-dialogue-fields';
import { SceneInputEasingFields, type StageStepField } from './SceneInputEasingFields';
import { StageLensControls } from './StageLensFields';
import { StageAimFields } from './StageAimFields';
import { StageTargetSelect } from './StagePlaybackFields';
import { sampleStageLens, stageLensEndpoints } from './stage-lens-preview';
import {
  clearName,
  coveringAmbientEntries,
  sampleStageTransform,
  setsChannel,
  stageTransformChannels,
  stageTransformContext,
  stageTransformEndpoints,
  stageTransformIssues,
  stageTransformTargets,
  type StageTransformChannel,
  type StageTransformStep,
} from './stage-transform-preview';

const axes = ['X', 'Y', 'Z'] as const;
const identity = { position: [0, 0, 0], rotationDeg: [0, 0, 0], scale: [1, 1, 1] } as const;
const readout = (values: readonly number[]) =>
  values.map((value) => String(Number(value.toFixed(3)))).join(', ');

export function StageTransformFields({
  project,
  scene,
  field,
  step,
  replace,
}: {
  project: AuthoringProject;
  scene: SceneData;
  field: StageStepField;
  step: StageTransformStep;
  replace: (step: StageTransformStep) => void;
}) {
  const { t } = useTranslation('workspace');
  const [timeMs, setTimeMs] = useState(0);
  const context = stageTransformContext(project, scene, step);
  const endpoints = context && stageTransformEndpoints(scene, step, context);
  const issues = context && endpoints ? stageTransformIssues(context, step, endpoints) : [];
  const covered = context ? coveringAmbientEntries(project, context, step) : null;
  const time = Math.min(timeMs, step.durationMs);
  const lensEndpoints = stageLensEndpoints(project, scene, step);
  const lens = lensEndpoints && sampleStageLens(lensEndpoints, step, time);
  const only = !step.resetAll && Object.keys(step.set).length + step.clear.length === 1;
  const sample = endpoints && sampleStageTransform(endpoints, step, time);

  const change = (channel: StageTransformChannel, action: string | null) => {
    const { [channel]: current, ...rest } = step.set;
    const { lookAt: _aim, ...unaimed } = rest;
    const set = channel === 'rotationDeg' ? unaimed : rest;
    const clear = step.clear.filter((name) => name !== clearName(channel));
    if (action === 'clear') replace({ ...step, set, clear: [...clear, clearName(channel)] });
    else if (action === 'set') {
      const value = current ?? endpoints?.from[channel] ?? identity[channel];
      replace({ ...step, set: { ...set, [channel]: [...value] }, clear });
    } else if (Object.keys(set).length || clear.length || step.resetAll)
      // The step must keep at least one change.
      replace({ ...step, set, clear });
  };

  return (
    <section data-workbench-anchor="stage-transform" className="space-y-2">
      <StageTargetSelect
        label={t('stageTransform.target')}
        choices={stageTransformTargets(project, scene, step.owner)}
        target={step.target}
        onChange={(target) =>
          replace({
            ...step,
            target: { ...target, address: { ...target.address, compositionInstances: [] } },
          })
        }
      />
      <Label className="flex items-center gap-2">
        {t('stageTransform.resetAll')}
        <Switch
          checked={step.resetAll}
          disabled={step.resetAll && !Object.keys(step.set).length && !step.clear.length}
          onCheckedChange={(resetAll) => replace({ ...step, resetAll })}
        />
      </Label>
      {stageTransformChannels.map((channel) => {
        const name = t(`stageTransform.${channel}`);
        const value = step.set[channel];
        const entry = covered?.get(channel);
        const action = setsChannel(step, channel)
          ? 'set'
          : step.clear.includes(clearName(channel))
            ? 'clear'
            : 'keep';
        return (
          <div key={channel} className="space-y-1">
            <Label>
              {name}
              <Select
                aria-label={name}
                value={action}
                onValueChange={(next) => change(channel, next)}
              >
                <SelectItem value="keep" disabled={only && action !== 'keep'}>
                  {t('stageTransform.keep')}
                </SelectItem>
                <SelectItem value="set">{t('stageTransform.set')}</SelectItem>
                <SelectItem value="clear">{t('stageTransform.clear')}</SelectItem>
              </Select>
            </Label>
            {channel === 'rotationDeg' && action === 'set' && (
              <StageAimFields
                context={context}
                field={field}
                step={step}
                // Solved degrees keep the picture when the author leaves the aim.
                angles={endpoints?.to.rotationDeg ?? identity.rotationDeg}
                replace={replace}
              />
            )}
            {value && (
              <div className="grid grid-cols-3 gap-2">
                {axes.map((axis, index) => (
                  <SemanticNumberInput
                    key={axis}
                    aria-label={t('stageTransform.axis', { channel: name, axis })}
                    collection={field.collection}
                    recordId={field.recordId}
                    pathParts={[...field.path, 'set', channel, String(index)]}
                    // A Canvas Node has one turn. A stray X or Y stays editable so it can be fixed.
                    disabled={
                      channel === 'rotationDeg' &&
                      index < 2 &&
                      Boolean(context?.canvas) &&
                      value[index] === 0
                    }
                    value={value[index]!}
                    onChange={(event) => {
                      const next: [number, number, number] = [...value];
                      next[index] = Number(event.target.value);
                      replace({ ...step, set: { ...step.set, [channel]: next } });
                    }}
                  />
                ))}
              </div>
            )}
            {issues
              .filter((issue) => issue.channel === channel)
              .map((issue) => (
                <p key={issue.code} role="alert" className="text-xs text-destructive">
                  {t(`stageTransform.issues.${issue.code}`)}
                </p>
              ))}
            {entry && (
              <p role="status" className="text-xs text-amber-600">
                {t('stageTransform.returnsToAmbient', { entry })}
              </p>
            )}
          </div>
        );
      })}
      <StageLensControls
        project={project}
        scene={scene}
        field={field}
        step={step}
        canKeep={!only}
        change={(action, next) => {
          const { lens: _lens, ...set } = step.set;
          const clear = step.clear.filter((name) => name !== 'lens');
          replace({
            ...step,
            set: next ? { ...set, lens: { [next.field]: next.value } } : set,
            clear: action === 'clear' ? [...clear, 'lens'] : clear,
          });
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
          <dl data-testid="stage-transform-sample">
            {stageTransformChannels.map((channel) => (
              <div key={channel} className="flex gap-2">
                <dt>{t(`stageTransform.${channel}`)}</dt>
                <dd>{readout(sample[channel])}</dd>
              </div>
            ))}
            {lens && (
              <div className="flex gap-2">
                <dt>{t(`cameraLens.${lens.field}`)}</dt>
                <dd>{readout([lens.value])}</dd>
              </div>
            )}
          </dl>
        </div>
      ) : (
        <p className="text-xs text-muted-foreground">{t('stageTransform.previewUnavailable')}</p>
      )}
    </section>
  );
}
