import { useTranslation } from 'react-i18next';
import { Switch } from '@/components/ui/switch';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  audioSourcePausePolicyValues,
  audioSourcePurposeValues,
} from '../../../../shared/project-schema/authoring-audio';
import { AcousticSettingsFields } from '../../AudioSpatialBindingFields';
import { AudioLoopRangeFields } from '../../AudioLoopRangeFields';
import { StageAssetSelect } from './StageAssetSelect';
import { StageParameterField } from './StageParameterField';

type AudioSourceData = NonNullable<StageNodeData['audioSource']>;

export interface StageAudioSourceInspectorProps {
  /** Owner of the edited record. An inline Room Stage belongs to its Room. */
  scope: {
    collection: 'stages' | 'compositions' | 'rooms';
    recordId: string;
    pathParts: readonly string[];
  };
  canvas: boolean;
  project: AuthoringProject | null | undefined;
  source: AudioSourceData;
  disabled: boolean;
  onCommit: (next: AudioSourceData) => Promise<boolean>;
}

export function StageAudioSourceInspector({
  scope,
  canvas,
  project,
  source,
  disabled,
  onCommit,
}: StageAudioSourceInspectorProps) {
  const { t } = useTranslation('workspace');
  const mode = source.mode ?? 'spatial';
  const patch = (next: Partial<AudioSourceData>) => onCommit({ ...source, ...next });
  const choice = <T extends string>(
    label: string,
    value: T,
    options: readonly { value: T; label: string }[],
    apply: (next: T) => void,
  ) => (
    <label className="flex items-center justify-between gap-2">
      <span className="text-[11px] text-muted-foreground">{label}</span>
      <select
        aria-label={label}
        value={value}
        disabled={disabled}
        onChange={(event) => {
          const next = options.find((option) => option.value === event.currentTarget.value);
          if (next) apply(next.value);
        }}
        className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
      >
        {options.map((option) => (
          <option key={option.value} value={option.value}>
            {option.label}
          </option>
        ))}
      </select>
    </label>
  );
  const assetId = source.asset.$ref.id;
  return (
    <div className="space-y-1.5">
      <StageAssetSelect
        label={t('stageInspector.audioSource.asset')}
        kind="audio"
        project={project}
        value={source.asset}
        disabled={disabled}
        onChange={(asset) => {
          if (asset) void patch({ asset });
        }}
      />
      {project && project.assets[assetId]?.data.kind !== 'audio' ? (
        <p role="alert" className="text-xs text-destructive">
          {t('stageInspector.audioSource.missing', { id: assetId })}
        </p>
      ) : null}
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.audioSource.playing')}
        </span>
        <Switch
          aria-label={t('stageInspector.audioSource.playing')}
          checked={source.playing ?? true}
          disabled={disabled}
          onCheckedChange={(playing) => void patch({ playing })}
        />
      </label>
      {choice(
        t('stageInspector.audioSource.purpose'),
        source.purpose ?? 'ambience',
        audioSourcePurposeValues.map((value) => ({
          value,
          label: t(
            value === 'ambience'
              ? 'stageInspector.audioSource.ambience'
              : 'stageInspector.audioSource.soundEffect',
          ),
        })),
        (purpose) => void patch({ purpose }),
      )}
      {(['gain', 'pitch'] as const).map((parameter) => (
        <StageParameterField
          key={parameter}
          address={{ attachment: 'audioSource', parameter }}
          label={t(
            parameter === 'gain'
              ? 'stageInspector.audioSource.gain'
              : 'stageInspector.audioSource.pitch',
          )}
          value={source[parameter]}
          disabled={disabled}
          onCommit={(next) => {
            if (typeof next === 'number') return patch({ [parameter]: next });
          }}
        />
      ))}
      <AudioLoopRangeFields
        {...scope}
        pathParts={[...scope.pathParts, 'loopRange']}
        value={source.loopRange ?? 'inherit'}
        disabled={disabled}
        onChange={(loopRange) => {
          const { loopRange: _removed, ...rest } = source;
          void onCommit(
            loopRange === null || loopRange === 'inherit' ? rest : { ...rest, loopRange },
          );
        }}
      />
      {choice(
        t('stageInspector.audioSource.pausePolicy'),
        source.pausePolicy ?? 'gameplay',
        audioSourcePausePolicyValues.map((value) => ({
          value,
          label: t(
            value === 'gameplay'
              ? 'stageInspector.audioSource.gameplay'
              : 'stageInspector.audioSource.unscaled',
          ),
        })),
        (pausePolicy) => void patch({ pausePolicy }),
      )}
      {choice(
        t('stageInspector.audioSource.mode'),
        mode,
        (['spatial', 'pan'] as const).map((value) => ({
          value,
          label: t(
            value === 'spatial'
              ? 'stageInspector.audioSource.spatial'
              : 'stageInspector.audioSource.pan',
          ),
        })),
        (next) => {
          // Pan mode cannot keep distance or cone settings.
          const { attenuation: _attenuation, cone: _cone, ...rest } = source;
          void onCommit(next === 'pan' ? { ...rest, mode: next } : { ...source, mode: next });
        },
      )}
      {canvas ? (
        <p className="text-xs text-muted-foreground">{t('stageInspector.audioSource.canvas')}</p>
      ) : null}
      {mode === 'spatial' ? (
        <AcousticSettingsFields
          {...scope}
          value={source}
          disabled={disabled}
          onChange={(settings) => void patch(settings)}
        />
      ) : null}
    </div>
  );
}
