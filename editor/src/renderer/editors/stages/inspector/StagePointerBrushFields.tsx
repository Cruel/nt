import { useTranslation } from 'react-i18next';
import { parseProjectNumberText } from '@/commands/project-number-input';
import { Switch } from '@/components/ui/switch';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { DurableStageInput, type StageFieldScope } from '../DurableStageInput';

type Brush = NonNullable<NonNullable<StageNodeData['simulationSurface']>['pointerBrush']>;
type Bounds = NonNullable<Brush['interactionBounds']>;

export function StagePointerBrushFields({
  value,
  scope,
  disabled,
  derivedBounds,
  defaultBounds,
  simulation = false,
  onCommit,
}: {
  value: Brush | undefined;
  scope: StageFieldScope;
  disabled: boolean;
  derivedBounds: boolean;
  defaultBounds: Bounds;
  simulation?: boolean;
  onCommit: (value: Brush | undefined) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const number = (
    field: string[],
    label: string,
    current: number,
    update: (next: number) => Promise<boolean>,
    min?: number,
    max?: number,
  ) => (
    <label key={field.join('/')} className="block space-y-1 text-xs">
      <span className="block">{label}</span>
      <DurableStageInput
        scope={scope}
        field={field}
        disabled={disabled}
        inputMode="decimal"
        value={String(current)}
        code="editor.pending-input.number.invalid"
        validate={(raw) => parseProjectNumberText(raw, { min, max }) !== undefined}
        onCommit={(raw) => update(Number(raw))}
      />
    </label>
  );
  const bounds = value?.interactionBounds;
  return (
    <div className="space-y-2">
      <label className="flex items-center gap-2 text-xs">
        <Switch
          checked={Boolean(value)}
          disabled={disabled}
          onCheckedChange={(checked) =>
            void onCommit(
              checked ? (derivedBounds ? {} : { interactionBounds: defaultBounds }) : undefined,
            )
          }
        />
        {t('simulationSurface.pointerBrush')}
      </label>
      {!derivedBounds && (
        <p className="text-xs text-muted-foreground">{t('simulationSurface.boundsHint')}</p>
      )}
      {value && (
        <>
          <div className="grid grid-cols-2 gap-2">
            {simulation &&
              number(
                ['radius'],
                t('simulationSurface.radius'),
                value.radius ?? 0.08,
                (radius) => onCommit({ ...value, radius }),
                Number.MIN_VALUE,
                1,
              )}
            {number(
              ['strength'],
              t('simulationSurface.strength'),
              value.strength ?? 0.05,
              (strength) => onCommit({ ...value, strength }),
              -1,
              1,
            )}
          </div>
          <label className="flex items-center gap-2 text-xs">
            <Switch
              checked={Boolean(bounds)}
              disabled={disabled || !derivedBounds}
              onCheckedChange={(checked) =>
                void onCommit({ ...value, interactionBounds: checked ? defaultBounds : undefined })
              }
            />
            {t('simulationSurface.interactionBounds')}
          </label>
          {bounds && (
            <div className="grid grid-cols-2 gap-2">
              {(['x', 'y', 'width', 'height'] as const).map((key) =>
                number(
                  ['interactionBounds', key],
                  t(`simulationSurface.bounds.${key}`),
                  bounds[key],
                  (next) => onCommit({ ...value, interactionBounds: { ...bounds, [key]: next } }),
                  key === 'width' || key === 'height' ? Number.MIN_VALUE : undefined,
                ),
              )}
            </div>
          )}
        </>
      )}
    </div>
  );
}
