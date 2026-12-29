import { useTranslation } from 'react-i18next';
import { Switch } from '@/components/ui/switch';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  audioSourceBounds,
  audioSourcePausePolicyValues,
  audioSourcePlaybackValues,
  audioSourcePurposeValues,
  defaultAudioSourcePurpose,
} from '../../../../shared/project-schema/authoring-audio';
import { AcousticSettingsFields } from '../../AudioSpatialBindingFields';
import { Label } from '@/components/ui/label';
import { AudioLoopRangeFields } from '../../AudioLoopRangeFields';
import { SemanticNumberInput } from '../../scene-dialogue-fields';
import { StageAssetSelect } from './StageAssetSelect';
import { StageParameterControl } from './StageParameterControl';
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
  const numeric = (
    field: 'minIntervalMs' | 'maxIntervalMs' | 'pitchJitter',
    label: string,
    value: number,
    [min, max]: readonly [number, number],
  ) => (
    <Label>
      {label}
      <SemanticNumberInput
        {...scope}
        pathParts={[...scope.pathParts, field]}
        mode={field === 'pitchJitter' ? 'decimal' : 'integer'}
        min={min}
        max={max}
        aria-label={label}
        value={value}
        disabled={disabled}
        onChange={(event) => void patch({ [field]: Number(event.currentTarget.value) })}
      />
    </Label>
  );
  const [shortest, longest] = audioSourceBounds.intervalMs;
  const minIntervalMs = source.minIntervalMs ?? shortest;
  const maxIntervalMs = source.maxIntervalMs ?? longest;
  const assetId = source.asset.$ref.id;
  return (
    <div className="space-y-1.5">
      <StageParameterControl
        path="audioSource.asset"
        label={t('stageInspector.audioSource.asset')}
        value={source.asset}
      >
        {({ value, readOnly }) => (
          <StageAssetSelect
            label={t('stageInspector.audioSource.asset')}
            kind="audio"
            project={project}
            value={value}
            disabled={disabled || readOnly}
            onChange={(asset) => {
              if (asset) void patch({ asset });
            }}
          />
        )}
      </StageParameterControl>
      {project && project.assets[assetId]?.data.kind !== 'audio' ? (
        <p role="alert" className="text-xs text-destructive">
          {t('stageInspector.audioSource.missing', { id: assetId })}
        </p>
      ) : null}
      {choice(
        t('stageInspector.audioSource.playback'),
        source.playback,
        audioSourcePlaybackValues.map((value) => ({
          value,
          label: t(
            value === 'loop'
              ? 'stageInspector.audioSource.loop'
              : value === 'one-shot'
                ? 'stageInspector.audioSource.oneShot'
                : 'stageInspector.audioSource.interval',
          ),
        })),
        (playback) => {
          // Keep only what the new mode takes.
          const { playing, loopRange, pitchJitter, minIntervalMs, maxIntervalMs, ...rest } = source;
          void onCommit({
            ...rest,
            playback,
            ...(playback === 'loop'
              ? loopRange !== undefined && { loopRange }
              : pitchJitter !== undefined && { pitchJitter }),
            ...(playback !== 'one-shot' && playing !== undefined && { playing }),
            ...(playback === 'interval' && {
              minIntervalMs: minIntervalMs ?? 2000,
              maxIntervalMs: maxIntervalMs ?? 8000,
            }),
          });
        },
      )}
      {source.playback === 'one-shot' ? null : (
        <StageParameterControl
          path="audioSource.playing"
          label={t('stageInspector.audioSource.playing')}
          value={source.playing ?? true}
        >
          {({ value, readOnly }) => (
            <label className="flex h-6 items-center justify-between gap-2">
              <span className="text-[11px] text-muted-foreground">
                {t('stageInspector.audioSource.playing')}
              </span>
              <Switch
                aria-label={t('stageInspector.audioSource.playing')}
                checked={value}
                disabled={disabled || readOnly}
                onCheckedChange={(playing) => void patch({ playing })}
              />
            </label>
          )}
        </StageParameterControl>
      )}
      {source.playback === 'interval' ? (
        <>
          {numeric('minIntervalMs', t('stageInspector.audioSource.minInterval'), minIntervalMs, [
            shortest,
            maxIntervalMs,
          ])}
          {numeric('maxIntervalMs', t('stageInspector.audioSource.maxInterval'), maxIntervalMs, [
            minIntervalMs,
            longest,
          ])}
        </>
      ) : null}
      {choice(
        t('stageInspector.audioSource.purpose'),
        source.purpose ?? defaultAudioSourcePurpose(source.playback),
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
      {source.playback === 'loop' ? (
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
      ) : (
        numeric(
          'pitchJitter',
          t('stageInspector.audioSource.pitchJitter'),
          source.pitchJitter ?? 0,
          audioSourceBounds.pitchJitter,
        )
      )}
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
