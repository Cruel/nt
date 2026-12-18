import { useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type {
  DevtoolsDebugReport,
  FocusedControllerAction,
  FocusedControllerState,
} from '../../../shared/preview-protocol';
import { lowerCompositionValue } from '../../../shared/composition-input-wire';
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
  modelOnly = false,
  pending = false,
}: {
  lease: PreviewHostLease;
  generation: number;
  project: AuthoringProject;
  contract?: ActivityContract;
  timelinePlaying: boolean;
  onError: (message: string | null) => void;
  modelOnly?: boolean;
  pending?: boolean;
}) {
  const { t } = useTranslation('workspace');
  const [state, setState] = useState<FocusedControllerState | null>(null);
  const [sending, setSending] = useState(false);
  const busy = sending || pending;
  const [inspect, setInspect] = useState(false);
  const [refresh, setRefresh] = useState(0);
  const [report, setReport] = useState<DevtoolsDebugReport | null>(null);
  const [inspectError, setInspectError] = useState<string | null>(null);
  const [inputs, setInputs] = useState<Record<string, CompositionValue>>(() =>
    Object.fromEntries(
      Object.entries(contract?.inputs ?? {}).flatMap(([name, type]) => {
        const value = initialValue(type, project);
        return value === undefined ? [] : [[name, value]];
      }),
    ),
  );
  const currentGeneration = useRef(generation);
  currentGeneration.current = generation;
  const mode = state?.mode ?? 'neutral';
  useEffect(() => {
    if (!inspect) return;
    let disposed = false;
    setReport(null);
    setInspectError(null);
    void lease
      .send((controller) => controller.requestDevtoolsDebugReport())
      .then((next) => {
        if (!disposed) setReport(next);
      })
      .catch((error: unknown) => {
        if (!disposed) setInspectError(error instanceof Error ? error.message : String(error));
      });
    return () => {
      disposed = true;
    };
  }, [inspect, lease, generation, mode, refresh]);
  useEffect(() => {
    let disposed = false;
    let unsubscribe: (() => void) | undefined;
    void lease
      .send(async (controller) =>
        controller.subscribeFocusedControllerState((next) => {
          if (!disposed && next && next.generation >= currentGeneration.current) setState(next);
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
      // A newer acknowledgment owns the same controller after an in-place edit.
      const generation = currentGeneration.current;
      if (lease.committedFocusedResult()?.sampleGeneration !== generation) return;
      const sequence = ++nextControllerRequest;
      void lease
        .send((controller) => controller.setFocusedControllerMode(generation, sequence, 'reset'))
        .catch(() => undefined);
    };
  }, [lease]);
  const ready = Object.entries(contract?.inputs ?? {}).every(
    ([name, type]) => inputs[name] !== undefined && valueMatches(type, inputs[name], project),
  );
  const command = async (action: FocusedControllerAction) => {
    setSending(true);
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
      setSending(false);
    }
  };
  const result = state?.settlement;
  const button = 'rounded px-2 py-1 hover:bg-accent disabled:opacity-50';
  return (
    <div className="border-b px-3 py-2 text-xs">
      <div className="flex flex-wrap items-center gap-2">
        <span className="font-medium">
          {t(modelOnly ? 'stageModel.previewTitle' : 'stageController.preview.title')}
        </span>
        <button
          type="button"
          className={button}
          disabled={busy || timelinePlaying || mode === 'live-play' || !ready}
          onClick={() => void command('play')}
        >
          {t(modelOnly ? 'stageModel.live' : 'stageController.preview.play')}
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
          {t(modelOnly ? 'stageModel.neutral' : 'stageController.preview.reset')}
        </button>
        <span role="status" className="text-muted-foreground">
          {result?.kind === 'finished'
            ? t('stageController.preview.finished', { outcome: result.outcome }) +
              (result.payload === undefined ? '' : ' · ' + JSON.stringify(result.payload))
            : result
              ? t('stageController.preview.' + result.kind)
              : modelOnly && mode === 'neutral'
                ? t('stageModel.neutral')
                : t('stageController.preview.' + mode)}
        </span>
        {!modelOnly && (
          <button
            type="button"
            className={button}
            aria-pressed={inspect}
            onClick={() => setInspect((previous) => !previous)}
          >
            {t('stageController.preview.inspect')}
          </button>
        )}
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
      {inspect && (
        <section
          className="mt-2 max-h-64 overflow-auto space-y-2"
          aria-label={t('stageController.preview.inspect')}
        >
          <div className="flex items-center gap-2">
            <button
              type="button"
              className={button}
              onClick={() => setRefresh((value) => value + 1)}
            >
              {t('stageController.preview.refresh')}
            </button>
            {report?.snapshot.stage.controllerMode && (
              <span className="text-muted-foreground">
                {t('stageController.preview.' + report.snapshot.stage.controllerMode)}
              </span>
            )}
          </div>
          {inspectError && (
            <p role="alert" className="text-destructive">
              {inspectError}
            </p>
          )}
          {report && (
            <>
              <details open>
                <summary>
                  {t('stageController.preview.nodes', {
                    count: report.snapshot.stage.nodes.length,
                  })}
                </summary>
                {report.snapshot.stage.nodes.map((node) => (
                  <div key={node.occurrence} className="pl-2 break-all">
                    {node.authored.path.join('/')} · #{node.occurrence}
                    {node.parent ? ` ← #${node.parent}` : ''}
                    {node.transient ? ' · ' + t('stageController.preview.transient') : ''}
                    {node.controllerState ? ` · ${node.controllerState}` : ''}
                    {node.controllerFault && (
                      <p className="pl-2 text-destructive">{node.controllerFault}</p>
                    )}
                  </div>
                ))}
              </details>
              <details open>
                <summary>{t('stageController.preview.console')}</summary>
                {report.console.records.slice(-100).map((entry) => (
                  <div
                    key={entry.sequence}
                    className={
                      entry.severity === 'error' ? 'text-destructive break-words' : 'break-words'
                    }
                  >
                    [{entry.severity}] {entry.message}
                  </div>
                ))}
              </details>
              <details open>
                <summary>{t('stageController.preview.trace')}</summary>
                {report.trace.records
                  .filter((entry) => entry.kind === 'controller-preview')
                  .slice(-100)
                  .map((entry) => (
                    <div key={entry.sequence} className="break-all">
                      {entry.detail}
                    </div>
                  ))}
              </details>
            </>
          )}
        </section>
      )}
    </div>
  );
}
