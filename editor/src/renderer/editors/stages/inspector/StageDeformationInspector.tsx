import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  deformationRules,
  stageParameters,
} from '../../../../shared/project-schema/stage-node-attachments';
import { StageImageSelect } from './StageImageSelect';
import { StageParameterField } from './StageParameterField';

type DeformationData = NonNullable<StageNodeData['deformation']>;

const selectClass =
  'h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50';

export function StageDeformationInspector({
  project,
  deformation,
  disabled,
  onCommit,
}: {
  project: AuthoringProject | null | undefined;
  deformation: DeformationData;
  disabled: boolean;
  onCommit: (next: DeformationData) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const { influence } = deformation;
  const channels = deformationRules.influence;
  return (
    <div className="space-y-1.5">
      {stageParameters('deformation', deformation.kind, 'authored').map((descriptor) => {
        const { parameter, type } = descriptor;
        const label = t(`stageInspector.deformation.${deformation.kind}.${parameter}`);
        return (
          <div key={parameter} className="space-y-1">
            {type === 'vector2' ? (
              <span className="text-[11px] text-muted-foreground">{label}</span>
            ) : null}
            <StageParameterField
              address={descriptor}
              label={label}
              value={deformation[parameter as 'amplitude' | 'direction']}
              disabled={disabled}
              onCommit={(next) => onCommit({ ...deformation, [parameter]: next })}
            />
          </div>
        );
      })}
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.deformation.clock')}
        </span>
        <select
          aria-label={t('stageInspector.deformation.clock')}
          value={deformation.clock ?? deformationRules.defaultClock}
          disabled={disabled}
          onChange={(event) =>
            void onCommit({
              ...deformation,
              clock: event.currentTarget.value as DeformationData['clock'],
            })
          }
          className={selectClass}
        >
          {deformationRules.clocks.map((clock) => (
            <option key={clock} value={clock}>
              {t(`stageInspector.deformation.clocks.${clock}`)}
            </option>
          ))}
        </select>
      </label>
      <span className="text-[11px] text-muted-foreground">
        {t('stageInspector.deformation.influence')}
      </span>
      <StageImageSelect
        label={t('stageInspector.deformation.influence')}
        emptyLabel={t('stageInspector.deformation.fullStrength')}
        project={project}
        value={influence?.image}
        disabled={disabled}
        onChange={(image) => {
          const { influence: _old, ...rest } = deformation;
          void onCommit(image ? { ...rest, influence: { ...influence, image } } : rest);
        }}
      />
      {influence ? (
        <label className="flex items-center justify-between gap-2">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.deformation.channel')}
          </span>
          <select
            aria-label={t('stageInspector.deformation.channel')}
            value={influence.channel ?? channels.defaultChannel}
            disabled={disabled}
            onChange={(event) =>
              void onCommit({
                ...deformation,
                influence: {
                  ...influence,
                  channel: event.currentTarget.value as (typeof channels.channels)[number],
                },
              })
            }
            className={selectClass}
          >
            {channels.channels.map((channel) => (
              <option key={channel} value={channel}>
                {t(`stageInspector.compositing.mask.options.${channel}`)}
              </option>
            ))}
          </select>
        </label>
      ) : null}
    </div>
  );
}
