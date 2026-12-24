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
type SwayData = Extract<DeformationData, { kind: 'sway' }>;
type WeightedTransformData = Extract<DeformationData, { kind: 'weightedTransform' }>;
interface EditorProps<T extends DeformationData> {
  project: AuthoringProject | null | undefined;
  deformation: T;
  disabled: boolean;
  onCommit: (next: DeformationData) => Promise<boolean>;
}

const selectClass =
  'h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50';

export function StageDeformationInspector(props: EditorProps<DeformationData>) {
  const { t } = useTranslation('workspace');
  const { deformation, disabled, onCommit } = props;
  const image = deformation.influence?.image;
  return (
    <div className="space-y-1.5">
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.deformation.kind')}
        </span>
        <select
          aria-label={t('stageInspector.deformation.kind')}
          value={deformation.kind}
          disabled={disabled}
          onChange={(event) => {
            const kind = event.currentTarget.value as DeformationData['kind'];
            if (kind === 'sway') void onCommit({ kind, ...(image && { influence: { image } }) });
            else if (image) void onCommit({ kind, influence: { image }, r: {} });
          }}
          className={selectClass}
        >
          {deformationRules.behaviors.map((kind) => {
            const blocked = kind === 'weightedTransform' && !image;
            return (
              <option
                key={kind}
                value={kind}
                disabled={blocked}
                title={blocked ? t('stageInspector.deformation.influenceFirst') : undefined}
              >
                {t(`stageInspector.deformation.kinds.${kind}`)}
              </option>
            );
          })}
        </select>
      </label>
      {deformation.kind === 'sway' ? (
        <SwayFields {...props} deformation={deformation} />
      ) : (
        <WeightedTransformFields {...props} deformation={deformation} />
      )}
    </div>
  );
}

/** Every number of one behavior, or of one of its slots, in contract order. */
function ParameterFields({
  kind,
  influence,
  values,
  disabled,
  onChange,
}: {
  kind: DeformationData['kind'];
  influence?: string;
  values: object;
  disabled: boolean;
  onChange: (parameter: string, next: number | [number, number]) => unknown;
}) {
  const { t } = useTranslation('workspace');
  return stageParameters('deformation', kind, 'authored').map((descriptor) => {
    const { parameter, type } = descriptor;
    const name = t(`stageInspector.deformation.${kind}.${parameter}`);
    const label = influence ? `${influence.toUpperCase()} ${name}` : name;
    return (
      <div key={parameter} className="space-y-1">
        {type === 'vector2' ? (
          <span className="text-[11px] text-muted-foreground">{label}</span>
        ) : null}
        <StageParameterField
          address={{ attachment: 'deformation', behavior: kind, influence, parameter }}
          label={label}
          value={(values as Record<string, number | [number, number] | undefined>)[parameter]}
          disabled={disabled}
          onCommit={(next) => onChange(parameter, next)}
        />
      </div>
    );
  });
}

function WeightedTransformFields({
  project,
  deformation,
  disabled,
  onCommit,
}: EditorProps<WeightedTransformData>) {
  const { t } = useTranslation('workspace');
  return (
    <>
      <span className="text-[11px] text-muted-foreground">
        {t('stageInspector.deformation.influence')}
      </span>
      <StageImageSelect
        label={t('stageInspector.deformation.influence')}
        project={project}
        value={deformation.influence.image}
        disabled={disabled}
        onChange={(image) => image && void onCommit({ ...deformation, influence: { image } })}
      />
      {deformationRules.influence.channels.map((channel) => {
        const slot = deformation[channel];
        return (
          <div key={channel} className="space-y-1.5 border-t border-border pt-1.5">
            <label className="flex items-center gap-2 text-[11px] text-muted-foreground">
              <input
                type="checkbox"
                checked={slot !== undefined}
                disabled={disabled}
                onChange={(event) => {
                  const { [channel]: _old, ...rest } = deformation;
                  void onCommit(event.currentTarget.checked ? { ...rest, [channel]: {} } : rest);
                }}
              />
              {t(`stageInspector.compositing.mask.options.${channel}`)}
            </label>
            {slot ? (
              <ParameterFields
                kind={deformation.kind}
                influence={channel}
                values={slot}
                disabled={disabled}
                onChange={(parameter, next) =>
                  onCommit({ ...deformation, [channel]: { ...slot, [parameter]: next } })
                }
              />
            ) : null}
          </div>
        );
      })}
    </>
  );
}

function SwayFields({ project, deformation, disabled, onCommit }: EditorProps<SwayData>) {
  const { t } = useTranslation('workspace');
  const { influence } = deformation;
  const channels = deformationRules.influence;
  return (
    <>
      <ParameterFields
        kind={deformation.kind}
        values={deformation}
        disabled={disabled}
        onChange={(parameter, next) => onCommit({ ...deformation, [parameter]: next })}
      />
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
              clock: event.currentTarget.value as SwayData['clock'],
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
    </>
  );
}
