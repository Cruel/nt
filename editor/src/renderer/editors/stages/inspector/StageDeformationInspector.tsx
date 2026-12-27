import { useTranslation } from 'react-i18next';
import type { StageTransientScrubController } from '@/preview/use-stage-transient-scrub';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  deformationRules,
  stageParameters,
} from '../../../../shared/project-schema/stage-node-attachments';
import { StageAssetSelect } from './StageAssetSelect';
import { StageParameterField } from './StageParameterField';

type DeformationData = NonNullable<StageNodeData['deformation']>;
type DisplacementMapData = Extract<DeformationData, { kind: 'displacementMap' }>;
type InfluenceImage = WeightedTransformData['influence']['image'];
type MovedData = Exclude<DeformationData, WeightedTransformData | DisplacementMapData>;
type WeightedTransformData = Extract<DeformationData, { kind: 'weightedTransform' }>;
interface EditorProps<T extends DeformationData> {
  project: AuthoringProject | null | undefined;
  deformation: T;
  disabled: boolean;
  onScrubParameter?: (
    parameter: string,
    next: number | [number, number],
    channel?: (typeof deformationRules.influence.channels)[number],
  ) => void;
  onScrubCancel?: () => void;
  onCommit: (next: DeformationData) => Promise<boolean>;
}

const selectClass =
  'h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50';

const needsInfluence = (kind: DeformationData['kind']) =>
  kind === 'weightedTransform' || kind === 'displacementMap';

/** A visible first shape. Lengths are pixels on Canvas and metres in World3D. */
function startingDeformation(
  kind: DeformationData['kind'],
  image: InfluenceImage | undefined,
  world: boolean,
): DeformationData | null {
  const influence = image ? { influence: { image } } : {};
  const tilt = world ? { tilt: 90 } : {};
  switch (kind) {
    case 'sway':
      return { kind, ...influence };
    case 'bend':
      return { kind, angle: 45, ...tilt, ...influence };
    case 'wave':
      return {
        kind,
        amplitude: world ? 0.1 : 10,
        wavelength: world ? 1 : 100,
        speed: world ? 0.5 : 50,
        ...tilt,
        ...influence,
      };
    case 'expand':
      return { kind, scale: [1.1, 1.1], ...influence };
    case 'weightedTransform':
      return image ? { kind, influence: { image }, r: {} } : null;
    case 'displacementMap':
      return image
        ? { kind, influence: { image }, amplitude: world ? [0.1, 0.1] : [10, 10] }
        : null;
    case 'interactiveRipple':
      return {
        kind,
        radius: world ? 1 : 100,
        amplitude: world ? 0.1 : 10,
        wavelength: world ? 0.5 : 50,
        ...influence,
      };
  }
}

