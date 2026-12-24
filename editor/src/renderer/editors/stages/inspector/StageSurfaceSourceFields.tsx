import { useTranslation } from 'react-i18next';
import { Switch } from '@/components/ui/switch';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import type { SiblingOutput } from '../stage-room-contexts';

export type StageSurfaceSource = NonNullable<StageNodeData['visualOutput']>;

export interface StageSurfaceSourceFieldsProps {
  value: StageSurfaceSource | undefined;
  // Surfaces produced by this Stage's outputs. A Composition cannot know them.
  surfaces: readonly string[];
  // Outputs of sibling mounts in the Rooms or Session that use this Stage.
  siblings?: readonly SiblingOutput[];
  allowNone?: boolean;
  disabled: boolean;
  onChange: (next: StageSurfaceSource | undefined) => void;
}

export function StageSurfaceSourceFields({
  value,
  surfaces,
  siblings = [],
  allowNone = false,
  disabled,
  onChange,
}: StageSurfaceSourceFieldsProps) {
  const { t } = useTranslation('workspace');
  // IDs cannot contain a slash.
  const key = ({ mount, surface }: { mount?: string; surface: string }) =>
    mount ? `${mount}/${surface}` : surface;
  const options = [
    ...surfaces.map((surface) => ({ key: key({ surface }), label: surface })),
    ...siblings.map((output) => ({
      key: key(output),
      label: t('stageInspector.surfaceSource.sibling', { ...output }),
    })),
  ];
  const missing = value !== undefined && !options.some((option) => option.key === key(value));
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
          value={value ? key(value) : ''}
          disabled={disabled || (!allowNone && options.length === 0)}
          onChange={(event) => {
            const [surface, mount] = event.currentTarget.value.split('/').reverse();
            const { mount: _old, ...rest } = value ?? {};
            if (surface) onChange({ ...rest, surface, ...(mount ? { mount } : {}) });
            else if (allowNone) onChange(undefined);
          }}
          className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          {allowNone || !value ? (
            <option value="">{t('stageInspector.surfaceSource.none')}</option>
          ) : null}
          {missing ? (
            <option value={key(value)}>
              {value.mount
                ? t('stageInspector.surfaceSource.sibling', {
                    mount: value.mount,
                    surface: value.surface,
                  })
                : value.surface}
            </option>
          ) : null}
          {options.map((option) => (
            <option key={option.key} value={option.key}>
              {option.label}
            </option>
          ))}
        </select>
      </label>
      {missing ? (
        <p role="status" className="text-[11px] text-amber-600 dark:text-amber-400">
          {value.mount
            ? t('stageInspector.surfaceSource.missingSibling', {
                mount: value.mount,
                surface: value.surface,
              })
            : t('stageInspector.surfaceSource.missing', { surface: value.surface })}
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
