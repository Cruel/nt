import { useTranslation } from 'react-i18next';
import { DurableStageInput, type StageFieldScope } from './DurableStageInput';
import { parseProjectNumberText } from '@/commands/project-number-input';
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
  scope,
  value,
  disabled,
  usedSlots = [],
  onValue,
}: {
  scope: StageFieldScope;
  value: string;
  disabled?: boolean;
  usedSlots?: readonly string[];
  onValue: (slot: string) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  return (
    <label className="block space-y-1">
      {t('stageMount.slot')}
      <DurableStageInput
        scope={scope}
        field={['slotId']}
        value={value}
        disabled={disabled}
        code="editor.pending-input.id.invalid"
        validate={(raw) => isValidEntityId(raw) && !usedSlots.includes(raw)}
        onCommit={onValue}
      />
    </label>
  );
}

export function StageBoundsFields({
  scope,
  value,
  disabled,
  onValue,
}: {
  scope: StageFieldScope;
  value: StageBounds | undefined;
  disabled?: boolean;
  onValue: (bounds: StageBounds | undefined) => Promise<boolean>;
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
              <DurableStageInput
                scope={scope}
                field={['bounds', key]}
                inputMode="decimal"
                value={String(value[key])}
                disabled={disabled}
                code="editor.pending-input.number.invalid"
                validate={(raw) => {
                  const next = parseProjectNumberText(raw, { min: 0, max: 1 });
                  return (
                    next !== undefined &&
                    imageNormalizedRectSchema.safeParse({ ...value, [key]: next }).success
                  );
                }}
                onCommit={(raw) => onValue({ ...value, [key]: Number(raw) })}
              />
            </label>
          ))}
        </div>
      )}
    </div>
  );
}

export function StageMountFields({
  scope,
  value,
  disabled,
  onValue,
}: {
  scope: StageFieldScope;
  value: StageMountOptions;
  disabled?: boolean;
  onValue: (patch: Partial<StageMountOptions>) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  return (
    <div className="space-y-2">
      <label className="block space-y-1">
        {t('stageMount.order')}
        <DurableStageInput
          scope={scope}
          field={['order']}
          inputMode="numeric"
          value={String(value.order ?? 0)}
          disabled={disabled}
          code="editor.pending-input.number.invalid"
          validate={(raw) =>
            parseProjectNumberText(raw, { mode: 'integer', min: -2147483648, max: 2147483647 }) !==
            undefined
          }
          onCommit={(raw) => onValue({ order: Number(raw) })}
        />
      </label>
      <StageBoundsFields
        scope={scope}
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
            if (duringModalActivity) void onValue({ duringModalActivity });
          }}
        >
          <SelectItem value="hide">{t('stageMount.hide')}</SelectItem>
          <SelectItem value="visible">{t('stageMount.displayOnly')}</SelectItem>
        </Select>
      </label>
    </div>
  );
}
