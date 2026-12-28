import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type {
  FocusedSimulationCommand,
  FocusedSimulationState,
} from '../../../shared/focused-preview-contracts';

export function FocusedSimulationControls({ lease }: { lease: PreviewHostLease }) {
  const { t } = useTranslation('workspace');
  const [state, setState] = useState<FocusedSimulationState | null>(null);
  const [failed, setFailed] = useState(false);

  useEffect(() => {
    let disposed = false;
    let unsubscribe: (() => void) | undefined;
    setState(null);
    void lease
      .send(async (controller) =>
        controller.subscribeFocusedSimulation?.((next) => {
          if (!disposed) setState(next);
        }),
      )
      .then((stop) => {
        if (disposed) stop?.();
        else unsubscribe = stop;
      })
      .catch(() => undefined);
    return () => {
      disposed = true;
      unsubscribe?.();
    };
  }, [lease]);

  if (!state || state.generation !== lease.committedFocusedResult()?.sampleGeneration) return null;

  const send = (command: FocusedSimulationCommand) => {
    setFailed(false);
    void lease
      .send((controller) => controller.controlFocusedSimulation(state.generation, command))
      .catch(() => setFailed(true));
  };

  return (
    <div
      className="flex flex-wrap items-center gap-2 border-b p-2 text-xs"
      role="group"
      aria-label={t('simulationPreview.controls')}
    >
      <Button size="sm" onClick={() => send({ action: state.running ? 'pause' : 'play' })}>
        {t(state.running ? 'simulationPreview.pause' : 'simulationPreview.play')}
      </Button>
      <Button size="sm" variant="outline" onClick={() => send({ action: 'restart' })}>
        {t('simulationPreview.restart')}
      </Button>
      <Button
        size="sm"
        variant="outline"
        disabled={state.running}
        onClick={() => send({ action: 'step' })}
      >
        {t('simulationPreview.step')}
      </Button>
      <label>
        {t('simulationPreview.speed')}{' '}
        <select
          className="bg-background"
          value={state.speed}
          onChange={(event) => send({ action: 'speed', value: Number(event.currentTarget.value) })}
        >
          {[0.25, 0.5, 1, 1.5, 2].map((speed) => (
            <option key={speed} value={speed}>
              {speed}×
            </option>
          ))}
        </select>
      </label>
      {(['seed', 'prewarm'] as const).map((action) => (
        <label key={action}>
          {t(`simulationPreview.${action}`)}{' '}
          <input
            key={`${state.generation}-${state[action]}`}
            className="w-24 rounded border bg-background"
            type="number"
            min={0}
            max={action === 'seed' ? 0xffffffff : 240}
            placeholder={t('simulationPreview.authored')}
            defaultValue={state[action]}
            onKeyDown={(event) => {
              if (event.key === 'Enter') event.currentTarget.blur();
            }}
            onBlur={(event) => {
              const field = event.currentTarget;
              const value = field.value === '' ? undefined : field.valueAsNumber;
              if (field.validity.valid && value !== state[action]) send({ action, value });
            }}
          />
        </label>
      ))}
      {state.surfaces.length > 1 && (
        <label>
          {t('simulationPreview.surface')}{' '}
          <select
            className="bg-background"
            value={state.surface}
            onChange={(event) =>
              send({ action: 'surface', value: Number(event.currentTarget.value) })
            }
          >
            {state.surfaces.map((material, index) => (
              <option key={index} value={index}>
                {index + 1}. {material}
              </option>
            ))}
          </select>
        </label>
      )}
      <label>
        {t('simulationPreview.view')}{' '}
        <select
          className="bg-background"
          value={state.view}
          onChange={(event) => send({ action: 'view', value: Number(event.currentTarget.value) })}
        >
          <option value={0}>{t('simulationPreview.final')}</option>
          {Array.from({ length: state.attachments }, (_, index) => (
            <option key={index} value={index + 1}>
              {t('simulationPreview.raw', { index })}
            </option>
          ))}
          {state.particles && (
            <option value={state.attachments + 1}>{t('simulationPreview.velocityAge')}</option>
          )}
        </select>
      </label>
      {state.particles && (
        <Button size="sm" variant="outline" onClick={() => send({ action: 'burst' })}>
          {t('simulationPreview.burst')}
        </Button>
      )}
      <Button size="sm" variant="outline" onClick={() => send({ action: 'impulse' })}>
        {t('simulationPreview.impulse')}
      </Button>
      <output className="text-muted-foreground">
        {state.particles
          ? t('simulationPreview.particleResources', {
              ...state,
              maxParticles: state.particles.maxParticles.toLocaleString(),
              kib: (state.bytes / 1024).toLocaleString(),
            })
          : t('simulationPreview.resources', {
              ...state,
              kib: (state.bytes / 1024).toLocaleString(),
            })}
      </output>
      {failed && <span role="alert">{t('simulationPreview.failed')}</span>}
    </div>
  );
}
