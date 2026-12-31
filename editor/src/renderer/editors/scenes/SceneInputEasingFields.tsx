import { useTranslation } from 'react-i18next';
import { SemanticNumberInput } from '../scene-dialogue-fields';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import type { SceneStepData } from '../../../shared/project-schema/authoring-scenes';
import { sceneMaterialEasingValues } from '../../../shared/project-schema/authoring-stage-changes';

type Step = Extract<
  SceneStepData,
  {
    type: 'set-composition-inputs' | 'set-stage-transform' | 'set-camera-lens' | 'set-stage-camera';
  }
>;

/** Where a step or Dialogue cue is stored, for its numeric drafts. */
export interface StageStepField {
  collection: 'scenes' | 'dialogues';
  recordId: string;
  path: readonly string[];
}

export function SceneInputEasingFields<T extends Step>({
  field,
  step,
  replace,
}: {
  field: StageStepField;
  step: T;
  replace: (step: T) => void;
}) {
  const { t } = useTranslation('workspace');
  const instant = step.durationMs === 0;
  return (
    <>
      <Label>
        {t('inputEasing.duration')}
        <SemanticNumberInput
          collection={field.collection}
          recordId={field.recordId}
          pathParts={[...field.path, 'durationMs']}
          mode="integer"
          min="0"
          value={step.durationMs}
          onChange={(event) =>
            replace({ ...step, durationMs: Math.max(0, Number(event.target.value) || 0) })
          }
        />
      </Label>
      <Label>
        {t('inputEasing.easing')}
        <Select
          disabled={instant}
          value={step.easing}
          onValueChange={(easing) => replace({ ...step, easing: easing as Step['easing'] })}
        >
          {sceneMaterialEasingValues.map((easing) => (
            <SelectItem key={easing} value={easing}>
              {t(`inputEasing.${easing}`)}
            </SelectItem>
          ))}
        </Select>
      </Label>
      <Label>
        {t('inputEasing.clock')}
        <Select
          disabled={instant}
          value={step.clock}
          onValueChange={(clock) => replace({ ...step, clock: clock as Step['clock'] })}
        >
          <SelectItem value="gameplay">{t('inputEasing.gameplay')}</SelectItem>
          <SelectItem value="unscaled">{t('inputEasing.unscaled')}</SelectItem>
        </Select>
      </Label>
      <Label className="flex items-center gap-2">
        {t('inputEasing.await')}
        <Switch
          disabled={instant}
          checked={step.await}
          onCheckedChange={(value) => replace({ ...step, await: value })}
        />
      </Label>
      <Label className="flex items-center gap-2">
        {t('inputEasing.skippable')}
        <Switch
          disabled={instant}
          checked={step.skippable}
          onCheckedChange={(skippable) => replace({ ...step, skippable })}
        />
      </Label>
    </>
  );
}
