import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  cameraSelectionOwnerValues,
  type SceneData,
} from '../../../shared/project-schema/authoring-scenes';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { addressLabel } from '../stages/StageNodeSelector';
import {
  stageCameraIssues,
  stageCameraSelectionOwners,
  stageCameraSlots,
  type StageCameraIssue,
  type StageCameraStep,
} from './stage-camera-choices';

// Output names are kebab-case, so this never collides.
const primaryViewport = '__primary__';

export function StageCameraFields({
  project,
  scene,
  step,
  replace,
}: {
  project: AuthoringProject;
  scene: SceneData;
  step: StageCameraStep;
  replace: (step: StageCameraStep) => void;
}) {
  const { t } = useTranslation('workspace');
  const slots = stageCameraSlots(project, scene, step.owner);
  const slot = slots.get(step.target.slotId);
  const issues = stageCameraIssues(scene, step, slots);
  const owners = stageCameraSelectionOwners(scene, step.owner, slot);
  const cameras = slot?.cameras ?? new Map();
  const camera = step.camera && addressLabel(step.camera);
  const issue = (field: StageCameraIssue) =>
    issues.has(field) && (
      <p role="alert" className="text-xs text-destructive">
        {t(`stageCamera.issues.${field}`)}
      </p>
    );
  const choice = (
    field: StageCameraIssue,
    value: string,
    options: readonly { value: string; label: string; disabled?: boolean }[],
    onChange: (value: string) => void,
    unknownLabel = value,
  ) => (
    <div className="space-y-1">
      <Label>
        {t(`stageCamera.${field}`)}
        <Select
          aria-label={t(`stageCamera.${field}`)}
          value={value}
          onValueChange={(next) => next && onChange(next)}
        >
          {!options.some((option) => option.value === value) && (
            <SelectItem value={value} disabled>
              {t('stageCamera.unavailable', { name: unknownLabel })}
            </SelectItem>
          )}
          {options.map((option) => (
            <SelectItem key={option.value} value={option.value} disabled={option.disabled ?? false}>
              {option.label}
            </SelectItem>
          ))}
        </Select>
      </Label>
      {issue(field)}
    </div>
  );
  const plain = (values: Iterable<string>) => [...values].map((value) => ({ value, label: value }));

  return (
    <section data-workbench-anchor="stage-camera" className="space-y-2">
      {choice('mount', step.target.slotId, plain(slots.keys()), (slotId) => {
        const { output, ...target } = step.target;
        const keep = output && slots.get(slotId)?.outputs.includes(output);
        replace({ ...step, target: { ...target, slotId, ...(keep ? { output } : {}) } });
      })}
      {choice(
        'output',
        step.target.output ?? primaryViewport,
        [
          ...(slot?.hasViewport || !slot
            ? [{ value: primaryViewport, label: t('stageCamera.primaryViewport') }]
            : []),
          ...plain(slot?.outputs ?? []),
        ],
        (value) => {
          const { output: _output, ...target } = step.target;
          replace({
            ...step,
            target: value === primaryViewport ? target : { ...target, output: value },
          });
        },
        step.target.output ?? t('stageCamera.primaryViewport'),
      )}
      {choice(
        'selectionOwner',
        step.selectionOwner,
        cameraSelectionOwnerValues.map((value) => ({
          value,
          label: t(`stageCamera.owners.${value}`),
          disabled: !owners.includes(value) && value !== step.selectionOwner,
        })),
        (value) => replace({ ...step, selectionOwner: value as StageCameraStep['selectionOwner'] }),
      )}
      <Label className="flex items-center gap-2">
        {t('stageCamera.clear')}
        <Switch
          checked={step.clear === true}
          disabled={step.clear === true && cameras.size === 0}
          onCheckedChange={(clear) => {
            const { camera: _camera, clear: _clear, ...rest } = step;
            const [first] = cameras.values();
            if (clear) replace({ ...rest, clear: true });
            else if (first) replace({ ...rest, camera: first });
          }}
        />
      </Label>
      {camera !== undefined &&
        choice('camera', camera, plain(cameras.keys()), (path) => {
          const next = cameras.get(path);
          if (next) replace({ ...step, camera: next });
        })}
    </section>
  );
}
