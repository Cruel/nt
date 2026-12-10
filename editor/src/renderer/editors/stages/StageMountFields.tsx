import { useTranslation } from 'react-i18next';
import { Input } from '@/components/ui/input';
import { Select, SelectItem } from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import type { z } from 'zod';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { isValidEntityId } from '../../../shared/project-schema/authoring-common';
import { imageNormalizedRectSchema } from '../../../shared/project-schema/authoring-hotspots';
import type { sessionStageMountSchema } from '../../../shared/project-schema/authoring-spatial';

export type StageMount = z.infer<typeof sessionStageMountSchema>;
export type StageMountOptions = Omit<StageMount, 'stage' | 'slotId'>;
export type StageBounds = NonNullable<StageMount['bounds']>;
type StageRecords = AuthoringProject['stages'];
const fullBounds: StageBounds = { x: 0, y: 0, width: 1, height: 1 };

export function StageReferenceSelect({
  value,
  stages,
  disabled,
  onValue,
}: {
  value: StageMount['stage'];
  stages: StageRecords;
  disabled?: boolean;
  onValue: (stage: StageMount['stage']) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <label className="block space-y-1">
      {t('stageMount.stage')}
      <Select
        value={value.$ref.id}
        disabled={disabled}
        onValueChange={(id) => {
          if (id) onValue({ $ref: { collection: 'stages', id } });
        }}
      >
        {!stages[value.$ref.id] && (
          <SelectItem value={value.$ref.id} disabled>
            {value.$ref.id}
          </SelectItem>
        )}
        {Object.values(stages).map((stage) => (
          <SelectItem key={stage.id} value={stage.id}>
            {stage.label}
          </SelectItem>
        ))}
      </Select>
    </label>
  );
}

export function StageSlotField({
  value,
  disabled,
  usedSlots = [],
  onValue,
}: {
  value: string;
  disabled?: boolean;
  usedSlots?: readonly string[];
  onValue: (slot: string) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <label className="block space-y-1">
      {t('stageMount.slot')}
      <Input
        key={value}
        defaultValue={value}
        disabled={disabled}
        onBlur={(event) => {
          const next = event.currentTarget.value.trim();
          if (next !== value && isValidEntityId(next) && !usedSlots.includes(next)) onValue(next);
          else event.currentTarget.value = value;
        }}
      />
    </label>
  );
}

export function StageBoundsFields({
  value,
  disabled,
  onValue,
}: {
  value: StageBounds | undefined;
  disabled?: boolean;
  onValue: (bounds: StageBounds | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <div className="space-y-2">
      <label className="flex items-center gap-2">
        <Switch
          checked={value !== undefined}
          disabled={disabled}
          onCheckedChange={(on) => onValue(on ? { ...fullBounds } : undefined)}
        />
        {t('stageMount.customBounds')}
      </label>
      {value && (
        <div className="grid grid-cols-2 gap-2">
          {(['x', 'y', 'width', 'height'] as const).map((key) => (
            <label className="block space-y-1" key={key}>
              {t('stageMount.' + key)}
              <Input
                key={value[key]}
                type="number"
                min={0}
                max={1}
                step="any"
                defaultValue={value[key]}
                disabled={disabled}
                onBlur={(event) => {
                  const next = event.currentTarget.valueAsNumber;
                  const parsed = imageNormalizedRectSchema.safeParse({ ...value, [key]: next });
                  if (parsed.success && next !== value[key]) onValue(parsed.data);
                  else event.currentTarget.value = String(value[key]);
                }}
              />
            </label>
          ))}
        </div>
      )}
    </div>
  );
}

export function StageMountFields({
  value,
  disabled,
  onValue,
}: {
  value: StageMountOptions;
  disabled?: boolean;
  onValue: (patch: Partial<StageMountOptions>) => void;
}) {
  const { t } = useTranslation('workspace');
  return (
    <div className="space-y-2">
      <label className="block space-y-1">
        {t('stageMount.order')}
        <Input
          key={value.order ?? 0}
          type="number"
          min={-2147483648}
          max={2147483647}
          step={1}
          defaultValue={value.order ?? 0}
          disabled={disabled}
          onBlur={(event) => {
            const order = event.currentTarget.valueAsNumber;
            if (
              Number.isInteger(order) &&
              order >= -2147483648 &&
              order <= 2147483647 &&
              order !== (value.order ?? 0)
            )
              onValue({ order });
            else event.currentTarget.value = String(value.order ?? 0);
          }}
        />
      </label>
      <StageBoundsFields
        value={value.bounds}
        disabled={disabled}
        onValue={(bounds) => onValue({ bounds })}
      />
      <label className="flex items-center gap-2">
        <Switch
          checked={value.visible ?? true}
          disabled={disabled}
          onCheckedChange={(visible) => onValue({ visible })}
        />
        {t('stageMount.visible')}
      </label>
      <label className="flex items-center gap-2">
        <Switch
          checked={value.admitsInput ?? true}
          disabled={disabled}
          onCheckedChange={(admitsInput) => onValue({ admitsInput })}
        />
        {t('stageMount.admitsInput')}
      </label>
      <label className="block space-y-1">
        {t('stageMount.duringModalActivity')}
        <Select
          value={value.duringModalActivity ?? 'hide'}
          disabled={disabled}
          onValueChange={(duringModalActivity) => {
            if (duringModalActivity) onValue({ duringModalActivity });
          }}
        >
          <SelectItem value="hide">{t('stageMount.hide')}</SelectItem>
          <SelectItem value="visible">{t('stageMount.displayOnly')}</SelectItem>
        </Select>
      </label>
    </div>
  );
}