export function StageDeformationInspector(
  props: Omit<EditorProps<DeformationData>, 'onScrubParameter' | 'onScrubCancel'> & {
    world: boolean;
    transientScrub?: StageTransientScrubController;
  },
) {
  const { t } = useTranslation('workspace');
  const { deformation, disabled, onCommit, transientScrub, world } = props;
  const image = deformation.influence?.image;

  const toCompiledDeformation = (next: DeformationData): Record<string, unknown> => {
    const compiled: Record<string, unknown> = { ...next };
    if (next.influence) {
      compiled.influence = {
        ...next.influence,
        image: { id: next.influence.image.$ref.id, kind: 'asset' },
      };
    }
    return compiled;
  };

  const hasCompiledDeformation = (() => {
    if (deformation.kind === 'weightedTransform') {
      return deformationRules.influence.channels.some((slot) => {
        const entry = deformation[slot];
        return entry !== undefined && Object.keys(entry).length > 0;
      });
    }
    if (deformation.kind === 'displacementMap') {
      return deformation.amplitude !== undefined || deformation.depth !== undefined;
    }
    return Object.keys(deformation).length > 1;
  })();

  const scrubDeformationParameter = (
    parameter: string,
    next: number | [number, number],
    channel?: (typeof deformationRules.influence.channels)[number],
  ) => {
    if (disabled || !transientScrub) return;
    if (hasCompiledDeformation) {
      const path = channel ? `/deformation/${channel}/${parameter}` : `/deformation/${parameter}`;
      transientScrub.previewOps([{ op: 'replace', path, value: next }]);
      return;
    }
    const nextDeformation =
      channel && deformation.kind === 'weightedTransform'
        ? { ...deformation, [channel]: { ...deformation[channel], [parameter]: next } }
        : ({ ...deformation, [parameter]: next } as DeformationData);
    transientScrub.previewOps([
      { op: 'replace', path: '/deformation', value: toCompiledDeformation(nextDeformation) },
    ]);
  };
  const cancelScrub = transientScrub ? () => transientScrub.cancel() : undefined;
  const commitDeformation = async (next: DeformationData): Promise<boolean> => {
    if (disabled) return false;
    transientScrub?.markCommitted(true);
    const ok = await onCommit(next);
    if (!ok) transientScrub?.cancel();
    return ok;
  };
  const childProps = {
    project: props.project,
    disabled,
    onScrubParameter: transientScrub ? scrubDeformationParameter : undefined,
    onScrubCancel: cancelScrub,
    onCommit: commitDeformation,
  };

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
            const next = startingDeformation(kind, image, world);
            if (next) void commitDeformation(next);
          }}
          className={selectClass}
        >
          {deformationRules.behaviors.map((kind) => {
            const blocked = needsInfluence(kind) && !image;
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
      {deformation.kind === 'weightedTransform' ? (
        <WeightedTransformFields {...childProps} deformation={deformation} />
      ) : deformation.kind === 'displacementMap' ? (
        <DisplacementMapFields {...childProps} deformation={deformation} />
      ) : (
        <MovedFields {...childProps} deformation={deformation} />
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
  onScrub,
  onScrubCancel,
  onChange,
}: {
  kind: DeformationData['kind'];
  influence?: string;
  values: object;
  disabled: boolean;
  onScrub?: (parameter: string, next: number | [number, number]) => void;
  onScrubCancel?: () => void;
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
          onScrub={onScrub ? (next) => onScrub(parameter, next) : undefined}
          onScrubCancel={onScrubCancel}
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
  onScrubParameter,
  onScrubCancel,
  onCommit,
}: EditorProps<WeightedTransformData>) {
  const { t } = useTranslation('workspace');
  return (
    <>
      <span className="text-[11px] text-muted-foreground">
        {t('stageInspector.deformation.influence')}
      </span>
      <StageAssetSelect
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
                onScrub={
                  onScrubParameter
                    ? (parameter, next) => onScrubParameter(parameter, next, channel)
                    : undefined
                }
                onScrubCancel={onScrubCancel}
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

function DisplacementMapFields({
  project,
  deformation,
  disabled,
  onScrubParameter,
  onScrubCancel,
  onCommit,
}: EditorProps<DisplacementMapData>) {
  const { t } = useTranslation('workspace');
  const { channels: options, defaultChannels } = deformationRules.displacement;
  const channels = deformation.channels ?? defaultChannels;
  return (
    <>
      <span className="text-[11px] text-muted-foreground">
        {t('stageInspector.deformation.displacementMap.image')}
      </span>
      <StageAssetSelect
        label={t('stageInspector.deformation.displacementMap.image')}
        project={project}
        value={deformation.influence.image}
        disabled={disabled}
        onChange={(image) => image && void onCommit({ ...deformation, influence: { image } })}
      />
      {(['X', 'Y', 'Z'] as const).map((axis, index) => {
        const label = t('stageInspector.deformation.displacementMap.axisChannel', { axis });
        return (
          <label key={axis} className="flex items-center justify-between gap-2">
            <span className="text-[11px] text-muted-foreground">{label}</span>
            <select
              aria-label={label}
              value={channels[index]}
              disabled={disabled}
              onChange={(event) => {
                const next: NonNullable<DisplacementMapData['channels']> = [...channels];
                next[index] = event.currentTarget.value as (typeof options)[number];
                void onCommit({ ...deformation, channels: next });
              }}
              className={selectClass}
            >
              {options.map((channel) => (
                <option key={channel} value={channel}>
                  {t(`stageInspector.compositing.mask.options.${channel}`)}
                </option>
              ))}
            </select>
          </label>
        );
      })}
      <label className="flex items-center gap-2 text-[11px] text-muted-foreground">
        <input
          type="checkbox"
          checked={deformation.alphaInfluence ?? false}
          disabled={disabled}
          onChange={(event) =>
            void onCommit({ ...deformation, alphaInfluence: event.currentTarget.checked })
          }
        />
        {t('stageInspector.deformation.displacementMap.alphaInfluence')}
      </label>
      <ParameterFields
        kind={deformation.kind}
        values={deformation}
        disabled={disabled}
        onScrub={onScrubParameter}
        onScrubCancel={onScrubCancel}
        onChange={(parameter, next) => onCommit({ ...deformation, [parameter]: next })}
      />
    </>
  );
}

/** Behaviors with an optional influence channel. */
function MovedFields({
  project,
  deformation,
  disabled,
  onScrubParameter,
  onScrubCancel,
  onCommit,
}: EditorProps<MovedData>) {
  const { t } = useTranslation('workspace');
  const { influence } = deformation;
  const channels = deformationRules.influence;
  return (
    <>
      {deformation.kind === 'interactiveRipple' ? (
        <label className="flex items-center justify-between gap-2">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.deformation.interactiveRipple.centerMode')}
          </span>
          <select
            aria-label={t('stageInspector.deformation.interactiveRipple.centerMode')}
            value={deformation.centerMode ?? deformationRules.ripple.defaultCenterMode}
            disabled={disabled}
            onChange={(event) =>
              void onCommit({
                ...deformation,
                centerMode: event.currentTarget
                  .value as (typeof deformationRules.ripple.centerModes)[number],
              })
            }
            className={selectClass}
          >
            {deformationRules.ripple.centerModes.map((mode) => (
              <option key={mode} value={mode}>
                {t(`stageInspector.deformation.interactiveRipple.centerModes.${mode}`)}
              </option>
            ))}
          </select>
        </label>
      ) : null}
      <ParameterFields
        kind={deformation.kind}
        values={deformation}
        disabled={disabled}
        onScrub={onScrubParameter}
        onScrubCancel={onScrubCancel}
        onChange={(parameter, next) => onCommit({ ...deformation, [parameter]: next })}
      />
      {deformation.kind === 'sway' ||
      deformation.kind === 'wave' ||
      deformation.kind === 'interactiveRipple' ? (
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
                clock: event.currentTarget.value as (typeof deformationRules.clocks)[number],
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
      ) : null}
      <span className="text-[11px] text-muted-foreground">
        {t('stageInspector.deformation.influence')}
      </span>
      <StageAssetSelect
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
