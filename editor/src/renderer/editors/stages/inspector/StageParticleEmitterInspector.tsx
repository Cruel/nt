import { useTranslation } from 'react-i18next';
import { Switch } from '@/components/ui/switch';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import {
  MAX_PARTICLES,
  MAX_PARTICLE_RATE,
  type StageNodeData,
} from '../../../../shared/project-schema/authoring-spatial';
import type { StageFieldScope } from '../DurableStageInput';
import {
  StageFixedStepFields,
  StageNumberField,
  StageRoleMaterialField,
} from './StageGpuStateFields';
import { StageParameterControl } from './StageParameterControl';
import { StageParameterField } from './StageParameterField';
import { StagePointerBrushFields } from './StagePointerBrushFields';

type Emitter = NonNullable<StageNodeData['particleEmitter']>;

export function StageParticleEmitterInspector({
  emitter,
  project,
  scope,
  disabled,
  derivedBounds,
  defaultBounds,
  onCommit,
}: {
  emitter: Emitter;
  project: AuthoringProject;
  scope: StageFieldScope;
  disabled: boolean;
  derivedBounds: boolean;
  defaultBounds: NonNullable<StageNodeData['bounds']>;
  onCommit: (value: Emitter) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const maxParticles = emitter.maxParticles ?? 1024;
  const common = { scope, disabled };
  const toggle = (
    key: 'emitting' | 'oneShot' | 'localSpace',
    checked: boolean,
    readOnly = false,
  ) => (
    <label className="flex h-6 items-center gap-2 text-xs">
      <Switch
        checked={checked}
        disabled={disabled || readOnly}
        onCheckedChange={(next) => void onCommit({ ...emitter, [key]: next })}
      />
      {t(`particleEmitter.${key}`)}
    </label>
  );
  return (
    <fieldset
      data-workbench-anchor="particleEmitter"
      className="min-w-0 space-y-2"
      disabled={disabled}
    >
      <StageRoleMaterialField
        label={t('particleEmitter.processMaterial')}
        role="particle-process"
        project={project}
        value={emitter.processMaterial}
        disabled={disabled}
        onCommit={(processMaterial) => onCommit({ ...emitter, processMaterial })}
      />
      <StageRoleMaterialField
        label={t('particleEmitter.drawMaterial')}
        role="particle-draw"
        project={project}
        value={emitter.drawMaterial}
        disabled={disabled}
        onCommit={(drawMaterial) => onCommit({ ...emitter, drawMaterial })}
      />
      <StageParameterControl
        path="particleEmitter.emitting"
        label={t('particleEmitter.emitting')}
        value={emitter.emitting ?? true}
      >
        {({ value, readOnly }) => toggle('emitting', value, readOnly)}
      </StageParameterControl>
      {toggle('oneShot', emitter.oneShot ?? false)}
      {toggle('localSpace', emitter.localSpace ?? true)}
      <div className="grid grid-cols-2 gap-2">
        <StageNumberField
          {...common}
          label={t('particleEmitter.maxParticles')}
          field={['maxParticles']}
          value={maxParticles}
          min={1}
          max={MAX_PARTICLES}
          onCommit={(next) =>
            // The schema rejects a burst larger than the pool, so both change in one edit.
            onCommit({
              ...emitter,
              maxParticles: next,
              ...(emitter.burstCount !== undefined && {
                burstCount: Math.min(emitter.burstCount, next),
              }),
            })
          }
        />
        <StageNumberField
          {...common}
          label={t('particleEmitter.burstCount')}
          field={['burstCount']}
          value={emitter.burstCount ?? maxParticles}
          min={1}
          max={maxParticles}
          onCommit={(burstCount) => onCommit({ ...emitter, burstCount })}
        />
        <StageNumberField
          {...common}
          label={t('particleEmitter.rate')}
          field={['rate']}
          value={emitter.rate ?? 60}
          min={0}
          max={MAX_PARTICLE_RATE}
          mode="decimal"
          onCommit={(rate) => onCommit({ ...emitter, rate })}
        />
        <StageFixedStepFields
          {...common}
          value={emitter}
          onCommit={(patch) => onCommit({ ...emitter, ...patch })}
        />
      </div>
      {(['rateScale', 'speedScale'] as const).map((parameter) => (
        <StageParameterField
          key={parameter}
          address={{ attachment: 'particleEmitter', parameter }}
          label={t(`particleEmitter.${parameter}`)}
          value={emitter[parameter]}
          disabled={disabled}
          onCommit={(next) =>
            typeof next === 'number' && onCommit({ ...emitter, [parameter]: next })
          }
        />
      ))}
      <StagePointerBrushFields
        value={emitter.pointerBrush}
        scope={{ ...scope, pathParts: [...scope.pathParts, 'pointerBrush'] }}
        disabled={disabled}
        derivedBounds={derivedBounds}
        defaultBounds={defaultBounds}
        simulation
        onCommit={(pointerBrush) => onCommit({ ...emitter, pointerBrush })}
      />
    </fieldset>
  );
}
