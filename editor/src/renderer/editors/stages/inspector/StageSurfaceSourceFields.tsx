import { useTranslation } from 'react-i18next';
import { Switch } from '@/components/ui/switch';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';

export type StageSurfaceSource = NonNullable<StageNodeData['visualOutput']>;

export interface StageSurfaceSourceFieldsProps {
  value: StageSurfaceSource | undefined;
  // Surfaces produced by this Stage's outputs. A Composition cannot know them.
  surfaces: readonly string[];
  allowNone?: boolean;
  disabled: boolean;
  onChange: (next: StageSurfaceSource | undefined) => void;
}

export function StageSurfaceSourceFields({
  value,
  surfaces,
  allowNone = false,
  disabled,
  onChange,
}: StageSurfaceSourceFieldsProps) {
  const { t } = useTranslation('workspace');
  const missing = value !== undefined && !surfaces.includes(value.surface);
  const flip = (axis: 'flipX' | 'flipY', on: boolean) => {
    if (!value) return;
    const { [axis]: _old, ...rest } = value;
    onChange(on ? { ...rest, [axis]: true } : rest);
  };
  return (
    <div className="space-y-1.5">
      <label className="block space-y-1">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.surfaceSource.output')}
        </span>
        <select
          aria-label={t('stageInspector.surfaceSource.output')}
          value={value?.surface ?? ''}
          disabled={disabled || (!allowNone && surfaces.length === 0)}
          onChange={(event) => {
            const surface = event.currentTarget.value;
            if (surface) onChange({ ...value, surface });
            else if (allowNone) onChange(undefined);
          }}
          className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          {allowNone || !value ? (
            <option value="">{t('stageInspector.surfaceSource.none')}</option>
          ) : null}
          {missing ? <option value={value.surface}>{value.surface}</option> : null}
          {surfaces.map((surface) => (
            <option key={surface} value={surface}>
              {surface}
            </option>
          ))}
        </select>
      </label>
      {missing ? (
        <p role="status" className="text-[11px] text-amber-600 dark:text-amber-400">
          {t('stageInspector.surfaceSource.missing', { surface: value.surface })}
        </p>
      ) : null}
      {value
        ? (['flipX', 'flipY'] as const).map((axis) => (
            <div key={axis} className="flex items-center justify-between gap-2">
              <span className="text-[11px] text-muted-foreground">
                {t(`stageInspector.surfaceSource.${axis}`)}
              </span>
              <Switch
                size="sm"
                aria-label={t(`stageInspector.surfaceSource.${axis}`)}
                checked={value[axis] ?? false}
                disabled={disabled}
                onCheckedChange={(on) => flip(axis, on)}
              />
            </div>
          ))
        : null}
    </div>
  );
}
