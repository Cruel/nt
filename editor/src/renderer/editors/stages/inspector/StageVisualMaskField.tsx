import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Switch } from '@/components/ui/switch';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  visualMaskAllowed,
  visualMaskNeedsBounds,
  visualMaskRules,
} from '../../../../shared/project-schema/stage-node-attachments';
import type { SiblingOutput } from '../stage-room-contexts';
import { StageAssetSelect } from './StageAssetSelect';
import { StageParameterField } from './StageParameterField';
import { StageSurfaceSourceFields } from './StageSurfaceSourceFields';

type MaskData = NonNullable<NonNullable<StageNodeData['compositing']>['mask']>;
export type VisualMaskScrubParameter = 'offset' | 'scale' | 'rotation' | 'cutoff' | 'feather';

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
  onScrub,
  onScrubCancel,
  onCommit,
}: {
  node: StageNodeData;
  project: AuthoringProject | null | undefined;
  value: MaskData | undefined;
  surfaces: readonly string[];
  siblings: readonly SiblingOutput[];
  disabled: boolean;
  onScrub?: (parameter: VisualMaskScrubParameter, next: number | [number, number]) => void;
  onScrubCancel?: () => void;
  onCommit: (next: MaskData | undefined) => Promise<unknown>;
}) {
  const { t } = useTranslation('workspace');
  const allowed = visualMaskAllowed(node);
  const needsBounds = visualMaskNeedsBounds(node);
  const coordinates = value?.coordinates ?? visualMaskRules.defaultCoordinates;
  const local = coordinates === 'local';
  const threshold = (value?.coverage ?? visualMaskRules.defaultCoverage) === 'threshold';
  // Bound settings stay reachable while another coverage ignores them.
  const thresholdBound = (['cutoff', 'feather'] as const).some(
    (parameter) => node.bindings?.[`compositing.mask.${parameter}`] !== undefined,
  );
  // The image and the live output replace each other; every other setting stays.
  const { image: _image, output: _output, ...settings } = value ?? {};
  const patch = (next: Partial<MaskData>) => (value ? onCommit({ ...value, ...next }) : undefined);

  const number = (
    name: VisualMaskScrubParameter,
    options: { step?: number; componentLabels?: readonly [string, string] } = {},
  ) => (
    <StageParameterField
      address={{ attachment: 'compositing', parameter: `mask.${name}` }}
      label={t(`stageInspector.compositing.mask.${name}`)}
      value={value?.[name]}
      disabled={disabled}
      onScrub={onScrub && value ? (next) => onScrub(name, next) : undefined}
      onScrubCancel={onScrubCancel}
      onCommit={(next) => patch({ [name]: next } as Partial<MaskData>)}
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
      <StageAssetSelect
        label={t('stageInspector.compositing.mask.image')}
        emptyLabel={t('stageInspector.compositing.mask.none')}
        project={project}
        value={value?.image}
        disabled={disabled || (!allowed && !value)}
        onChange={(image) => void onCommit(image ? { ...settings, image } : undefined)}
      />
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
          {number('offset', { step: local ? 1 : undefined })}
          {number('scale', { componentLabels: ['W', 'H'] })}
          {number('rotation')}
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
          {threshold || thresholdBound ? (
            <div className="grid grid-cols-2 gap-1">
              {number('cutoff')}
              {number('feather')}
            </div>
          ) : null}
        </>
      ) : null}
    </div>
  );
}
