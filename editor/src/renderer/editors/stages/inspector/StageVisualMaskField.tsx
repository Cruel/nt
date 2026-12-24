import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Switch } from '@/components/ui/switch';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  maximumLocalEdge,
  visualMaskAllowed,
  visualMaskNeedsBounds,
  visualMaskRules,
} from '../../../../shared/project-schema/stage-node-attachments';
import type { SiblingOutput } from '../stage-room-contexts';
import { ScrubNumberField } from './ScrubNumberField';
import { StageSurfaceSourceFields } from './StageSurfaceSourceFields';

type MaskData = NonNullable<NonNullable<StageNodeData['compositing']>['mask']>;

const selectClass =
  'block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50';

/** Edits the one Visual Mask of a Compositing attachment. */
export function StageVisualMaskField({
  node,
  project,
  value,
  surfaces,
  siblings,
  disabled,
  onCommit,
}: {
  node: StageNodeData;
  project: AuthoringProject | null | undefined;
  value: MaskData | undefined;
  surfaces: readonly string[];
  siblings: readonly SiblingOutput[];
  disabled: boolean;
  onCommit: (next: MaskData | undefined) => Promise<unknown>;
}) {
  const { t } = useTranslation('workspace');
  const images = project
    ? Object.values(project.assets)
        .filter((record) => record.data.kind === 'image')
        .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))
    : [];
  const allowed = visualMaskAllowed(node);
  const needsBounds = visualMaskNeedsBounds(node);
  const coordinates = value?.coordinates ?? visualMaskRules.defaultCoordinates;
  const local = coordinates === 'local';
  const threshold = (value?.coverage ?? visualMaskRules.defaultCoverage) === 'threshold';
  const offset = value?.offset ?? [0, 0];
  const scale = value?.scale ?? [1, 1];
  // The image and the live output replace each other; every other setting stays.
  const { image: _image, output: _output, ...settings } = value ?? {};
  const patch = (next: Partial<MaskData>) => (value ? onCommit({ ...value, ...next }) : undefined);

  const number = (
    label: string,
    ariaLabel: string,
    current: number,
    commit: (next: number) => Partial<MaskData>,
    options: { min?: number; max?: number; step: number },
  ) => (
    <ScrubNumberField
      label={label}
      ariaLabel={ariaLabel}
      value={current}
      disabled={disabled}
      onCommit={(next) => patch(commit(next))}
      {...options}
    />
  );
  const choice = <K extends 'channel' | 'coordinates' | 'coverage'>(
    key: K,
    options: readonly string[],
    current: string,
    optionDisabled?: (option: string) => boolean,
  ) => (
    <label className="block space-y-1">
      <span className="text-[11px] text-muted-foreground">
        {t(`stageInspector.compositing.mask.${key}`)}
      </span>
      <select
        aria-label={t(`stageInspector.compositing.mask.${key}`)}
        value={current}
        disabled={disabled}
        onChange={(event) => void patch({ [key]: event.currentTarget.value } as Partial<MaskData>)}
        className={selectClass}
      >
        {options.map((option) => (
          <option key={option} value={option} disabled={optionDisabled?.(option)}>
            {t(`stageInspector.compositing.mask.options.${option}`)}
          </option>
        ))}
      </select>
    </label>
  );

  return (
    <div className="space-y-1">
      <div className="flex items-center justify-between">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.mask.title')}
        </span>
        {value ? (
          <Button
            type="button"
            size="xs"
            variant="ghost"
            disabled={disabled}
            aria-label={t('stageInspector.compositing.mask.remove')}
            onClick={() => void onCommit(undefined)}
          >
            {t('stageInspector.layering2d.clear')}
          </Button>
        ) : null}
      </div>
      <select
        aria-label={t('stageInspector.compositing.mask.image')}
        value={value?.image?.$ref.id ?? ''}
        disabled={disabled || (!allowed && !value)}
        onChange={(event) => {
          const id = event.currentTarget.value;
          void onCommit(
            id ? { ...settings, image: { $ref: { collection: 'assets', id } } } : undefined,
          );
        }}
        className={selectClass}
      >
        <option value="">{t('stageInspector.compositing.mask.none')}</option>
        {images.map((record) => (
          <option key={record.id} value={record.id}>
            {record.label}
          </option>
        ))}
      </select>
      {value?.output || (allowed && surfaces.length + siblings.length > 0) ? (
        <StageSurfaceSourceFields
          allowNone
          value={value?.output}
          surfaces={surfaces}
          siblings={siblings}
          disabled={disabled}
          onChange={(output) => void onCommit(output ? { ...settings, output } : undefined)}
        />
      ) : null}
      {allowed ? null : (
        <p className="text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.mask.requiresTransparentMesh')}
        </p>
      )}
      {value ? (
        <>
          <div className="grid grid-cols-2 gap-1">
            {choice(
              'channel',
              visualMaskRules.channels,
              value.channel ?? visualMaskRules.defaultChannel,
            )}
            {choice(
              'coordinates',
              visualMaskRules.coordinates,
              coordinates,
              (option) => option === 'local' && needsBounds,
            )}
          </div>
          {needsBounds ? (
            <p className="text-[11px] text-muted-foreground">
              {t('stageInspector.compositing.mask.requiresBounds')}
            </p>
          ) : null}
          <div className="grid grid-cols-2 gap-1">
            {([0, 1] as const).map((axis) => {
              const label = axis ? 'Y' : 'X';
              return (
                <div key={label} className="space-y-1">
                  {number(
                    label,
                    `${t('stageInspector.compositing.mask.offset')} ${label}`,
                    offset[axis],
                    (next) => ({ offset: axis ? [offset[0], next] : [next, offset[1]] }),
                    { min: -maximumLocalEdge, max: maximumLocalEdge, step: local ? 1 : 0.01 },
                  )}
                  {number(
                    axis ? 'H' : 'W',
                    `${t('stageInspector.compositing.mask.scale')} ${label}`,
                    scale[axis],
                    (next) => ({ scale: axis ? [scale[0], next] : [next, scale[1]] }),
                    { min: 0.001, max: maximumLocalEdge, step: 0.01 },
                  )}
                </div>
              );
            })}
          </div>
          {number(
            '°',
            t('stageInspector.compositing.mask.rotation'),
            value.rotation ?? 0,
            (rotation) => ({ rotation }),
            { step: 1 },
          )}
          <label className="flex items-center justify-between gap-2 text-[11px] text-muted-foreground">
            {t('stageInspector.compositing.mask.invert')}
            <Switch
              aria-label={t('stageInspector.compositing.mask.invert')}
              checked={value.invert ?? false}
              disabled={disabled}
              onCheckedChange={(invert) => void patch({ invert })}
            />
          </label>
          {choice(
            'coverage',
            visualMaskRules.coverage,
            value.coverage ?? visualMaskRules.defaultCoverage,
          )}
          {threshold ? (
            <div className="grid grid-cols-2 gap-1">
              {number(
                t('stageInspector.compositing.mask.cutoff'),
                t('stageInspector.compositing.mask.cutoff'),
                value.cutoff ?? 0.5,
                (cutoff) => ({ cutoff }),
                { min: 0, max: 1, step: 0.01 },
              )}
              {number(
                t('stageInspector.compositing.mask.feather'),
                t('stageInspector.compositing.mask.feather'),
                value.feather ?? 0,
                (feather) => ({ feather }),
                { min: 0, max: 1, step: 0.01 },
              )}
            </div>
          ) : null}
        </>
      ) : null}
    </div>
  );
}
