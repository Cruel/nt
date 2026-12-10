import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type {
  FocusedControllerAction,
  FocusedControllerState,
} from '../../../shared/preview-protocol';
import { lowerCompositionValue } from '../../../shared/authoring-compiler-shared-lowering';
import { CompositionInputControl, type CompositionValue } from './CompositionInputControl';
import { initialValue, valueMatches } from './composition-contract-editing';
import type { ActivityContract } from './stage-activity-contract';

let nextControllerRequest = 0;

export function FocusedControllerControls({
  lease,
  generation,
  project,
  contract,
  timelinePlaying,
  onError,
}: {
  lease: PreviewHostLease;
  generation: number;
  project: AuthoringProject;
  contract?: ActivityContract;
  timelinePlaying: boolean;
  onError: (message: string | null) => void;
}) {
  const { t } = useTranslation('workspace');
  const [state, setState] = useState<FocusedControllerState | null>(null);
  const [busy, setBusy] = useState(false);
  const [inputs, setInputs] = useState<Record<string, CompositionValue>>(() =>
    Object.fromEntries(
      Object.entries(contract?.inputs ?? {}).flatMap(([name, type]) => {
        const value = initialValue(type, project);
        return value === undefined ? [] : [[name, value]];
      }),
    ),
  );
  const mode = state?.mode ?? 'neutral';
  useEffect(() => {
    let disposed = false;
    let unsubscribe: (() => void) | undefined;
    void lease
      .send(async (controller) =>
        controller.subscribeFocusedControllerState((next) => {
          if (!disposed) setState(next?.generation === generation ? next : null);
        }),
      )
      .then((stop) => {
        if (disposed) stop();
        else unsubscribe = stop;
      })
      .catch(() => undefined);
    return () => {
      disposed = true;
      unsubscribe?.();
      // The host may be retained even when this tab releases its lease.
      const sequence = ++nextControllerRequest;
      void lease
        .send((controller) => controller.setFocusedControllerMode(generation, sequence, 'reset'))
        .catch(() => undefined);
    };
  }, [lease, generation]);
  const ready = Object.entries(contract?.inputs ?? {}).every(
    ([name, type]) => inputs[name] !== undefined && valueMatches(type, inputs[name], project),
  );
  const command = async (action: FocusedControllerAction) => {
    setBusy(true);
    try {
      const start = action === 'play' && (mode === 'neutral' || !!state?.settlement);
      const values = start
        ? Object.fromEntries(
            Object.entries(inputs).map(([name, value]) => [name, lowerCompositionValue(value)]),
          )
        : undefined;
      const sequence = ++nextControllerRequest;
      await lease.send((controller) =>
        controller.setFocusedControllerMode(generation, sequence, action, values),
      );
      onError(null);
    } catch (error) {
      onError(error instanceof Error ? error.message : String(error));
    } finally {
      setBusy(false);
    }
  };
  const result = state?.settlement;
  const button = 'rounded px-2 py-1 hover:bg-accent disabled:opacity-50';
  return (
    <div className="border-b px-3 py-2 text-xs">
      <div className="flex flex-wrap items-center gap-2">
        <span className="font-medium">{t('stageController.preview.title')}</span>
        <button
          type="button"
          className={button}
          disabled={busy || timelinePlaying || mode === 'live-play' || !ready}
          onClick={() => void command('play')}
        >
          {t('stageController.preview.play')}
        </button>
        <button
          type="button"
          className={button}
          disabled={busy || mode !== 'live-play'}
          onClick={() => void command('pause')}
        >
          {t('stageController.preview.pause')}
        </button>
        <button
          type="button"
          className={button}
          disabled={busy || mode === 'neutral'}
          onClick={() => void command('reset')}
        >
          {t('stageController.preview.reset')}
        </button>
        <span role="status" className="text-muted-foreground">
          {result?.kind === 'finished'
            ? t('stageController.preview.finished', { outcome: result.outcome }) +
              (result.payload === undefined ? '' : ' · ' + JSON.stringify(result.payload))
            : result
              ? t('stageController.preview.' + result.kind)
              : t('stageController.preview.' + mode)}
        </span>
      </div>
      {!!Object.keys(contract?.inputs ?? {}).length && (
        <div className="mt-2 grid grid-cols-2 gap-2">
          {Object.entries(contract?.inputs ?? {}).map(([name, type]) => {
            const value = inputs[name];
            return value === undefined ? (
              <span key={name}>
                {name}: {t('stageController.preview.noValue')}
              </span>
            ) : (
              <CompositionInputControl
                key={name}
                name={name}
                declaration={{ ...type, default: value }}
                value={value}
                project={project}
                disabled={busy || (mode !== 'neutral' && !result)}
                onValue={(next) => setInputs((previous) => ({ ...previous, [name]: next }))}
              />
            );
          })}
        </div>
      )}
    </div>
  );
}
